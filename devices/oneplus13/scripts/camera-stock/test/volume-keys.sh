#!/bin/bash
# volume-keys.sh (phone): the installed Omarchy Camera's volume-key shutter,
# through a synthetic uinput keyboard (Hyprland -> shell -> claim -> app):
# Volume Up and Down each take a photo and leave the media volume alone, a
# held key takes one; with the camera closed the keys step the volume again
# (down, then up: put back). Test photos deleted. Copy beside it:
# devices/pixel7pro/scripts/ui-tests/key-seq.py.
A=/root/op13-dev/as-shell.sh
Q=/root/.config/quickshell/omarchy-mobile-apps/camera/shell.qml
K=$(dirname "$0")/key-seq.py
R=/run/user/0/omarchy-mobile
i() { $A quickshell ipc -p $Q call camera "$@" 2>/dev/null; }
vol() { $A /root/.local/bin/omarchy-mobile-volume | python3 -c "import sys,json; print(json.load(sys.stdin)[\"groups\"][\"media\"][\"percent\"])"; }
P=/root/Pictures/Camera
start=$(date +%s.%N)
v0=$(vol); echo "volume before: $v0"
XDG_RUNTIME_DIR=/run/user/0 WAYLAND_DISPLAY=wayland-1 OMARCHY_CAMERA_IGNORE_SCREEN=1 $A setsid quickshell -n -p $Q > /tmp/camtest/prod-app.log 2>&1 < /dev/null &
for k in $(seq 120); do [[ "$(i state) $(i processing)" == preview*stock* ]] && break; sleep 0.5; done
app=$(pgrep -f "^quickshell -n -p $Q" | head -1)
sleep 2
echo "app pid $app, claim [$(cat $R/volume-claim)]"
for key in up down; do
	t0=$(date +%s.%N)
	python3 $K down:vol$key wait:60 up:vol$key >/dev/null
	for k in $(seq 100); do [ -n "$(find $P -newermt @$t0 -type f | head -1)" ] && break; sleep 0.1; done
	echo "$key: photo $(find $P -newermt @$t0 -type f | xargs -n1 basename 2>/dev/null | tr "\n" " ")after $(python3 -c "print(round($(date +%s.%N)-$t0-0.6,1))") s; key file [$(cat $R/volume-key)]; volume $(vol)"
	sleep 3
	for k in $(seq 40); do [[ "$(i state) $(i processing)" == preview*stock* ]] && break; sleep 0.25; done
done
# A held key: one photo, no repeats
t0=$(date +%s.%N)
python3 $K down:volup wait:1500 up:volup >/dev/null
sleep 4
echo "held 1.5 s: $(find $P -newermt @$t0 -type f | wc -l) photo(s); volume $(vol)"
echo "errors: $(grep -cE "TypeError|ReferenceError|ERROR" /tmp/camtest/prod-app.log)"
pkill -f "^quickshell -n -p $Q"; sleep 3
for k in $(seq 75); do pgrep -f "aps-photo-supervisor.py|/cam-aps-burst" >/dev/null || break; sleep 0.2; done
echo "closed; claim [$(cat $R/volume-claim)]"
python3 $K down:voldown wait:60 up:voldown >/dev/null; sleep 1.5
echo "camera closed, Volume Down: volume $(vol)"
python3 $K down:volup wait:60 up:volup >/dev/null; sleep 1.5
echo "Volume Up: volume $(vol)"
find $P -newermt @$start -type f -delete; echo done
