#!/bin/sh
# Detach the main API from adb-shell cleanup and keep its SMS cache fresh.
D=${SS_API_ROOT:-/mnt/userdata/proxy}
API=$D/current/bin/ss-api
umask 077
SS_API_ROOT=$D
SS_API_SMS_PORT=8081
SS_API_SMS_CACHE_TTL=2
SS_API_SMS_OUTBOX_DIR=/zfota/mf936-agent/local-outbox
SS_API_FOTA_ROOT=/zfota/mf936-agent
export SS_API_ROOT SS_API_SMS_PORT SS_API_SMS_CACHE_TTL SS_API_FOTA_ROOT SS_API_SMS_OUTBOX_DIR
echo "$$" > "$D/ss-api.pid" || exit 1
exec "$API" >> "$D/logs/ss-api.log" 2>&1
