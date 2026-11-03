#!/usr/bin/env bash
# Back up one MTD partition through small, checked device-side chunks.
set -euo pipefail

usage() {
  cat <<'HELP'
用法: backup_mtd.sh <MTD编号> <新的输出文件>

通过 ADB 读取 /dev/mtdblockN，在设备 /tmp 中分块中转并比较 MD5。
输出文件必须不存在；临时数据放在输出文件所在目录和设备 /tmp。
设备需要足够的 /tmp 空间（每块约 5 MiB）。请设置 ADB_SERIAL 选择设备。
示例: backup_mtd.sh 5 ./mtd5-rootfs-20261103.bin
HELP
}
if [[ ${1:-} == --help || ${1:-} == -h ]]; then usage; exit 0; fi
if [[ $# != 2 || ! $1 =~ ^[0-9]+$ ]]; then usage >&2; exit 2; fi
for tool in adb awk md5sum mktemp stat; do
  command -v "$tool" >/dev/null || { printf '缺少命令: %s\n' "$tool" >&2; exit 1; }
done
n=$1
output=$2
[[ ! -e $output && ! -L $output ]] || { echo '输出文件已存在，停止以保护原备份。' >&2; exit 1; }
parent=$(dirname -- "$output")
[[ -d $parent ]] || { echo '输出目录不存在。' >&2; exit 1; }
parent=$(cd -- "$parent" && pwd -P)
output="$parent/$(basename -- "$output")"
[[ -n ${ADB_SERIAL:-} ]] || echo '提示：若连接多个设备，请设置 ADB_SERIAL。' >&2
adb get-state | grep -qx device || { echo 'ADB 设备未就绪。' >&2; exit 1; }
line=$(adb shell cat /proc/mtd | tr -d '\r' | awk -v p="mtd${n}:" '$1 == p {print; exit}')
[[ $line =~ ^mtd[0-9]+:[[:space:]]+([0-9a-fA-F]+)[[:space:]]+[0-9a-fA-F]+[[:space:]]+\"([^\"]+)\"$ ]] || { echo '无法读取匹配的 MTD 分区。' >&2; exit 1; }
size=$((16#${BASH_REMATCH[1]}))
name=${BASH_REMATCH[2]}
((size > 0 && size % 4096 == 0)) || { echo '分区大小不是 4096 的正整数倍，停止。' >&2; exit 1; }
chunk=5242880
remote="/tmp/mf936-mtd-${n}-$(date +%s)-$$"
umask 077
tmp=$(mktemp -d "$parent/.mf936-mtd.XXXXXXXX")
remote_created=0
cleanup() {
  if ((remote_created)); then adb shell "rm -f '$remote/chunk'; rmdir '$remote'" >/dev/null 2>&1 || true; fi
  rm -f -- "$tmp/chunk" "$tmp/image"
  rmdir -- "$tmp" 2>/dev/null || true
}
trap cleanup EXIT
trap 'exit 130' HUP INT TERM
created=$(adb shell "mkdir '$remote' && echo CREATED" | tr -d '\r')
[[ $created == CREATED ]] || { echo '无法创建设备临时目录。' >&2; exit 1; }
remote_created=1
remote_md5=$(adb shell "md5sum /dev/mtdblock$n" | tr -d '\r' | awk 'NR==1 {print $1}')
[[ $remote_md5 =~ ^[a-fA-F0-9]{32}$ ]] || { echo '无法读取设备分区校验值。' >&2; exit 1; }
: > "$tmp/image"
printf '读取 mtd%s (%s)，%s 字节。\n' "$n" "$name" "$size"
offset=0
while ((offset < size)); do
  count=$chunk
  ((size - offset < chunk)) && count=$((size - offset))
  blocks=$((count / 4096))
  skip=$((offset / 4096))
  digest=$(adb shell "dd if=/dev/mtdblock$n of='$remote/chunk' bs=4096 skip=$skip count=$blocks 2>/dev/null && md5sum '$remote/chunk'" | tr -d '\r' | awk 'NR==1 {print $1}')
  [[ $digest =~ ^[a-fA-F0-9]{32}$ ]] || { echo '设备读取失败。' >&2; exit 1; }
  adb pull "$remote/chunk" "$tmp/chunk" >/dev/null
  [[ $(stat -c %s "$tmp/chunk") == "$count" && $(md5sum "$tmp/chunk" | awk '{print $1}') == "$digest" ]] || { echo '分块大小或校验值不匹配。' >&2; exit 1; }
  cat "$tmp/chunk" >> "$tmp/image"
  offset=$((offset + count))
  printf '\r已读取 %s / %s 字节' "$offset" "$size"
done
printf '\n'
[[ $(stat -c %s "$tmp/image") == "$size" && $(md5sum "$tmp/image" | awk '{print $1}') == "$remote_md5" ]] || { echo '整分区大小或校验值不匹配。' >&2; exit 1; }
# Hard-link in the same directory atomically fails if the destination appeared.
ln -- "$tmp/image" "$output" || { echo '无法创建输出文件（可能已存在）。' >&2; exit 1; }
printf '备份校验通过: %s (MD5 %s)\n' "$output" "$remote_md5"
