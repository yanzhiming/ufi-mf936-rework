#!/bin/sh
# Recreate dnsmasq with local aliases; DHCP leases stay with udhcpd.
DNS=/bin/dnsmasq
[ -x "$DNS" ] || exit 1
for f in /proc/[0-9]*/comm; do
  [ -r "$f" ] || continue
  read -r name < "$f" || continue
  [ "$name" = dnsmasq ] || continue
  pid=${f#/proc/}
  pid=${pid%/comm}
  kill "$pid" 2>/dev/null || exit 1
done
sleep 1
"$DNS" -i br0 -r /etc_rw/dnsmasq.conf -x /tmp/dnsmasq.pid \
  -A /ufi.atour.life/192.168.0.1 \
  -A /sms.atour.life/192.168.0.1 || exit 1
sleep 1
for f in /proc/[0-9]*/comm; do
  [ -r "$f" ] || continue
  read -r name < "$f" || continue
  [ "$name" = dnsmasq ] && exit 0
done
exit 1
