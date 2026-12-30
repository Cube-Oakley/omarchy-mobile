#!/bin/bash
# pinchtest.sh TAG [VAR=VALUE...] (phone, as root, Omarchy Camera closed): the
# lab viewfinder at FROM (default 10), a real two-finger pinch (pinch.py beside
# this) spreading D0 -> D1 panel pixels over MS ms, twice, with screenshots of
# GEOM (logical) as fast as grim goes until 3 s after; output in /tmp/pinch-TAG.
# With APS_PREVIEW_DUMP=N APS_PREVIEW_DUMP_SKIP=1 the collector also keeps the
# HAL's own viewfinder frames from the first pinch (live-zoom-*.i420, 1920x1440
# I420, and live-zoom.tsv: frame, time from the first step, zoom asked, frame's
# zoom, SAT's ActiveCameraMask, MasterCamera, shown).
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
A=/root/op13-dev/as-desktop.sh Q=$session_home/.config/quickshell/omarchy-mobile-apps/camera/shell.qml
i() { $A quickshell ipc -p $Q call camera "$@" 2>/dev/null; }
L=/run/cam-hal/data/local/omarchy-aps; tag=$1; shift; G=${GEOM:-40,200 400x500}; O=/tmp/pinch-$tag
[[ $(pgrep -fc "^quickshell -n .*camera/shell.qml") == 0 ]] || { echo busy; exit 1; }
rm -rf $L/app_photo_* $O; mkdir -p $O; chmod 1777 $O
$A "$session_home/.local/bin/omarchy-mobile-display" on >/dev/null 2>&1
dmesg -w --since now 2>/dev/null | grep --line-buffered -E "handle_res_info" > $O/res.log &
$A env APS_KEEP_JOBS=1 APS_FENCE_TIMING=1 "$@" XDG_CONFIG_HOME=/tmp/camtest/lab-config XDG_STATE_HOME=/tmp/camtest/lab-state OMARCHY_CAMERA_IGNORE_SCREEN=1 setsid quickshell -n -p $Q >$O/app.log 2>&1 </dev/null &
for k in $(seq 80); do [[ "$(i state) $(i processing)" == preview*stock* ]] && break; sleep 0.5; done
for round in 1 2; do
  i zoom ${FROM:-10} >/dev/null; sleep 5
  python3 "$(dirname "$0")/pinch.py" 720 1300 ${D0:-400} ${D1:-800} ${MS:-1200} 0 $O/down-$round &
  p=$!; n=0
  while [[ ! -e $O/down-$round ]]; do sleep 0.01; done
  t0=$(date +%s%N)
  while (( ($(date +%s%N) - t0) / 1000000 < ${MS:-1200} + 3300 )); do
    n=$((n+1)); ms=$(( ($(date +%s%N) - t0) / 1000000 )); $A grim -g "$G" $O/$round-$(printf %03d $n)-${ms}ms.png 2>/dev/null
  done
  wait $p; echo "round $round: $n shots" >> $O/marks
done
pkill -f "^quickshell -n -p $Q"; sleep 3; pkill -f "^dmesg -w --since now$"
for j in $L/app_photo_*; do grep -h "" $j/raw.log; done > $O/raw.log 2>/dev/null
find $L/app_photo_* -name "live-zoom*" -exec cp {} $O/ \;
rm -rf $L/app_photo_*; rm -f $L/sockets/*.sock
cat $O/marks
