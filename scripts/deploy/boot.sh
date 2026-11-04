#!/bin/sh
# Run once in the background from the end of /etc/rc, after userdata mounts.
# Shadowsocks was removed from this project; boot only starts the management
# service that serves the new admin UI and proxies whitelisted goform calls.
D=${SS_API_ROOT:-/mnt/userdata/proxy}
LOG=$D/logs/boot.log
log() { echo "$*" >> "$LOG"; }
mkdir -p "$D/logs" || exit 1
if ! grep -q ' /zfota ' /proc/mounts; then log 'boot: FOTA partition is not mounted; services not started'; exit 1; fi
mkdir -p /zfota/mf936-agent/local-outbox /zfota/mf936-agent/agent-data || { log 'boot: FOTA storage unavailable'; exit 1; }
chmod 700 /zfota/mf936-agent /zfota/mf936-agent/local-outbox /zfota/mf936-agent/agent-data
# /etc/rc initializes 12 MiB zram before userdata is mounted. Re-size it here,
# before starting the web service and cloud agent, so the setting survives reboot
# without modifying the read-only root filesystem. If the live swap cannot be
# safely migrated or reconfigured, keep/restore the vendor 12 MiB setting.
resize_zram() {
  zsys=/sys/block/zram0
  zdev=/dev/zram0
  target=20971520
  vendor_size=12582912
  [ -r "$zsys/disksize" ] && [ -w "$zsys/reset" ] || { log 'boot: zram resize interface unavailable; keeping vendor setting'; return 0; }
  current=$(cat "$zsys/disksize" 2>/dev/null)
  [ "$current" = "$target" ] && { log 'boot: zram already 20 MiB'; return 0; }
  if grep -q '^/dev/zram0[[:space:]]' /proc/swaps; then
    if ! swapoff "$zdev"; then log 'boot: zram swapoff failed; keeping vendor setting'; return 0; fi
  fi
  if echo 1 > "$zsys/reset" 2>/dev/null &&
     echo "$target" > "$zsys/disksize" 2>/dev/null &&
     mkswap "$zdev" >/dev/null 2>&1 && swapon "$zdev"; then
    current=$(cat "$zsys/disksize" 2>/dev/null)
    if [ "$current" = "$target" ] && grep -q '^/dev/zram0[[:space:]]' /proc/swaps; then
      log 'boot: zram configured to 20 MiB'
      return 0
    fi
  fi
  log 'boot: zram resize failed; attempting vendor 12 MiB fallback'
  swapoff "$zdev" >/dev/null 2>&1
  if echo 1 > "$zsys/reset" 2>/dev/null &&
     echo "$vendor_size" > "$zsys/disksize" 2>/dev/null &&
     mkswap "$zdev" >/dev/null 2>&1 && swapon "$zdev"; then
    log 'boot: restored vendor 12 MiB zram'
  else
    log 'boot: zram fallback failed; inspect /proc/swaps'
  fi
}
resize_zram
log 'boot: waiting for LAN address'
ready=no
for attempt in 1 2 3 4 5 6 7 8 9 10 11 12; do
  if "$D/current/bin/ip-ready" 192.168.0.1; then ready=yes; break; fi
  sleep 5
done
if [ "$ready" != yes ]; then log 'boot: LAN unavailable; no processes started'; exit 1; fi
if sh "$D/current/bin/stock-shortcuts.sh" >> "$LOG" 2>&1; then
  log 'boot: vendor factory login with management links mounted'
else
  log 'boot: could not mount factory management links'
fi
if ! sh "$D/current/bin/manage.sh" status >/dev/null 2>&1; then
  if ! sh "$D/current/bin/manage.sh" start >> "$LOG" 2>&1; then
    log 'boot: management service failed; no retry this boot'
    exit 1
  fi
fi
log 'boot: management service started'
if grep -q '^cloud_enabled[[:space:]]*=[[:space:]]*1[[:space:]]*$' "$D/agent/mf936-agent.conf" 2>/dev/null; then
  if sh "$D/current/bin/agent-control.sh" start >> "$LOG" 2>&1; then
    log 'boot: cloud agent started'
  else
    log 'boot: cloud agent start failed; inspect agent/agent.log'
  fi
else
  log 'boot: cloud agent not bound; local-only mode'
fi
