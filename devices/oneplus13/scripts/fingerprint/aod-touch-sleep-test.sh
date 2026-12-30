#!/bin/bash
# aod-touch-sleep-test.sh SECONDS: the always-on display with its fingerprint
# sensor through suspend, as the desktop's account has it. Shows the
# clock with the touchscreen left on (Settings → Security's flag), unbinds
# USB (as if unplugged), runs the suspend adapter with minute ticks for
# SECONDS as the shell's sleep loop does, then rebinds USB. Logs what woke it,
# the time asleep, the touch interrupt's count and any touch driver warnings
# (October 19: a touch during suspend entry killed the touchscreen and its
# held line ended every later sleep at once). Run detached as root:
#   setsid nohup aod-touch-sleep-test.sh 120 >/dev/null 2>&1 &
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
set -u
secs=${1:-120}
runtime=$session_runtime
log=/var/log/oneplus13/aod-touch-$(date +%m%d-%H%M%S).log
as_desktop=/root/op13-dev/as-desktop.sh
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
touch_irq() { awk '/oneplus13-touch/ {s=0; for (i=2; i<=9; i++) s+=$i; print s}' /proc/interrupts; }
echo 1 >"$runtime/omarchy-mobile-ambient-touch"
"$as_desktop" "$session_home/.local/bin/omarchy-mobile-display" idle ambient >/dev/null 2>&1
sleep 5
mark=$(dmesg | tail -1 | sed -E 's/^\[ *([0-9]+\.[0-9]+)\].*/\1/')
inhibited=$(for d in /sys/class/input/input*; do [[ $(cat $d/name) == 'OnePlus 13 S3910 native touch' ]] && cat $d/inhibited; done)
say "start: $secs s; screen=$(cat $runtime/omarchy-mobile/screen) touch inhibited=$inhibited irq=$(touch_irq) charge=$(cat /sys/class/power_supply/qcom-battmgr-bat/charge_counter)"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 3
t0=$(date +%s)
# Sleeps again after wakes nobody asked for (the modem's and DSPs' messages
# read "unknown"), as the shell's loop does, until the time is up, the
# screen lights, or a touch, the power key or an alarm wakes it.
while (( $(date +%s) - t0 < secs )); do
    left=$(( secs - ($(date +%s) - t0) ))
    result=$(OP13_SUSPEND_ALLOW_CHARGING=1 XDG_RUNTIME_DIR=$runtime \
        OMARCHY_MOBILE_MINUTE_TICK=$runtime/omarchy-mobile-minute-tick \
        python3 /usr/local/lib/omarchy-mobile/oneplus13/suspend.py --keep-dark --wake-after "$left" 2>&1)
    say "adapter after $(( $(date +%s) - t0 )) s: $result"
    say "  pm_wakeup_irq=$(cat /sys/power/pm_wakeup_irq 2>/dev/null) irq=$(touch_irq) screen=$(cat $runtime/omarchy-mobile/screen)"
    [[ $result == *'"woke": "unknown"'* || $result == *'"woke": "error"'* ]] || break
    [[ $(cat $runtime/omarchy-mobile/screen) == ambient ]] || break
    sleep 2
done
say "  charge=$(cat /sys/class/power_supply/qcom-battmgr-bat/charge_counter)"
sleep 4
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind
sleep 2
ip addr add 10.77.13.1/30 dev usb0 2>/dev/null; ip link set usb0 up 2>/dev/null
say "  touch driver: $(dmesg | awk -v m="$mark" '{t=$1; gsub(/[\[\]]/,"",t)} t+0>m+0' | grep -E 'oneplus13-tcm|Attempted to sync' | tail -14 | tr '\n' '|')"
say "  suspends: $(dmesg | awk -v m="$mark" '{t=$1; gsub(/[\[\]]/,"",t)} t+0>m+0' | grep -c 'PM: suspend entry') entries, $(dmesg | awk -v m="$mark" '{t=$1; gsub(/[\[\]]/,"",t)} t+0>m+0' | grep -c 'Wakeup pending') aborted"
say "done"
