#!/bin/bash
# install-stock-shading.sh: give Omarchy Camera's stills stock's lens shading.
# For each sensor, reads stock's lsc502_ofe_v2 tables from the private tuning
# binaries (out/fp-survey/odm/lib64/camera/com.qti.tuned.<module>.bin, via
# chi-lsc.py) and installs them as /etc/omarchy-mobile/camera/shading/<model>.txt,
# which the stills merge (overlay/mobile/camera/src/rawmerge.cpp) applies.
# Stock data stays out of git: the generated files live in out/stock-shading
# and on the phone only, with a gain map (<model>.png) for the camera app's
# preview. Remove the files to go back to no correction.
#
# Each table spans the sensor as stock reads it out; FRAME places our mode in
# it, in grid coordinates (17 x 13 nodes, so 0..16 and 0..12):
# - lyt808 (main) and imx615 (front): the whole array, as stock reads it;
# - lyt600 (tele): the whole array, mirrored, as sensors/0014 sets HMIRROR to
#   undo the periscope's mirror, which stock leaves to its image processor;
# - s5kjn5 (ultrawide): mode 12 reads the crop (976,736)/6272x4704 of the
#   8224x6176 array, stock's tables span the 8160x6144 active area centred in
#   it, so the frame covers 944..7216 of 8160 and 720..5424 of 6144.
set -euo pipefail
here=$(cd "$(dirname "$0")/../.." && pwd)
S=$here/out/native-probe17/arch-session/ssh
tuned=$here/out/fp-survey/odm/lib64/camera
out=$here/out/stock-shading
mkdir -p "$out"
for entry in lyt808:dodgemain:0,0,16,12 lyt600:dodgetele2:16,0,0,12 \
             s5kjn5:dodgeultrawide:1.851,1.406,14.149,10.594 imx615:dodgefront:0,0,16,12; do
    IFS=: read -r sensor module frame <<<"$entry"
    python3 "$here/scripts/camera/chi-lsc.py" "$tuned/com.qti.tuned.$module.bin" \
        --table "$frame" > "$out/$sensor.txt"
    # The same correction for the camera app's preview, as a gain map.
    python3 "$here/scripts/camera/shading-map.py" "$out/$sensor.txt" "$out/$sensor.png"
done
$S 'mkdir -p /etc/omarchy-mobile/camera/shading'
for sensor in lyt808 lyt600 s5kjn5 imx615; do
    $S "cat > /etc/omarchy-mobile/camera/shading/$sensor.txt" < "$out/$sensor.txt"
    $S "cat > /etc/omarchy-mobile/camera/shading/$sensor.png" < "$out/$sensor.png"
done
$S 'ls -la /etc/omarchy-mobile/camera/shading/; sync'
