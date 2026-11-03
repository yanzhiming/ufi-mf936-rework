#!/bin/sh
# Manage the optional cloud SMS agent. Binding is explicit and stored in the
# protected agent config; an unbound device remains in local-only mode.
D=${SS_API_ROOT:-/mnt/userdata/proxy}
CONF=$D/agent/mf936-agent.conf
BIN=$D/agent/mf936-agent
PID=$D/agent/agent.pid
LOG=$D/agent/agent.log

running() {
  [ -r "$PID" ] || return 1
  read -r pid < "$PID" || return 1
  case "$pid" in ''|*[!0-9]*) return 1;; esac
  [ -r "/proc/$pid/comm" ] || return 1
  read -r name < "/proc/$pid/comm" || return 1
  [ "$name" = mf936-agent ] && kill -0 "$pid" 2>/dev/null
}

case "${1:-}" in
  status)
    running && { echo running; exit 0; }
    echo stopped
    exit 1
    ;;
  stop)
    if running; then
      kill "$pid" || exit 1
      sleep 2
      running && { echo 'agent did not stop' >&2; exit 1; }
    fi
    rm -f "$PID"
    echo 'agent stopped'
    ;;
  start)
    running && { echo 'agent already running'; exit 0; }
    rm -f "$PID"
    [ -x "$BIN" ] && [ -f "$CONF" ] || { echo 'agent binary or config missing' >&2; exit 1; }
    [ -x "$D/current/bin/daemon-runner" ] && [ -x "$D/current/bin/agent-launch.sh" ] || { echo 'agent launcher missing' >&2; exit 1; }
    grep -q '^cloud_enabled[[:space:]]*=[[:space:]]*1[[:space:]]*$' "$CONF" || { echo 'cloud is not bound' >&2; exit 1; }
    token=$(sed -n 's/^[[:space:]]*api_token[[:space:]]*=[[:space:]]*//p' "$CONF" | tail -n 1)
    [ "${#token}" -ge 16 ] || { echo 'device token is missing' >&2; exit 1; }
    "$D/current/bin/daemon-runner" /bin/sh "$D/current/bin/agent-launch.sh" || exit 1
    sleep 1
    if ! running; then rm -f "$PID"; echo 'agent failed to start; inspect agent.log' >&2; exit 1; fi
    echo 'agent started'
    ;;
  *) echo 'usage: agent-control.sh {start|stop|status}' >&2; exit 2 ;;
esac
