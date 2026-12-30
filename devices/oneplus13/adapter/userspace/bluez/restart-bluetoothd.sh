#!/bin/bash
# On the OnePlus 13, as root: restart bluetoothd as start-native-bluetooth.sh
# starts it (after a main.conf change or a new binary). obexd and
# mpris-proxy in the session register again with the new bluetoothd.
set -euo pipefail
pkill -TERM -x bluetoothd || true
for n in {1..20}; do pgrep -x bluetoothd >/dev/null || break; sleep 0.25; done
nohup /usr/lib/bluetooth/bluetoothd --nodetach >>/run/oneplus13-bluetoothd.log 2>&1 </dev/null &
echo $! >/run/oneplus13-bluetoothd.pid
for n in {1..30}; do
    if busctl get-property org.bluez /org/bluez/hci0 org.bluez.Adapter1 Powered 2>/dev/null | grep -qx "b true"; then
        busctl set-property org.bluez /org/bluez/hci0 org.bluez.Adapter1 Alias s "Omarchy OnePlus 13"
        echo "bluetoothd up and powered"
        exit 0
    fi
    sleep 1
done
echo "bluetoothd did not power the adapter" >&2
exit 1
