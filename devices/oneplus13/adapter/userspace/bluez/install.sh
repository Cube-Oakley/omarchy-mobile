#!/bin/bash
# BlueZ 5.87-129 + AVRCP cover art (f564a39, obexd without libical) in place
# of Arch 5.87-2: bluetoothd swapped, obexd added.
# Backups in /root/op13-dev/bluez-arch-backup.
set -euo pipefail
St=/root/op13-dev/bluez-obex-stage
Bk=/root/op13-dev/bluez-arch-backup
[[ -e $Bk/bluetoothd ]] || { mkdir -p -m700 $Bk; cp -a /usr/lib/bluetooth/bluetoothd $Bk/; }
! ldd $St/usr/lib/bluetooth/bluetoothd | grep -q "not found"
! ldd $St/usr/lib/bluetooth/obexd | grep -q "not found"
for f in bluetoothd obexd; do
    cp $St/usr/lib/bluetooth/$f /usr/lib/bluetooth/$f.new
    command -v strip >/dev/null && strip /usr/lib/bluetooth/$f.new
    chmod 755 /usr/lib/bluetooth/$f.new
done
install -m644 $St/usr/share/dbus-1/services/org.bluez.obex.service /usr/share/dbus-1/services/org.bluez.obex.service
# A phone (major class phone, minor smartphone): car head units list phones
# when they search; BlueZ's default is "miscellaneous".
[[ -e $Bk/main.conf ]] || cp -a /etc/bluetooth/main.conf $Bk/
grep -q "^Class = 0x00020c$" /etc/bluetooth/main.conf ||
    sed -i "s/^#Class = 0x000100$/Class = 0x00020c/" /etc/bluetooth/main.conf
pkill -TERM -x bluetoothd || true
for n in {1..20}; do pgrep -x bluetoothd >/dev/null || break; sleep 0.25; done
mv -f /usr/lib/bluetooth/bluetoothd.new /usr/lib/bluetooth/bluetoothd
mv -f /usr/lib/bluetooth/obexd.new /usr/lib/bluetooth/obexd
sync
nohup /usr/lib/bluetooth/bluetoothd --nodetach >>/run/oneplus13-bluetoothd.log 2>&1 </dev/null &
echo $! >/run/oneplus13-bluetoothd.pid
for n in {1..30}; do
    if busctl get-property org.bluez /org/bluez/hci0 org.bluez.Adapter1 Powered 2>/dev/null | grep -qx "b true"; then
        busctl set-property org.bluez /org/bluez/hci0 org.bluez.Adapter1 Alias s "Omarchy OnePlus 13"
        echo "bluetoothd $(/usr/lib/bluetooth/bluetoothd --version) up and powered"
        exit 0
    fi
    sleep 1
done
echo "bluetoothd did not power the adapter" >&2
exit 1
