#!/bin/sh
# Invoke via a persistent device-side supervisor/AT shell, not an ADB shell.
D=${SS_API_ROOT:-/mnt/userdata/proxy}
PID=$D/ss-api.pid
API=$D/current/bin/ss-api
running() {
  [ -r "$PID" ] || return 1
  read -r pid < "$PID" || return 1
  case "$pid" in ''|*[!0-9]*) return 1;; esac
  [ -r "/proc/$pid/comm" ] || return 1
  read -r name < "/proc/$pid/comm" || return 1
  [ "$name" = ss-api ] || return 1
  "$D/current/bin/pid-match" "$D" "$pid" bin/ss-api
}
case "${1:-}" in
 start)
  if running; then echo 'service already running' >&2; exit 1; fi
  for f in /proc/[0-9]*/comm; do
    [ -r "$f" ] || continue
    read -r name < "$f" || continue
    [ "$name" != ss-api ] || { echo 'another ss-api process is running' >&2; exit 1; }
  done
  [ -x "$API" ] && [ -x "$D/current/bin/api-launch.sh" ] && [ -x "$D/current/bin/daemon-runner" ] && [ -f "$D/api.token" ] || { echo 'release, launcher or token missing' >&2; exit 1; }
  chmod 600 "$D/api.token" || exit 1
  rm -f "$PID"
  "$D/current/bin/daemon-runner" /bin/sh "$D/current/bin/api-launch.sh" || exit 1
  sleep 2
  if ! running; then rm -f "$PID"; echo 'service failed; inspect logs/ss-api.log' >&2; exit 1; fi
  echo 'service started (HTTP ports 8080 + 8081)'
  ;;
 stop)
  if running; then kill "$pid" || exit 1; sleep 1; if running; then echo 'service did not stop' >&2; exit 1; fi; fi
  rm -f "$PID"
  echo 'service stopped'
  ;;
 status) if running; then echo running; else echo stopped; exit 1; fi ;;
 *) echo 'usage: manage.sh {start|stop|status}' >&2; exit 1;;
esac
