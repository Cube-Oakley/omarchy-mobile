#!/bin/bash
# mode-sweep.sh (phone, dev harness): every mode of Omarchy Camera once in
# the test app (camtest.sh, /tmp/camtest), each one's output listed: photo,
# night, portrait, scan, video, slow motion, time-lapse, long exposure, a
# panorama with the phone still (none), photo again. Everything it made is
# removed after (photos, stock jobs, the trash's new files).
A=/root/op13-dev/as-shell.sh
i() { $A quickshell ipc -p /tmp/camtest/shell.qml call camera "$@" 2>/dev/null; }
P=/root/Pictures/Camera
waitpreview() { for k in $(seq 80); do s=$(i state); case "$s" in preview*) return 0;; esac; sleep 0.25; done; echo "  (no preview: $s)"; }
newest() { find $P -newermt @$1 -type f | head -3 | tr '\n' ' '; }
shot() { t0=$(date +%s.%N); i capture >/dev/null; for k in $(seq 120); do [ -n "$(newest $t0)" ] && break; sleep 0.1; done; sleep 0.5; echo "$1: $(newest $t0| xargs -n1 basename 2>/dev/null | tr '\n' ' ') ($(i processing))"; }
rec() { t0=$(date +%s.%N); i shutter >/dev/null; sleep $2; i shutter >/dev/null; for k in $(seq 100); do [ -n "$(newest $t0)" ] && break; sleep 0.1; done; sleep 1; echo "$1: $(newest $t0| xargs -n1 basename 2>/dev/null | tr '\n' ' ')"; }
start=$(date +%s.%N)
$A bash /tmp/camtest/camtest.sh start >/dev/null
for k in $(seq 60); do p=$(i processing); case "$(i state) $p" in preview*stock*) break;; esac; sleep 0.5; done
shot photo
i live true >/dev/null; sleep 2.5; shot live; i live false >/dev/null
i watermark true >/dev/null; shot watermark; i watermark false >/dev/null
i mode night >/dev/null; sleep 3; waitpreview; shot night; i mode common >/dev/null; sleep 2; waitpreview
i portrait true >/dev/null; sleep 2; waitpreview; shot portrait; i portrait false >/dev/null
i xpan true true >/dev/null; sleep 1; shot xpan; i xpan false false >/dev/null
i tiltShift true 0.5 1 >/dev/null; sleep 1; shot tilt-shift; i tiltShift false 0.5 1 >/dev/null
i scanMode true >/dev/null; sleep 2; waitpreview; t0=$(date +%s.%N); i capture >/dev/null; for k in $(seq 100); do case "$(i scan)" in *IMG_*) break;; esac; sleep 0.2; done; sleep 1; i scanSave enhanced; sleep 4; echo "scan: $(newest $t0 | xargs -n1 basename | tr '\n' ' ')"; i scanMode false >/dev/null
i video true; sleep 4; waitpreview; rec video 2
# (Slow motion is left out: one 240 fps session in about fifteen hangs the
# GPU and takes Hyprland down with it, see camera-algorithms.md; SLOWMO=1
# runs it.)
[[ ${SLOWMO:-0} == 1 ]] && { i videoQuality slow240 >/dev/null; sleep 4; waitpreview; rec slowmo 2; }
i timeLapse 15 >/dev/null; sleep 4; waitpreview; rec timelapse 3
i longExposure 2 average >/dev/null; sleep 4; waitpreview; t0=$(date +%s.%N); i shutter >/dev/null; sleep 3.5; echo "long: $(newest $t0 | xargs -n1 basename | tr '\n' ' ')"
i panorama true >/dev/null; sleep 3; waitpreview; i shutter >/dev/null; sleep 2; i shutter >/dev/null; sleep 1; echo "panorama (still phone): $(i recording)"
i panorama false >/dev/null
i dual pip >/dev/null; sleep 5; waitpreview; echo "dual view: $(i dual pip)"; rec dual-pip 2; i dual split >/dev/null; sleep 2; rec dual-split 2; i dual off >/dev/null
i video false; sleep 4; waitpreview; shot photo-again
echo "errors: $(grep -cE "TypeError|ReferenceError|ERROR" /tmp/camtest/app.log)"
bash /tmp/camtest/camtest.sh stop >/dev/null
find $P -newermt @$start -type f -delete
rm -rf /run/cam-hal/data/local/omarchy-aps/app_photo_*
find /root/.local/share/Trash -newermt @$start -type f -delete 2>/dev/null
echo "left: $(ls $P | wc -l)"
