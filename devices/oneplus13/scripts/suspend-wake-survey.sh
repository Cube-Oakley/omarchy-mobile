#!/bin/bash
# suspend-wake-survey.sh LABEL [COUNT] [SECONDS]: what wakes the phone from
# suspend to RAM. With USB unbound (as if unplugged) and everything else as
# in normal use, suspends COUNT times with an RTC alarm of SECONDS and logs,
# per sleep: how long it lasted (wall clock), the wake IRQ, the wakeup
# sources whose event count changed, the interrupts that fired across it
# (/proc/interrupts, without IPIs and the arch timer; the one that woke the
# phone is among them when the kernel has no pm_wakeup_irq), and the SoC
# sleep counters and the battery's charge counter (the average current over
# a run is its drop over the elapsed time). Then
# rebinds USB (and its address). Run detached (setsid nohup ... &).
label=$1 count=${2:-6} secs=${3:-300}
log=/var/log/oneplus13/wake-survey-$label.log
Q=/proc/1/root/sys/kernel/debug/qcom_stats
say() { echo "$(date -u +%T) $*" >>"$log"; sync -f "$log"; }
counts() {
    for x in apss cxsd aosd ddr; do
        printf '%s=%s/%s ' $x "$(sed -n 1p $Q/$x | awk '{print $2}')" "$(sed -n 4p $Q/$x | awk '{print $3}')"
    done
    # The battery's coulomb count (uAh, 1 mAh steps; kernel/power/0001).
    printf 'charge=%s ' "$(cat /sys/class/power_supply/qcom-battmgr-bat/charge_counter 2>/dev/null)"
}
sources() { for w in /sys/class/wakeup/wakeup*; do echo "$(cat $w/name 2>/dev/null) $(cat $w/event_count 2>/dev/null)"; done; }
irqs() { cp /proc/interrupts "$1"; }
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
print('; '.join(f'{d}x {k} {n}' for d, k, n in rows if d > 0 and not any(s in n for s in skip) and not k.isalpha())[:600])
PY
}
: >"$log"
export XDG_RUNTIME_DIR=/run/user/0
/root/.local/bin/omarchy-mobile-display off >/dev/null 2>&1
sleep 3
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 5
say "usb unbound; $(counts)"
for i in $(seq "$count"); do
    sources >/run/wake-before
    irqs /run/irq-before
    t0=$(date +%s)
    echo 0 >/sys/class/rtc/rtc0/wakealarm
    echo "+$secs" >/sys/class/rtc/rtc0/wakealarm
    echo deep >/sys/power/mem_sleep
    echo mem >/sys/power/state
    rc=$?
    t1=$(date +%s)
    irqs /run/irq-after
    sources >/run/wake-after
    changed=$(diff /run/wake-before /run/wake-after | awk '/^>/ {print $2"="$3}' | tr '\n' ' ')
    say "sleep $i: $((t1 - t0)) s rc=$rc irq=$(cat /sys/power/pm_wakeup_irq 2>/dev/null) changed: $changed"
    fired=$(fired /run/irq-before /run/irq-after)
    say "  fired: $fired"
    say "  $(counts)"
    sleep 5
done
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind
sleep 5
ip link set usb0 up 2>/dev/null
ip addr show usb0 2>/dev/null | grep -q 10.77.13.1 || ip addr add 10.77.13.1/30 dev usb0 2>/dev/null
say "usb rebound"
