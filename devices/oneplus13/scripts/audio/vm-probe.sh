#!/bin/bash
# Uplink probe without a listener: call the phone's own voicemail on
# speakerphone, record the amplifier feedback (needs a boot without the
# speaker protection graph), and optionally send an in-band DTMF tone into TX
# (voice_debug_cfg development parameter). Voicemail answering the tone
# early shows that uplink audio reaches the network.
#   vm-probe.sh NUMBER [DTMF_AT_SECONDS|none] [WORD=03ad05c5 ("#")]
set -u
number=$1 at=${2:-none} tone=${3:-03ad05c5}
here=$(dirname "$0")
phone=/root/.local/bin/omarchy-mobile-phone
param=/sys/module/snd_q6apm/parameters/voice_debug_cfg
state() {
    "$phone" status | python3 -c 'import json,sys
c = json.load(sys.stdin)["calls"]; print(c[0]["state"] if c else "none")'
}
"$phone" dial "$number" >/dev/null || exit 1
for i in $(seq 80); do [[ $(state) == active ]] && break; sleep 0.5; done
[[ $(state) == active ]] || { echo 'not answered'; "$phone" hangup-all >/dev/null; exit 2; }
"$phone" audio speaker on >/dev/null 2>&1 || /root/.config/omarchy-mobile/call-audio speaker on >/dev/null
python3 "$here/voice-bench.py" --seconds 22 --no-haptics --format S32_LE --window-ms 250 \
    >/run/vm-probe.txt 2>&1 &
if [[ $at != none ]]; then
    sleep "$at"
    echo "tx 4287 08001121 c 0 $tone 12c 22000" >"$param" && echo "tone at ${at}s"
fi
wait
"$phone" hangup-all >/dev/null
# One mark per 250 ms: '#' speech-level feedback, '.' quiet; a row is 2 s.
grep -E '^ +[0-9]' /run/vm-probe.txt |
    awk '{ if (NR % 8 == 1) printf "%6s ", $1; printf "%s", ($3 > -70 ? "#" : "."); if (NR % 8 == 0) print "" }'
echo
