#!/bin/sh
# Detach the main API from adb-shell cleanup and keep its SMS cache fresh.
D=${SS_API_ROOT:-/mnt/userdata/proxy}
API=$D/current/bin/ss-api
umask 077
SS_API_ROOT=$D
SS_API_ALT_HOST='ufi.atour.life:8080'
SS_API_SMS_PORT=8081
SS_API_SMS_ALT_HOST='sms.atour.life:8081'
SS_API_ALT_ORIGIN='http://sms.atour.life:8081'
SS_API_ALT_ORIGIN2='http://ufi.atour.life:8080'
SS_API_SMS_CACHE_TTL=2
export SS_API_ROOT SS_API_ALT_HOST SS_API_SMS_PORT SS_API_SMS_ALT_HOST SS_API_ALT_ORIGIN SS_API_ALT_ORIGIN2 SS_API_SMS_CACHE_TTL
echo "$$" > "$D/ss-api.pid" || exit 1
exec "$API" >> "$D/logs/ss-api.log" 2>&1
