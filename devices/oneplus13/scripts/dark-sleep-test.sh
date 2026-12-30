#!/bin/bash
# dark-sleep-test.sh SECONDS [live|paused]: the phone dark under the always-on
# display (face down or in a pocket: ambient-sleep) through suspend, as the
# shell's loop runs it: USB unbound as if unplugged, the suspend adapter with
# --keep-dark and no minute tick, again after each wake until SECONDS are up.
# paused lets the clock's sensors go first (omarchy-mobile-sensors-paused),
# as the adapter does under the visible clock. Logs each sleep, the
# interrupts that fired and the wakeup sources that counted, and the charge
# counter. October 20: unplugged face down after the alarm, every suspend
# woke at once for 53 minutes. Run detached as root:
#   setsid nohup dark-sleep-test.sh 180 live >/dev/null 2>&1 &
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
set -u
secs=${1:-180} mode=${2:-live}
R=$session_runtime
log=/var/log/oneplus13/dark-sleep-$(date +%m%d-%H%M%S)-$mode.log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
charge() { cat /sys/class/power_supply/qcom-battmgr-bat/charge_counter 2>/dev/null; }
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
print('; '.join(f'{d}x {k} {n}' for d, k, n in rows if d > 0 and not any(s in n for s in skip) and not k.isalpha())[:900])
PY
}
say "start: $secs s, sensors $mode; screen=$(cat $R/omarchy-mobile/screen 2>/dev/null) asleep=$(ls $R/omarchy-mobile*asleep* 2>/dev/null | tr '\n' ' ')monitors=$(pgrep -fc '^monitor-sensor') charge=$(charge)"
if [[ $mode == paused ]]; then
    echo $$ >"$R/omarchy-mobile-sensors-paused"
    chown "$session_uid:$session_gid" "$R/omarchy-mobile-sensors-paused"
    sleep 4
    say "  paused: monitors=$(pgrep -fc '^monitor-sensor')"
fi
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 3
sources >/run/dark-wk-before
cp /proc/interrupts /run/dark-irq-before
c0=$(charge) t0=$(date +%s) n=0
while (( $(date +%s) - t0 < secs )); do
    left=$(( secs - ($(date +%s) - t0) ))
    r=$(OP13_SUSPEND_ALLOW_CHARGING=1 XDG_RUNTIME_DIR=$R \
        python3 /usr/local/lib/omarchy-mobile/oneplus13/suspend.py --keep-dark --wake-after "$left" 2>&1)
    n=$((n + 1))
    say "  $n after $(( $(date +%s) - t0 )) s: $r"
    [[ $(cat $R/omarchy-mobile/screen 2>/dev/null) == on ]] && { say "  screen on: stop"; break; }
    sleep 2
done
t1=$(date +%s) c1=$(charge)
cp /proc/interrupts /run/dark-irq-after
sources >/run/dark-wk-after
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind
sleep 2
ip addr add 10.77.13.1/30 dev usb0 2>/dev/null; ip link set usb0 up 2>/dev/null
[[ $mode == paused ]] && rm -f "$R/omarchy-mobile-sensors-paused"
say "  wakeup sources: $(diff /run/dark-wk-before /run/dark-wk-after | awk '/^>/ {print $2"="$3}' | tr '\n' ' ')"
say "  fired: $(fired /run/dark-irq-before /run/dark-irq-after)"
say "  charge $c0 -> $c1 uAh over $((t1 - t0)) s"
say "done"
