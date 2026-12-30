#!/bin/bash
# flip-taps.sh (phone, the harness app of camtest.sh): the front/back button
# and the mode strip by synthetic taps (touch-seq.py, panel pixels of the
# 1440x3168 screen; the button and labels where the layout of October 18 has
# them): times from the tap to the other camera's ready preview, a photo on
# each side (not empty, no .part left), flips from Night and Pro (basic
# processing). Test photos deleted.
A=/root/op13-dev/as-shell.sh
Q=/tmp/camtest/shell.qml
T=/root/op13-dev/touch-seq.py   # devices/pixel7pro/scripts/ui-tests/touch-seq.py
P=/root/Pictures/Camera
i() { $A quickshell ipc -p $Q call camera "$@" 2>/dev/null; }
now() { date +%s.%N; }
side() { i cameras | python3 -c "import sys,json; s=sys.stdin.read().split(' ',1); c=json.loads(s[1]); print(c[int(s[0])]['location'])" 2>/dev/null; }
# ready T0 [PROCESSING]: seconds from T0 to a preview with that processing (stock)
ready() { local t0=$1; for k in $(seq 300); do [[ "$(i state) $(i processing)" == preview*${2:-stock}* ]] && { python3 -c "print(round($(now) - $t0, 2))"; return; }; sleep 0.05; done; echo "never ($(i state) $(i processing))"; }
tap() { python3 $T tap:$1,$2 >/dev/null; }
FLIP="1047 2874"; NIGHT="378 2679"; PRO="570 2679"; PHOTO="159 2679"
shot() { local t0=$(now); i capture >/dev/null; for k in $(seq 120); do f=$(find $P -newermt @$t0 -name "*.jpg" | head -1); [ -n "$f" ] && break; sleep 0.1; done; sleep 0.5; echo "  photo $(stat -c %s "$f" 2>/dev/null) bytes after $(python3 -c "print(round($(now)-$t0-0.5,1))") s, parts: $(ls $P/*.part 2>/dev/null | wc -l)"; }
start=$(now)
$A bash /tmp/camtest/camtest.sh start >/dev/null
for k in $(seq 120); do [[ "$(i state) $(i processing)" == preview*stock* ]] && break; sleep 0.5; done
echo "start: $(side) $(i state) $(i processing)"
sleep 2; shot
t0=$(now); tap $FLIP; t0=$(python3 -c "print($t0 + 2.0)"); echo "flip tap -> $(side): $(ready $t0) s (from the tap)"; sleep 2; shot
t0=$(now); tap $FLIP; t0=$(python3 -c "print($t0 + 2.0)"); echo "flip tap -> $(side): $(ready $t0) s"; sleep 2
tap $NIGHT; sleep 0.5; echo "night tap: $(i processing)"; ready $(now) >/dev/null
t0=$(now); tap $FLIP; t0=$(python3 -c "print($t0 + 2.0)"); echo "flip from Night -> $(side): $(ready $t0) s, $(i processing)"; sleep 2; shot
t0=$(now); tap $FLIP; t0=$(python3 -c "print($t0 + 2.0)"); echo "flip back -> $(side): $(ready $t0) s, $(i processing)"; sleep 2
tap $PRO; sleep 1; ready $(now) basic >/dev/null; echo "pro tap: $(i processing)"
t0=$(now); tap $FLIP; t0=$(python3 -c "print($t0 + 2.0)"); echo "flip from Pro -> $(side): $(ready $t0 basic) s"; sleep 2; shot
$A grim -s 1 /tmp/camtest/flip-pro-front.png
t0=$(now); tap $FLIP; t0=$(python3 -c "print($t0 + 2.0)"); echo "flip back -> $(side): $(ready $t0 basic) s"; sleep 1
tap $PHOTO; sleep 1; ready $(now) >/dev/null
echo "errors: $(grep -cE "TypeError|ReferenceError|ERROR" /tmp/camtest/app.log)"
bash /tmp/camtest/camtest.sh stop >/dev/null
find $P -newermt @$start -type f -delete; echo done
