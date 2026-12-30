#!/bin/bash
# preview-fps.sh [SECONDS] [hires] (on the phone, as root): the installed
# Omarchy Camera's viewfinder rate in the light at hand, as the desktop's
# account, with a lab copy of the owner's settings (50 MP off, or on with
# "hires"; the owner's own stay as they are). Prints the viewfinder's frames
# a second (OMARCHY_CAMERA_FPS_LOG), how long the HAL holds each submission
# (APS_SUBMIT_TIMING) and the light the stock decisions saw (lux index:
# lower is brighter; ISO; exposure), so a daylight run compares with a dark
# one. APS_EXTRA="APS_X=1 ..." adds lab switches. Needs
# /root/op13-dev/as-desktop.sh (ui-tests/as-desktop.sh).
set -u
secs=${1:-15} hires=${2:-}
A=/root/op13-dev/as-desktop.sh
Q=$(ls /home/*/.config/quickshell/omarchy-mobile-apps/camera/shell.qml /root/.config/quickshell/omarchy-mobile-apps/camera/shell.qml 2>/dev/null | head -1)
L=/run/cam-hal/data/local/omarchy-aps
owner=$(dirname "$(dirname "$(dirname "$(dirname "$(dirname "$Q")")")")")
i() { $A quickshell ipc -p "$Q" call camera "$@" 2>/dev/null; }
[[ $(pgrep -fc "quickshell .*-p $Q") == 0 ]] || { echo "the camera is open; not testing" >&2; exit 1; }
state=$(mktemp -d /tmp/preview-fps.XXXXXX)
mkdir -p "$state/omarchy-mobile"
cp -a "$owner/.local/state/omarchy-mobile/grants" "$state/omarchy-mobile/" 2>/dev/null
want=false; [[ $hires == hires ]] && want=true
sed -E "s/\"hiRes\":(true|false)/\"hiRes\":$want/" "$owner/.local/state/omarchy-mobile/camera.json" > "$state/omarchy-mobile/camera.json"
chown -R --reference="$owner" "$state"
rm -rf "$L"/app_photo_*
$A env APS_KEEP_JOBS=1 APS_SUBMIT_TIMING=1 ${APS_EXTRA:-} OMARCHY_CAMERA_FPS_LOG=1 XDG_STATE_HOME="$state" \
    OMARCHY_CAMERA_IGNORE_SCREEN=1 setsid quickshell -n -p "$Q" >"$state/app.log" 2>&1 </dev/null &
for _ in $(seq 80); do [[ "$(i state) $(i processing)" == preview*stock* ]] && break; sleep 0.5; done
echo "camera: [$(i state)] [$(i processing)], 50 MP $want"
sleep "$secs"
grep "viewfinder:" "$state/app.log" | tail -3 | sed 's/.*viewfinder/viewfinder/'
grep -hE "^(submit|in flight|fence wait|buffer request)" "$L"/app_photo_*/raw.log 2>/dev/null | tail -4
for o in "$L"/app_photo_*.idle/output-*; do
    f=$(ls -v "$o"/decision-[0-9]*.tsv 2>/dev/null | tail -1)
    [[ -n $f ]] && awk -F'\t' '/^algo_visualization_value/ {split($2, v, ";"); print "decision: ISO " v[3] ", exposure " v[8] / 1e6 " ms, lux index " v[10]}' "$f"
done | sort | uniq -c | sort -rn | head -3
pkill -f "^quickshell -n -p $Q"
sleep 3
rm -rf "$L"/app_photo_* "$state"
rm -f "$L"/sockets/*.sock
