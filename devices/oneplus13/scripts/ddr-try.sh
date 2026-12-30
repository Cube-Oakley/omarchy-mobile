#!/bin/bash
# ddr-try.sh LABEL [SECONDS]: the runtime reproduction of the DDR wake hang,
# for a boot without Wi-Fi (no PCIe vote) and with the DDR floor released by
# hand. Screen off, USB unbound (as if unplugged), then the SoC sleep
# counters and DDR low-power counts are logged to disk every 2 s; afterwards
# USB is rebound and the screen turned on. A reset in between means the wake
# out of DDR low power hung; the log shows the last counts before it.
# FAST=N samples every 0.1 s N times right after the unbind (the hang can
# come within 2 s). Run detached (setsid nohup ... </dev/null &): USB
# networking goes away.
label=$1 secs=${2:-60}
log=/var/log/oneplus13/ddr-try-$label.log
Q=/proc/1/root/sys/kernel/debug/qcom_stats
say() { echo "$(date -u +%T) $(cut -d' ' -f1 /proc/uptime) $*" >>"$log"; sync -f "$log"; }
counts() {
    for x in apss cxsd aosd ddr; do
        printf '%s=%s ' $x "$(sed -n 1p $Q/$x | awk '{print $2}')"
    done
    awk '/LPM/ {sub("Name:", "", $4); sub("count:", "", $5); printf "%s=%s ", $4, $5}' $Q/ddr_stats
}
export XDG_RUNTIME_DIR=/run/user/0
: >"$log"
say "boot $(cat /proc/sys/kernel/random/boot_id) modules: $(lsmod | awk '/^(icc_hold|rsc_vote|arc_floor|ath12k|qcom_pcie)/ {print $1}' | tr '\n' ' ')"
say "before $(counts)"
/root/.local/bin/omarchy-mobile-display off >/dev/null 2>&1
sleep 3
say "display off $(counts)"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
say "usb unbound"
for i in $(seq ${FAST:-0}); do
    sleep 0.1
    say "$(counts)"
done
end=$(($(cut -d. -f1 /proc/uptime) + secs))
while [ "$(cut -d. -f1 /proc/uptime)" -lt $end ]; do
    sleep 2
    say "$(counts)"
done
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind
sleep 3
# the rebound gadget comes back without its address
ip link set usb0 up 2>/dev/null
ip addr show usb0 2>/dev/null | grep -q 10.77.13.1 || ip addr add 10.77.13.1/30 dev usb0 2>/dev/null
/root/.local/bin/omarchy-mobile-display on >/dev/null 2>&1
say "survived $(counts)"
