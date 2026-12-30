#!/bin/bash
# powercycle-timing-test.sh [SECS] (on the phone, as root, detached): one
# sleep without WoWLAN, the chip powered off in suspend and booted on the
# wake (the mode before October 20 noon), with the kernel's per-device PM
# times (pm_print_times), to see where the wake's time goes. WoWLAN and the
# timing switch are put back after. USB is unbound as if unplugged.
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
set -u
secs=${1:-15}
R=$session_runtime
log=/var/log/oneplus13/powercycle-timing-$(date +%m%d-%H%M%S).log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
phy=$(basename /sys/class/ieee80211/*)
restore() {
    echo 0 >/sys/power/pm_print_times
    iw phy "$phy" wowlan enable disconnect
    echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind 2>/dev/null
    sleep 2
    ip addr add 10.77.13.1/30 dev usb0 2>/dev/null; ip link set usb0 up 2>/dev/null
}
trap restore EXIT
iw phy "$phy" wowlan disable
say "start: wowlan $(iw phy "$phy" wowlan show | head -1)"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 3
dmesg -C
echo 1 >/sys/power/pm_print_times
say "sleep: $(OP13_SUSPEND_ALLOW_CHARGING=1 XDG_RUNTIME_DIR=$R \
    python3 /usr/local/lib/omarchy-mobile/oneplus13/suspend.py --keep-dark --wake-after "$secs" 2>&1)"
echo 0 >/sys/power/pm_print_times
for n in {1..30}; do
    nmcli -t -f DEVICE,STATE dev | grep -qx 'wlp1s0:connected' && break
    sleep 1
done
say "wifi connected again after $n s"
dmesg >"${log%.log}.dmesg"
say "done"
