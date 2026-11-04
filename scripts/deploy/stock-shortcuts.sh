#!/bin/sh
# Keep the vendor login page and authentication flow; append only two links.
set -eu
D=${SS_API_ROOT:-/mnt/userdata/proxy}
WEB=${SS_API_WEB_ROOT:-/etc_ro/web}
LOGIN=$WEB/tmpl/login.html
INDEX=$WEB/index.html
CONF=$D/config
SOURCE=$CONF/factory-login-template.html
INDEX_SOURCE=$CONF/factory-index.html
CSS_SOURCE=$D/current/bin/stock-login-mobile.css
[ "$(id -u)" = 0 ] || exit 1
[ -s "$LOGIN" ] || { echo "missing factory login template: $LOGIN" >&2; exit 1; }
[ -s "$INDEX" ] || { echo "missing factory index: $INDEX" >&2; exit 1; }
[ -s "$CSS_SOURCE" ] || { echo "missing mobile login styles: $CSS_SOURCE" >&2; exit 1; }
mkdir -p "$CONF"
chmod 700 "$CONF"

# Recover the pristine vendor template saved by the previous login selector.
if [ ! -s "$SOURCE" ]; then
  if grep -Fq "$LOGIN" /proc/mounts; then umount "$LOGIN" || exit 1; fi
  cp "$LOGIN" "$SOURCE.tmp"
  chmod 644 "$SOURCE.tmp"
  mv "$SOURCE.tmp" "$SOURCE"
fi
if grep -Fq "$LOGIN" /proc/mounts; then umount "$LOGIN" || exit 1; fi
if [ ! -s "$INDEX_SOURCE" ]; then
  if grep -Fq "$INDEX" /proc/mounts; then umount "$INDEX" || exit 1; fi
  cp "$INDEX" "$INDEX_SOURCE.tmp"
  chmod 644 "$INDEX_SOURCE.tmp"
  mv "$INDEX_SOURCE.tmp" "$INDEX_SOURCE"
fi
if grep -Fq "$INDEX" /proc/mounts; then umount "$INDEX" || exit 1; fi
cp "$SOURCE" "$CONF/stock-links.html.tmp"
MOBILE_CSS=$(tr -d '\r\n' < "$CSS_SOURCE")
case "$MOBILE_CSS" in *'|'*|*'&'*) echo 'mobile CSS contains an unsafe sed replacement character' >&2; exit 1;; esac
sed "s|<form id=\"frmLogin\"|<style>$MOBILE_CSS</style><form id=\"frmLogin\"|; s|</form>|<div class=\"field-group ufi-entry-links\"><div class=\"field-group_l textRight\">\\&nbsp;</div><div class=\"field-group_r\"><a class=\"btn-1\" href=\"http://192.168.0.1:8080/\" target=\"_blank\" rel=\"noopener\">焕新后台</a><a class=\"btn-1\" href=\"http://192.168.0.1:8081/\" target=\"_blank\" rel=\"noopener\">短信管理</a></div><div class=\"clear\"></div></div></form>|" "$SOURCE" > "$CONF/stock-links.html.tmp"
grep -q 'ufi-entry-links' "$CONF/stock-links.html.tmp" || { rm -f "$CONF/stock-links.html.tmp"; echo 'could not find original login button insertion point' >&2; exit 1; }
chmod 644 "$CONF/stock-links.html.tmp"
mv "$CONF/stock-links.html.tmp" "$CONF/stock-links.html"
mount --bind "$CONF/stock-links.html" "$LOGIN"
sed 's|<meta name="viewport" initial-scale="1.0" />|<meta name="viewport" content="width=device-width, initial-scale=1.0" />|' "$INDEX_SOURCE" > "$CONF/mobile-index.html.tmp"
grep -q 'name="viewport" content="width=device-width, initial-scale=1.0"' "$CONF/mobile-index.html.tmp" || { echo 'could not patch factory viewport metadata' >&2; exit 1; }
chmod 644 "$CONF/mobile-index.html.tmp"
mv "$CONF/mobile-index.html.tmp" "$CONF/mobile-index.html"
mount --bind "$CONF/mobile-index.html" "$INDEX"

echo 'vendor factory login retained; responsive viewport and 8080/8081 links mounted'
