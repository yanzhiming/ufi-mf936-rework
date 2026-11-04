#!/bin/sh
# Keep the cloud agent detached from adb-shell process cleanup.
D=${SS_API_ROOT:-/mnt/userdata/proxy}
BIN=$D/agent/mf936-agent
CONF=$D/agent/mf936-agent.conf
FOTA=${MF936_FOTA_ROOT:-/zfota/mf936-agent}
LOG=$FOTA/agent.log
echo "$$" > "$D/agent/agent.pid" || exit 1
exec "$BIN" -f -c "$CONF" >> "$LOG" 2>&1
