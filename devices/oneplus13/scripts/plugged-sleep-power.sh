#!/bin/bash
# plugged-sleep-power.sh MINUTES [ambient] (on the phone, as root, detached:
# setsid nohup ... &): the average draw over MINUTES of sleep with the cable
# in. The charger input is stopped for the run (input_current_limit 0,
# docs/power.md "Measuring"; USB data stays up), the gadget soft-disconnects
# (no SSH meanwhile), the screen goes dark (or to the always-on clock), and
# the suspend adapter (root's, for its own call) sleeps again after each wake until
# the time is up, 1 s later (the shell holds 10 s after a wake it did not
# ask for: compare the wakes counted). The battery's charge counter (1 mAh
# steps, counting through suspend) gives the average; the gadget comes back
# after. The input does not: it stays stopped until the phone restarts
# (October 19: writing the limit back changed nothing, nor did a replug;
# a restart reloads the battery manager's firmware and it charged again). At 100% the gauge
# holds its counter (1 mAh in 30 minutes asleep) and corrects it in a jump
# once it lets go (51 mAh in 3 minutes): measure below full.
# Log: /var/log/oneplus13/plugged-sleep-*.log.
set -u
minutes=${1:-30} screen=${2:-off}
B=/sys/class/power_supply/qcom-battmgr-bat
U=/sys/class/power_supply/qcom-battmgr-usb
G=/sys/class/udc/a600000.usb
log=/var/log/oneplus13/plugged-sleep-$screen-$(date +%m%d-%H%M%S).log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh
limit=$(cat $U/input_current_limit)
(( $(cat $B/capacity) < 100 )) || say "warning: the battery reads full; its counter holds, then jumps"
say "start: $minutes min, $screen; battery $(cat $B/capacity)%, counter $(cat $B/charge_counter) uAh, input limit $limit"
echo 0 > $U/input_current_limit || { say "input could not be stopped"; exit 1; }
echo disconnect > $G/soft_connect
"${as_user[@]}" "$session_home/.local/bin/omarchy-mobile-display" "$screen" >/dev/null 2>&1
sleep 10
say "input stopped, gadget off: battery current $(cat $B/current_now) uA (positive: discharging)"
tick=; [[ $screen == ambient ]] && tick=$session_runtime/omarchy-mobile-minute-tick
# The charger allowed for these calls only (the environment, so root's
# adapter directly: pkexec would clear it). The allow file would let the
# shell's own loop sleep the phone too, and the two raced (EBUSY, minutes
# awake; October 19).
c0=$(cat $B/charge_counter) t0=$(date +%s) n=0 alarms=0 slept=0
while (( (left = minutes * 60 - ($(date +%s) - t0)) > 5 )); do
    out=$(env HOME=/root XDG_RUNTIME_DIR="$session_runtime" OP13_SUSPEND_ALLOW_CHARGING=1 \
        OMARCHY_MOBILE_MINUTE_TICK=$tick python3 /usr/local/lib/omarchy-mobile/oneplus13/suspend.py \
        --keep-dark --wake-after "$left" 2>&1)
    n=$((n + 1))
    [[ $out == *'"woke": "alarm"'* ]] && alarms=$((alarms + 1))
    s=$(sed -n 's/.*"slept": \([0-9.]*\).*/\1/p' <<<"$out"); slept=$(python3 -c "print(round($slept + ${s:-0}, 1))")
    say "sleep $n: $(cut -c1-140 <<<"$out")"
    sleep 1
done
c1=$(cat $B/charge_counter) t1=$(date +%s)
say "end: counter $c0 -> $c1 uAh in $((t1 - t0)) s ($slept s asleep, $n sleeps, $alarms ended on the alarm): $(( (c0 - c1) * 3600 / (t1 - t0) / 1000 )) mA average"
echo "$limit" > $U/input_current_limit
echo connect > $G/soft_connect
sleep 10
# The gadget's network again (as usb-sleep-test.sh does).
ip link set usb0 up 2>/dev/null
ip addr show usb0 2>/dev/null | grep -q 10.77.13.1 || ip addr add 10.77.13.1/30 dev usb0 2>/dev/null
say "input back ($(cat $U/input_current_limit)): battery current $(cat $B/current_now) uA (negative: charging); gadget $(cat $G/state)"
say done
