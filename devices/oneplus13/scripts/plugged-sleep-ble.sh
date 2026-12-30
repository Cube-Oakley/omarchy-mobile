#!/bin/bash
# plugged-sleep-ble.sh MINUTES ADDRESS (on the phone, as root, detached): what
# a phone key's scan costs asleep. ADDRESS (an LE public address, nothing
# advertising) is added as a wake device (MGMT add-device, remote-wakeup
# flag), so the kernel keeps an LE passive scan through each suspend; dark
# sleep is measured (plugged-sleep-power.sh) at the kernel's suspend scan
# (11.25 ms every 1.28 s) and at 30 ms every 300 ms. The device and the
# default scan are put back after.
set -u
minutes=${1:-20} address=$2
out=/var/log/oneplus13/plugged-sleep-ble-$(date +%m%d-%H%M%S).log
last() { ls -t /var/log/oneplus13/plugged-sleep-off-* | head -1; }
timeout 5 btmgmt add-device -a 0 -t 1 "$address" >/dev/null 2>&1
timeout 5 btmgmt set-flags -f 1 -t 1 "$address" >/dev/null 2>&1
timeout 5 btmgmt set-sysconfig -v 000f:2:0008 0010:2:1200 >/dev/null 2>&1
bash /root/op13-dev/plugged-sleep-power.sh "$minutes" off
echo "wake device, scan 11.25 ms / 1.28 s: $(grep -h "end:" "$(last)")" >> "$out"
timeout 5 btmgmt set-sysconfig -v 000f:2:e001 0010:2:3000 >/dev/null 2>&1
bash /root/op13-dev/plugged-sleep-power.sh "$minutes" off
echo "wake device, scan 30 ms / 300 ms: $(grep -h "end:" "$(last)")" >> "$out"
timeout 5 btmgmt set-sysconfig -v 000f:2:0008 0010:2:1200 >/dev/null 2>&1
timeout 5 btmgmt del-device -t 1 "$address" >/dev/null 2>&1
echo done >> "$out"
sync -f "$out"
