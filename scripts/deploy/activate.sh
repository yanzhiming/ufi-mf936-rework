#!/bin/sh
# Run from an uploaded staging release on the device; never starts a proxy.
set -eu
D=${SS_API_ROOT:-/mnt/userdata/proxy}
mode=install
if [ "${1:-}" = --rollback ]; then mode=rollback; shift; fi
id=${1:-}
case "$id" in ''|*[!A-Za-z0-9_-]*) echo 'invalid release id' >&2; exit 2;; esac
[ "$(id -u)" = 0 ] || { echo 'root required' >&2; exit 1; }
dest=$D/releases/$id
if [ "$mode" = rollback ]; then
  stage=$dest
  [ -d "$stage" ] || { echo 'release not found' >&2; exit 1; }
else
  stage=$D/staging/$id
  [ -d "$stage" ] && [ ! -e "$dest" ] || { echo 'staging missing or release already exists' >&2; exit 1; }
fi
for f in /proc/[0-9]*/comm; do
  [ -r "$f" ] || continue
  read -r name < "$f" || continue
  case "$name" in ss-api|ss-sms-api|ss-local|ss-redir) echo "stop management services before switching" >&2; exit 1;; esac
done
# This device's BusyBox md5sum lacks -c. Compare each digest explicitly.
verify() {
  cd "$stage" || return 1
  [ -f MANIFEST.md5 ] || return 1
  [ -s MANIFEST.md5 ] || return 1
  while read -r expected file; do
    [ "${#expected}" -eq 32 ] || return 1
    case "$expected" in *[!0-9a-f]*) return 1;; esac
    case "$file" in ''|/*|*..*|*[!A-Za-z0-9_./-]*) return 1;; esac
    [ -f "$file" ] || return 1
    actual=$(md5sum "$file") || return 1
    actual=${actual%% *}
    [ "$actual" = "$expected" ] || { echo "checksum mismatch: $file" >&2; return 1; }
  done < MANIFEST.md5
  files=$(find . -type f | wc -l) || return 1
  listed=$({ cat MANIFEST.md5; echo MANIFEST.md5; } | wc -l) || return 1
  [ "$listed" -eq "$files" ]
}
(verify) || { echo 'release integrity check failed' >&2; exit 1; }
[ -f "$stage/www/index.html" ] && [ -f "$stage/bin/ss-api" ] && [ -f "$stage/bin/switch-release" ] && [ -f "$stage/bin/pid-match" ] || exit 1
if [ "$mode" != rollback ]; then
  [ -f "$stage/bin/ip-ready" ] && [ -f "$stage/bin/boot.sh" ] && [ -f "$stage/bin/api-launch.sh" ] && [ -f "$stage/bin/agent-launch.sh" ] && [ -f "$stage/bin/stock-shortcuts.sh" ] || exit 1
chmod 755 "$stage/bin"/*
for f in "$stage/www"/*; do
  [ -e "$f" ] || continue
  if [ -d "$f" ]; then chmod 755 "$f" || exit 1; else chmod 644 "$f" || exit 1; fi
  if [ -d "$f" ]; then
    for child in "$f"/*; do
      [ -e "$child" ] || continue
      if [ -d "$child" ]; then chmod 755 "$child" || exit 1; else chmod 644 "$child" || exit 1; fi
    done
  fi
done
fi
chmod 755 "$stage/bin"/*
mkdir -p "$D/releases" "$D/configs" "$D/logs"
chmod 700 "$D/configs"
sync
[ "$mode" = rollback ] || mv "$stage" "$dest"
"$dest/bin/switch-release" "$D" "$id"
sync
echo "release $id activated; service and proxy remain stopped"
