#!/bin/bash
# plugged-sleep-ab.sh MINUTES (on the phone, as root, detached): plugged-
# sleep-power.sh back to back, one setting changed at a time: dark with
# Bluetooth on and off (what keeping it costs asleep; the Pixel's was
# 4.4 mA), then the always-on clock with Wi-Fi on and off (ath12k powers the
# chip down in every suspend and joins again at each minute's wake).
# Bluetooth and Wi-Fi are left as they were. This log lists the runs.
set -u
minutes=${1:-20}
out=/var/log/oneplus13/plugged-sleep-ab-$(date +%m%d-%H%M%S).log
last() { ls -t /var/log/oneplus13/plugged-sleep-off-* /var/log/oneplus13/plugged-sleep-ambient-* 2>/dev/null | head -1; }
run() {	# LABEL SCREEN
    bash /root/op13-dev/plugged-sleep-power.sh "$minutes" "$2"
    echo "$1: $(grep -h "end:" "$(last)")" >> "$out"
    sync -f "$out"
}
bt=$(bluetoothctl show 2>/dev/null | sed -n 's/^\s*Powered: //p' | head -1)
wifi=$(nmcli radio wifi)
echo "$(date +%T) bluetooth powered: $bt, wifi: $wifi" >> "$out"
timeout 10 bluetoothctl power on >/dev/null 2>&1
run "dark, bluetooth on" off
timeout 10 bluetoothctl power off >/dev/null 2>&1
run "dark, bluetooth off" off
[[ $bt == yes ]] && timeout 10 bluetoothctl power on >/dev/null 2>&1
nmcli radio wifi on
run "always-on clock, wifi on" ambient
nmcli radio wifi off
run "always-on clock, wifi off" ambient
nmcli radio wifi "$wifi"
echo done >> "$out"
sync -f "$out"
