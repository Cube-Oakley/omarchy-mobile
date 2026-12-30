#!/bin/bash
# overnight-snapshot.sh LABEL [DIR]: what a night's battery is spent on,
# taken before and after (as root on the OnePlus 13). Compare two of them:
# the battery and its coulomb counter, suspend counts, the SoC's sleep
# states (qcom_stats: how deep the phone got), every wakeup source and
# interrupt, each process's CPU time, network bytes, and where the sleep
# policy's logs stood (so the night's lines can be cut out of them).
#
#   overnight-snapshot.sh evening     (now)
#   overnight-snapshot.sh --at 06:30 morning   (waits, detached, until then:
#       the wait only counts while the phone is awake, so it is taken at the
#       first wake after that time)
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
set -uo pipefail
if [[ ${1:-} == --at ]]; then
    at=${2/:/}; shift 2
    while (( 10#$(date +%H%M) < 10#$at || 10#$(date +%H) >= 12 )); do sleep 30; done
fi
label=${1:?label}
dir=${2:-/var/log/oneplus13/overnight}
mkdir -p "$dir"
out=$dir/$(date +%Y%m%d-%H%M%S)-$label.txt
B=/sys/class/power_supply/qcom-battmgr-bat
U=/sys/class/power_supply/qcom-battmgr-usb
S=$session_home/.local/state/omarchy-mobile
{
    echo "== time"
    date -Is
    echo "boottime $(cut -d' ' -f1 /proc/uptime)"
    python3 -c 'import time; print("monotonic", round(time.monotonic(), 1))'
    echo "== battery"
    for f in capacity charge_counter voltage_now current_now temp status cycle_count; do
        echo "$f $(cat $B/$f 2>/dev/null)"
    done
    echo "usb_online $(cat $U/online 2>/dev/null) input_limit $(cat $U/input_current_limit 2>/dev/null)"
    echo "== suspend_stats"
    for f in /sys/power/suspend_stats/*; do echo "$(basename "$f") $(cat "$f" 2>/dev/null | head -1)"; done
    echo "== qcom_stats"
    for f in /proc/1/root/sys/kernel/debug/qcom_stats/*; do
        echo "-- $(basename "$f")"; cat "$f" 2>/dev/null
    done
    echo "== wakeup_sources (name event_count wakeup_count total_time_ms)"
    for w in /sys/class/wakeup/*; do
        echo "$(cat $w/name) $(cat $w/event_count) $(cat $w/wakeup_count) $(cat $w/total_time_ms)"
    done
    echo "== interrupts"
    cat /proc/interrupts
    echo "== processes (pid comm elapsed cputime args)"
    ps -eo pid=,comm=,etime=,time=,args= | cut -c1-200
    echo "== net"
    cat /proc/net/dev
    echo "== logs (lines)"
    for f in $S/sleep.log $S/battery-history.jsonl \
             /run/oneplus13-motion.log $session_runtime/omarchy-mobile-display.log; do
        echo "$f $(wc -l < "$f" 2>/dev/null)"
    done
} > "$out" 2>&1
sync
echo "$out"
