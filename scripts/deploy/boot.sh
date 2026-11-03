#!/bin/sh
# Run once in the background from the end of /etc/rc, after userdata mounts.
# Shadowsocks was removed from this project; boot only starts the management
# service that serves the new admin UI and proxies whitelisted goform calls.
D=${SS_API_ROOT:-/mnt/userdata/proxy}
LOG=$D/logs/boot.log
log() { echo "$*" >> "$LOG"; }
mkdir -p "$D/logs" || exit 1
log 'boot: waiting for LAN address'
ready=no
for attempt in 1 2 3 4 5 6 7 8 9 10 11 12; do
  if "$D/current/bin/ip-ready" 192.168.0.1; then ready=yes; break; fi
  sleep 5
done
if [ "$ready" != yes ]; then log 'boot: LAN unavailable; no processes started'; exit 1; fi
if sh "$D/current/bin/local-dns.sh" >> "$LOG" 2>&1; then
  log 'boot: local hostnames configured on device DNS'
else
  log 'boot: local DNS hostname setup failed'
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
