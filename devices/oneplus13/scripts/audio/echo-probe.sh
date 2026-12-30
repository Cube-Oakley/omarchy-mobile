#!/bin/bash
# Uplink test against a public echo line (owner-approved numbers only):
# dial, select the echo with network DTMF (independent of our audio path),
# put the earpiece amp on its Music profile so its feedback is measurable,
# inject in-band tones into TX (voice_debug_cfg development parameter) and
# look for them in the amplifier feedback. Needs a boot without the speaker
# protection graph. Never switches profiles in a way that reopens the graphs.
#   echo-probe.sh NUMBER [KEY=3] [MENU_WAIT=17] [SECONDS=40]
set -u
number=${1:?Specify a test number you have permission to call} key=${2:-3} menu_wait=${3:-17} seconds=${4:-40}
here=$(dirname "$0")
phone=/root/.local/bin/omarchy-mobile-phone
param=/sys/module/snd_q6apm/parameters/voice_debug_cfg
call() {
    "$phone" status | python3 -c 'import json,sys
c = json.load(sys.stdin)["calls"]; print(*(c[0]["id"], c[0]["state"]) if c else ("-", "none"))'
}
"$phone" dial "$number" >/dev/null || exit 1
for i in $(seq 60); do read -r id state < <(call); [[ $state == active ]] && break; sleep 0.5; done
[[ $state == active ]] || { echo "not answered ($state)"; "$phone" hangup-all >/dev/null; exit 2; }
if [[ ${STOCK_POST:-} == 1 ]]; then
    # What stock's PAL sends right after both voice graphs start (captured
    # October 14): vendor module 0x10001132 enabled (tag 0xC0000103) on RX
    # 0x43F6 and TX 0x431E, then the calibration keys with their fourth key.
    echo "rx 43f6 1000109a 2 0 1" >"$param" &&
    echo "tx 431e 1000109a 2 0 1" >"$param" &&
    echo "rx4 4 0800116b 28 0 11c05000 4 08001166 3 080011b6 0 08001167 0 08001500 0" >"$param" &&
        echo "sent stock's post-start parameters"
fi
amixer -c0 -q cset name='Top Profile Set' Music
python3 "$here/voice-bench.py" --seconds "$seconds" --no-haptics --format S32_LE >/dev/null 2>&1 &
bench=$!
sleep "$menu_wait"
[[ $key == none ]] || "$phone" dtmf "$id" "$key" >/dev/null && echo "sent network DTMF $key at ${menu_wait}s"
sleep 5
for t in 1 2 3 4; do
    echo "tx 4287 08001121 c 0 02b904b9 320 22000" >"$param" && echo "tone at ~$((menu_wait + 5 + (t - 1) * 4))s"
    sleep 4
done
wait "$bench"
read -r id state < <(call)
"$phone" hangup-all >/dev/null
echo "call state at end: $state"
python3 "$here/tone-detect.py" /run/voice-bench.wav | grep -E 'TONE|windows'
