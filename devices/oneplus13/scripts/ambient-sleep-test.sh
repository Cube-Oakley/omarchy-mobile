#!/bin/bash
# ambient-sleep-test.sh [--wait-unplug] [SECONDS [dark]]: the always-on display
# through suspend (with dark: the same sleep with the screen off, for
# comparison). --wait-unplug: start it over USB, then pull the cable; it
# begins 10 s after the cable is out (up to 10 minutes), so the charge
# counter measures the battery alone.
# Shows the always-on clock, unbinds USB (as if unplugged), runs the suspend
# adapter with minute ticks for SECONDS (300) as the shell's sleep loop does
# under ambientSleep, then rebinds USB (and its address). Logs the adapter's
# result, the SoC sleep counters and the battery's charge counter before and
# after (unplugged, the average current is its drop over the elapsed time),
# each wake's time awake (suspend exit to the next entry), panel warnings
# (a hold the panel did not keep) and DSI errors, and the panel's refresh
# (its test TE, TLMM 85) after, and what woke it: the wakeup sources whose
# event count changed and the interrupts that fired across the call (this
# kernel has no pm_wakeup_irq). The charger is allowed for this call only (the
# shell's own sleep loop slept the phone for 81 minutes through a /run file
# left for a test, October 16). Run detached (setsid nohup ... &), as root.
wait_unplug=
[[ ${1:-} == --wait-unplug ]] && { wait_unplug=1; shift; }
secs=${1:-300} screen=${2:-ambient}
if [[ -n $wait_unplug ]]; then
    for _ in $(seq 600); do
        [[ $(cat /sys/class/power_supply/qcom-battmgr-usb/online 2>/dev/null) == 0 ]] && break
        sleep 1
    done
    sleep 10
fi
log=/var/log/oneplus13/ambient-sleep-$(date +%m%d-%H%M).log
Q=/proc/1/root/sys/kernel/debug/qcom_stats
PANEL=/sys/module/panel_oneplus_aa569/parameters
mkdir -p /var/log/oneplus13
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
counts() {
    for x in apss cxsd aosd ddr; do
        printf '%s=%s ' $x "$(sed -n 1p $Q/$x | awk '{print $2}')"
    done
    printf 'charge=%s' "$(cat /sys/class/power_supply/qcom-battmgr-bat/charge_counter 2>/dev/null)"
}
te() { python3 /root/op13-dev/gpio-edges.py /dev/gpiochip8 85 3 | tail -1; }
sources() { for w in /sys/class/wakeup/wakeup*; do echo "$(cat $w/name 2>/dev/null) $(cat $w/event_count 2>/dev/null)"; done; }
fired() {
    python3 - "$1" "$2" <<'PY'
import sys
def load(path):
    out = {}
    for line in open(path).read().splitlines()[1:]:
        f = line.split()
        if not f or not f[0].endswith(':'):
            continue
        n = 1
        while n < len(f) and f[n].isdigit():
            n += 1
        out[f[0][:-1]] = (sum(int(x) for x in f[1:n]), ' '.join(f[n:]))
    return out
a, b = load(sys.argv[1]), load(sys.argv[2])
rows = sorted(((b[k][0] - a.get(k, (0,))[0], k, b[k][1]) for k in b), reverse=True)
skip = ('IPI', 'arch_timer', 'Rescheduling', 'Function call', 'Timer broadcast')
print('; '.join(f'{d}x {k} {n}' for d, k, n in rows if d > 0 and not any(s in n for s in skip) and not k.isalpha())[:700])
PY
}
export XDG_RUNTIME_DIR=/run/user/0
/root/.local/bin/omarchy-mobile-display "$([[ $screen == dark ]] && echo off || echo ambient)" >/dev/null 2>&1
sleep 5
# The kernel log's own time (it stops in suspend; /proc/uptime does not).
mark=$(dmesg | tail -1 | sed -E 's/^\[ *([0-9]+\.[0-9]+)\].*/\1/')
say "start: $secs s; ambient=$(cat $PANEL/ambient) hold=$(cat $PANEL/ambient_hold) screen=$(cat $XDG_RUNTIME_DIR/omarchy-mobile/screen); $(counts)"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 3
sources >/run/ambient-wake-before
cp /proc/interrupts /run/ambient-irq-before
t0=$(date +%s)
result=$(OP13_SUSPEND_ALLOW_CHARGING=1 OMARCHY_MOBILE_MINUTE_TICK=$XDG_RUNTIME_DIR/omarchy-mobile-minute-tick \
    /root/.config/omarchy-mobile/suspend --keep-dark --wake-after "$secs" 2>&1)
t1=$(date +%s)
say "adapter after $((t1 - t0)) s: $result"
cp /proc/interrupts /run/ambient-irq-after
sources >/run/ambient-wake-after
say "  wakeup sources: $(diff /run/ambient-wake-before /run/ambient-wake-after | awk '/^>/ {print $2"="$3}' | tr '\n' ' ')"
say "  fired: $(fired /run/ambient-irq-before /run/ambient-irq-after)"
say "after: ambient=$(cat $PANEL/ambient) screen=$(cat $XDG_RUNTIME_DIR/omarchy-mobile/screen); $(counts)"
dmesg | awk -v u="$mark" 'match($0, /^\[ *[0-9]+\.[0-9]+\]/) { if (substr($0, 2, RLENGTH - 2) + 0 > u) print }' >/run/ambient-sleep-kmsg
python3 - /run/ambient-sleep-kmsg <<'PY' >>"$log"
import re, sys
exit_at, awake = None, []
for line in open(sys.argv[1]):
    m = re.match(r'\[\s*([0-9.]+)\]', line)
    if not m:
        continue
    t = float(m.group(1))
    if 'PM: suspend exit' in line:
        exit_at = t
    elif 'PM: suspend entry' in line and exit_at is not None:
        awake.append(t - exit_at)
        exit_at = None
print(f'  awake per wake (s): {" ".join(f"{a:.2f}" for a in awake) or "none"}')
PY
grep -E 'aa569|always-on display lost|dsi_err|dsi_cmds|DSI|dpu' /run/ambient-sleep-kmsg | head -10 | sed 's/^/  kernel: /' >>"$log"
say "TE: $(te)"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind
sleep 5
ip link set usb0 up 2>/dev/null
ip addr show usb0 2>/dev/null | grep -q 10.77.13.1 || ip addr add 10.77.13.1/30 dev usb0 2>/dev/null
say "usb rebound"
