#!/bin/bash
# Unattended uplink test: call NUMBER (only an owner-approved one), wait for
# an answer, optionally inject a TX DTMF tone (needs the voice_debug_cfg
# development parameter), and report how long the call survives. Without
# uplink packets the network releases a VoLTE call ~20 s after answer.
#   call-test.sh NUMBER [HOLD_SECONDS=45] [RING_SECONDS=40]   (BEEP_AT=seconds, default 5; none disables)
set -u
number=$1 hold=${2:-45} ring=${3:-40} beep_at=${BEEP_AT:-5}
phone=/root/.local/bin/omarchy-mobile-phone
state() {
    "$phone" status | python3 -c 'import json,sys
d = json.load(sys.stdin); c = d["calls"]
print(c[0]["state"] if c else "none")'
}
"$phone" dial "$number" >/dev/null || { echo 'dial failed'; exit 1; }
SECONDS=0 answered= beeped=
while :; do
    s=$(state) t=$SECONDS
    if [[ $s == active && -z $answered ]]; then
        answered=$t; echo "answered after ${t}s"
    fi
    if [[ -z $answered ]]; then
        case $s in
            none|terminated) echo "ended before answer after ${t}s"; exit 2 ;;
        esac
        if (( t >= ring )); then
            echo 'no answer'; "$phone" hangup-all >/dev/null; exit 2
        fi
    else
        a=$(( t - answered ))
        if [[ $s != active ]]; then echo "call ended ${a}s after answer ($s)"; exit 1; fi
        if [[ -z $beeped && $beep_at != none && $a -ge $beep_at && -w /sys/module/snd_q6apm/parameters/voice_debug_cfg ]]; then
            echo 'tx 4287 08001121 c 0 02b904b9 3e8 20800' \
                >/sys/module/snd_q6apm/parameters/voice_debug_cfg 2>/dev/null && echo "beep at ${a}s"
            beeped=1
        fi
        if (( a >= hold )); then
            echo "still up ${a}s after answer: uplink flowing"
            "$phone" hangup-all >/dev/null; exit 0
        fi
    fi
    sleep 1
done
