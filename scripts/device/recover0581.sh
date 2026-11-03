#!/usr/bin/env bash
# Recover one MF936 USB link and make its ADB interface available on the host.
set -euo pipefail
shopt -s nullglob

usage() {
  cat <<'HELP'
用法: recover0581.sh [--interface USB接口]

自动将唯一的 MF936 从 19d2:0548 切到 19d2:0581；若设备已是 0581，
只修复被 usbserial_generic 抢占的 ADB/存储接口并重启当前用户的 ADB 服务。
需要 lsusb、usb_modeswitch、adb，以及 root 或可交互 sudo。

默认自动查找 Mass Storage 接口。存在多个候选时，脚本会列出所有 USB 接口
并在终端让用户选择；非交互环境可用 --interface 指定（例如 1-5:1.0）。
脚本不重启设备、不写设备配置。
HELP
}

manual_iface=''
case ${1:-} in
  -h|--help) usage; exit 0 ;;
  --interface) [[ $# == 2 ]] || { usage >&2; exit 2; }; manual_iface=$2 ;;
  '') [[ $# == 0 ]] || { usage >&2; exit 2; } ;;
  *) usage >&2; exit 2 ;;
esac

for tool in lsusb adb; do
  command -v "$tool" >/dev/null || { echo "缺少命令: $tool" >&2; exit 1; }
done
if ((EUID == 0)); then
  priv=()
else
  command -v sudo >/dev/null || { echo '需要 root 或 sudo。' >&2; exit 1; }
  priv=(sudo)
fi

sysfs_write() {
  local value=$1 node=$2
  "${priv[@]}" sh -c 'printf "%s" "$1" > "$2"' _ "$value" "$node"
}

usb_devices() {
  local product=$1 path
  for path in /sys/bus/usb/devices/*; do
    [[ -r $path/idVendor && -r $path/idProduct ]] || continue
    [[ $(<"$path/idVendor") == 19d2 && $(<"$path/idProduct") == "$product" ]] || continue
    printf '%s\n' "$path"
  done
}

interface_driver() {
  local link=$1/driver
  [[ -L $link ]] || return 0
  basename "$(readlink -f "$link")"
}

interface_class() {
  local file=$2
  [[ -r $1/$file ]] && printf '%s' "$(<"$1/$file")"
}

unbind_interface() {
  local iface_path=$1 driver=$2 iface=${1##*/}
  "${priv[@]}" sh -c 'printf "%s" "$1" > "/sys/bus/usb/drivers/$2/unbind"' _ "$iface" "$driver"
}

bind_storage() {
  local iface=$1
  sysfs_write "$iface" /sys/bus/usb/drivers/usb-storage/bind
}

mapfile -t storage_devices < <(usb_devices 0548)
mapfile -t composite_devices < <(usb_devices 0581)
if ((${#storage_devices[@]} > 1 || ${#composite_devices[@]} > 1)) || \
   ((${#storage_devices[@]} > 0 && ${#composite_devices[@]} > 0)); then
  echo '发现多台或状态冲突的 MF936 USB 设备；为避免操作错设备，停止。' >&2
  exit 1
fi
if ((${#storage_devices[@]} == 0 && ${#composite_devices[@]} == 0)); then
  echo '未发现 19d2:0548 或 19d2:0581；检查 USB 线和设备供电。' >&2
  exit 1
fi

if ((${#composite_devices[@]} == 1)); then
  device=${composite_devices[0]}
  mode=0581
else
  device=${storage_devices[0]}
  mode=0548
fi
port=${device##*/}
printf '目标设备: %s，当前模式: 19d2:%s\n' "$port" "$mode"

if [[ $mode == 0548 ]]; then
  command -v usb_modeswitch >/dev/null || { echo '缺少命令: usb_modeswitch' >&2; exit 1; }
  if [[ -n $manual_iface ]]; then
    [[ $manual_iface =~ ^[0-9]+-[0-9]+(\.[0-9]+)*:[0-9]+\.[0-9]+$ ]] || { echo 'USB 接口名格式无效。' >&2; exit 2; }
    storage_iface_path="/sys/bus/usb/devices/$manual_iface"
    [[ ${storage_iface_path%:*} == "$device" && -r $storage_iface_path/bInterfaceClass && $(<"$storage_iface_path/bInterfaceClass") == 08 ]] || {
      echo '指定接口不属于目标设备的 Mass Storage 接口。' >&2; exit 1;
    }
  else
    interface_paths=()
    mass_storage_paths=()
    for path in "$device":*; do
      [[ -r $path/bInterfaceClass ]] || continue
      interface_paths+=("$path")
      [[ $(<"$path/bInterfaceClass") == 08 ]] && mass_storage_paths+=("$path")
    done
    if ((${#mass_storage_paths[@]} == 1)); then
      storage_iface_path=${mass_storage_paths[0]}
      echo "自动选择 Mass Storage 接口: ${storage_iface_path##*/}"
    else
      echo "自动选择失败：发现 ${#mass_storage_paths[@]} 个 Mass Storage 候选接口。"
      echo '该设备的 USB 接口：'
      for index in "${!interface_paths[@]}"; do
        path=${interface_paths[index]}
        cls=$(interface_class "$path" bInterfaceClass)
        sub=$(interface_class "$path" bInterfaceSubClass)
        proto=$(interface_class "$path" bInterfaceProtocol)
        driver=$(interface_driver "$path")
        marker=''
        [[ $cls == 08 ]] && marker=' [可选存储接口]'
        printf '  %d) %-14s class=%-2s subclass=%-2s protocol=%-2s driver=%s%s\n' \
          "$((index + 1))" "${path##*/}" "$cls" "$sub" "$proto" "${driver:-none}" "$marker"
      done
      if ((${#mass_storage_paths[@]} == 0)); then
        echo '没有 Mass Storage 接口，无法安全执行 SCSI eject。' >&2
        exit 1
      fi
      if [[ ! -t 0 ]]; then
        echo '当前没有交互终端；请用 --interface 指定上面标出的存储接口。' >&2
        exit 1
      fi
      while true; do
        read -r -p "选择 [可选存储接口] 序号 (1-${#interface_paths[@]}): " choice || {
          echo '读取接口选择失败。' >&2; exit 1;
        }
        if [[ ! $choice =~ ^[0-9]+$ ]] || ((choice < 1 || choice > ${#interface_paths[@]})); then
          echo '序号无效，请重试。' >&2
          continue
        fi
        path=${interface_paths[choice-1]}
        if [[ $(interface_class "$path" bInterfaceClass) != 08 ]]; then
          echo '该接口不是 Mass Storage，不能用于 SCSI eject；请选择标有“可选存储接口”的接口。' >&2
          continue
        fi
        storage_iface_path=$path
        break
      done
    fi
  fi
  storage_iface=${storage_iface_path##*/}

  # Some kernels expose remove_id; others do not. Never depend on it for recovery.
  for remove_id in /sys/bus/usb-serial/drivers/generic/remove_id \
                   /sys/bus/usb/drivers/usbserial_generic/remove_id; do
    if [[ -e $remove_id ]]; then
      echo 'Removing stale usbserial_generic match 19d2:0548 ...'
      if ! "${priv[@]}" sh -c 'printf "%s %s" 19d2 0548 > "$1"' _ "$remove_id"; then
        echo '无法移除动态匹配；继续按接口解绑流程恢复。' >&2
      fi
      break
    fi
  done

  driver=$(interface_driver "$storage_iface_path")
  case $driver in
    '') ;;
    usb-storage) ;;
    usbserial_generic)
      echo "解绑抢占存储接口的 $driver ..."
      unbind_interface "$storage_iface_path" "$driver"
      ;;
    *) echo "存储接口由 $driver 驱动，拒绝更改。" >&2; exit 1 ;;
  esac
  if [[ $(interface_driver "$storage_iface_path") != usb-storage ]]; then
    echo "绑定 usb-storage: $storage_iface ..."
    bind_storage "$storage_iface"
  fi

  echo '发送标准 SCSI eject ...'
  "${priv[@]}" usb_modeswitch -v 19d2 -p 0548 -K || \
    echo 'usb_modeswitch 返回非零；继续监视 USB 重枚举。' >&2

  force_storage_rescan() {
    local current_device current_iface current_driver
    mapfile -t current_devices < <(usb_devices 0548)
    ((${#current_devices[@]} == 1)) || return 0
    current_device=${current_devices[0]}
    current_iface="$current_device:${storage_iface##*:}"
    [[ -r $current_iface/bInterfaceClass && $(<"$current_iface/bInterfaceClass") == 08 ]] || return 0
    current_driver=$(interface_driver "$current_iface")
    case $current_driver in
      usb-storage)
        unbind_interface "$current_iface" usb-storage
        ;;
      usbserial_generic)
        unbind_interface "$current_iface" usbserial_generic
        ;;
      '') ;;
      *) echo "重扫前接口由 $current_driver 驱动，跳过重绑。" >&2; return 0 ;;
    esac
    echo "重新绑定 usb-storage 以触发 LUN 扫描: ${current_iface##*/} ..."
    bind_storage "${current_iface##*/}"
  }

  switched=0
  for attempt in {1..20}; do
    mapfile -t composite_devices < <(usb_devices 0581)
    if ((${#composite_devices[@]} == 1)); then
      device=${composite_devices[0]}
      port=${device##*/}
      switched=1
      break
    fi
    if ((attempt == 2 || attempt == 7 || attempt == 12)); then
      force_storage_rescan
    fi
    sleep 1
  done
  if ((switched == 0)); then
    echo '未观察到 19d2:0581；请检查设备供电、USB 连接和内核日志。' >&2
    exit 1
  fi
fi

# usbserial_generic may claim ADB (ff/42/01) and Mass Storage (08) after 0581
# appears. Leave modem serial interfaces alone.
echo "清理 $port 上被 usbserial_generic 抢占的 ADB/存储接口 ..."
for path in "$device":*; do
  [[ -r $path/bInterfaceClass ]] || continue
  cls=$(interface_class "$path" bInterfaceClass)
  sub=$(interface_class "$path" bInterfaceSubClass)
  proto=$(interface_class "$path" bInterfaceProtocol)
  driver=$(interface_driver "$path")
  [[ $driver == usbserial_generic ]] || continue
  if [[ $cls == 08 || ( $cls == ff && $sub == 42 && $proto == 01 ) ]]; then
    echo "解绑 ${path##*/} (class=$cls subclass=$sub protocol=$proto) ..."
    unbind_interface "$path" "$driver"
  fi
done

# If invoked as `sudo script`, keep adb server state in the invoking user's home.
run_adb() {
  if ((EUID == 0)) && [[ -n ${SUDO_USER:-} && $SUDO_USER != root ]]; then
    command -v runuser >/dev/null || { echo '缺少 runuser，不能以调用用户重启 ADB。' >&2; return 1; }
    adb_home=$(getent passwd "$SUDO_USER" | cut -d: -f6)
    [[ -n $adb_home ]] || { echo "无法读取 $SUDO_USER 的 HOME。" >&2; return 1; }
    runuser -u "$SUDO_USER" -- env HOME="$adb_home" adb "$@"
  else
    adb "$@"
  fi
}

echo '重启调用用户的 ADB 服务 ...'
run_adb kill-server
run_adb start-server
for attempt in {1..20}; do
  adb_output=$(run_adb devices -l 2>&1 || true)
  if printf '%s\n' "$adb_output" | awk -v usb="usb:$port" 'index($0, usb) && $2 == "device" { found=1 } END { exit !found }'; then
    printf '%s\n' "$adb_output"
    echo "完成：19d2:0581 已枚举，ADB 在线（USB $port）。"
    exit 0
  fi
  sleep 1
done
printf '%s\n' "$adb_output"
echo "USB 已切到 19d2:0581，但 ADB 未在线。检查 lsusb -t 和权限/接口驱动。" >&2
exit 1
