#!/bin/bash
# ddr-wake-vote-test.sh [SECONDS]: does DDR wake from its low power state
# when the wake set asks it for little? Every DDR-sleep suspend so far woke
# into a hang below Linux (docs/power.md, October 14-16); our wake set asks
# MC0 for a high peak (y 4512, the CPU bandwidth monitors' vote) where
# stock's asked about 1823. This unbinds both CPU bandwidth monitors (their
# votes go), lets the PCIe root port reach D3 (pci-d3-root: the link goes
# down and PCIe drops its DDR vote), unloads the DDR floor, turns the screen
# off, unbinds USB and suspends with an RTC alarm (20 s), then puts it all
# back. resume-trace leaves breadcrumbs in the PMIC RTC alarm register that
# survive a reset (0xa5000021 at syscore resume ... 0xa5000025 after the
# notifier; the plain alarm time if no Linux resume ran). A hang resets the
# phone about 50 s after the wake, or hangs until a long power-key press:
# run only with the owner present, detached, as root.
# WAKEHOLD=1: the floor comes back for the active and wake sets only (tag 3,
# 1 kBps), so DDR still sleeps but its wake asks for the lowest frequency.
# Without it the wake set has no DDR vote at all, and nothing asks DDR to
# come back: a hang either way (the first run, 22:05).
# WAKEPEAK=KBPS (with WAKEHOLD=1): that peak instead of 1 kBps, so the wake
# set asks DDR for a high frequency whatever the CPU bandwidth monitors
# measured last. October 20: both passing runs of the 19th woke with MC0 at
# y 4512, the failing one of the 20th at y 666.
# KEEPBWMON=1: the CPU bandwidth monitors stay bound (production). With the
# SoCCP parked in D3 (kernel/tools/soccp-boot.c and soccp-ctl.c) this is the
# plain DDR-sleep test.
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
secs=${1:-20}
floor=/opt/oneplus13-audio/root/lib/modules/$(uname -r)/extra/icc-hold.ko
log=/var/log/oneplus13/ddr-wake-vote-$(date +%m%d-%H%M%S).log
Q=/proc/1/root/sys/kernel/debug/qcom_stats
dev=/root/op13-dev
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
counts() { for x in apss cxsd aosd ddr; do printf '%s=%s ' $x "$(sed -n 1p $Q/$x | awk '{print $2}')"; done; }
say "start: $secs s; $(counts)"
insmod $dev/resume-trace-107.ko 2>/dev/null; insmod $dev/pci-d3-root-107.ko 2>/dev/null
say "modules: $(lsmod | awk '/^(resume_trace|pci_d3_root|icc_hold|icc_bwmon) / {printf "%s ", $1}')"
[ "${KEEPBWMON:-}" = 1 ] || for d in /sys/bus/platform/drivers/qcom-bwmon/*.pmu; do echo "${d##*/}" >/sys/bus/platform/drivers/qcom-bwmon/unbind; done
say "soccp D-state $($dev/rd32 0x1fda000 | cut -d' ' -f3)"
say "bwmon left bound: $(ls -d /sys/bus/platform/drivers/qcom-bwmon/*.pmu 2>/dev/null | wc -l)"
rmmod icc_hold && say "floor unloaded"
if [ "${WAKEHOLD:-}" = 1 ]; then
    insmod $floor dev=1c00000.pcie path=pcie-mem avg=1 peak=${WAKEPEAK:-1} tag=3 && say "floor back for active and wake only (tag 3, peak ${WAKEPEAK:-1})"
fi
/root/op13-dev/as-desktop.sh "$session_home/.local/bin/omarchy-mobile-display" off >/dev/null 2>&1
sleep 4
for w in /sys/bus/pci/devices/*/power/wakeup; do echo disabled >"$w"; done
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 5
say "usb unbound; wake set now: $(python3 $dev/rsc-tcs-read.py 2>&1 | grep 'wake ' | tr '\n' ' ')"
echo 0 >/sys/class/rtc/rtc0/wakealarm; echo "+$secs" >/sys/class/rtc/rtc0/wakealarm
echo deep >/sys/power/mem_sleep
say "suspending; sleep set: $(python3 $dev/rsc-tcs-read.py 2>&1 | grep 'sleep ' | tr '\n' ' ')"
echo mem >/sys/power/state; rc=$?
say "RESUMED rc=$rc wake_irq=$(cat /sys/power/pm_wakeup_irq 2>/dev/null) $(counts) soccp=$($dev/rd32 0x1fda000 | cut -d' ' -f3)"
say "ddr lpm: $(awk -F'[:\t]' '/LPM/ {printf "%s=%s ", $2, $4}' $Q/ddr_stats)"
grep -E "LPM|Freq" $Q/ddr_stats >>"$log"
rmmod icc_hold 2>/dev/null
insmod $floor dev=1c00000.pcie path=pcie-mem avg=1 peak=1 && say "floor back"
for d in 240b3400.pmu 240b7400.pmu; do echo $d >/sys/bus/platform/drivers/qcom-bwmon/bind 2>/dev/null; done
say "bwmon bound: $(ls -d /sys/bus/platform/drivers/qcom-bwmon/*.pmu 2>/dev/null | wc -l)"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind; sleep 5
ip link set usb0 up 2>/dev/null; ip addr show usb0 2>/dev/null | grep -q 10.77.13.1 || ip addr add 10.77.13.1/30 dev usb0 2>/dev/null
dmesg | grep -iE "error|fail|timeout|PM: " | grep -v "calling\|returned 0" | tail -10 >>"$log"
say "done"
