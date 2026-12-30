#!/bin/bash
# The video codec (Iris), when the boot tree enables it: load qcom-iris from
# the private module tree once SMEM and the video clock controller are up.
# start-native-power.sh loads videocc after the other consumers have taken
# their rail votes (45 s after session startup). Waiting only for SMEM lets
# Iris hit the 30 s deferred-probe timeout before its clocks exist. Wait for
# both suppliers, and bind by hand if an earlier load already gave up.
# The firmware loads at the
# first open: stock's vendor/firmware/vpu35_4v.mbn as
# /opt/oneplus13-adsp/vpu35_4v.mbn (qcom/oneplus13 points there).
set -euo pipefail
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]]
dev=aa00000.video-codec
node=/sys/firmware/devicetree/base/soc@0/video-codec@aa00000
[[ -e $node && $(tr -d '\0' <"$node/status") == okay ]] || { echo 'No video codec in this boot tree'; exit 0; }
[[ -f /opt/oneplus13-adsp/vpu35_4v.mbn ]] || { echo 'No Iris firmware in /opt/oneplus13-adsp'; exit 1; }
suppliers_ready() {
    [[ -L /sys/bus/platform/devices/81d00000.smem/driver &&
       -L /sys/bus/platform/devices/aaf0000.clock-controller/driver ]]
}
for n in {1..90}; do
    suppliers_ready && break
    sleep 1
done
suppliers_ready || { echo 'Iris suppliers unavailable (SMEM or videocc)'; exit 1; }
modprobe -d /opt/oneplus13-audio/root qcom-iris
for n in {1..10}; do
    [[ -L /sys/bus/platform/devices/$dev/driver ]] && break
    # A previous deferred-probe timeout is terminal until an explicit bind.
    { echo "$dev" > /sys/bus/platform/drivers/qcom-iris/bind; } 2>/dev/null || true
    sleep 1
done
if [[ -e /sys/bus/platform/devices/$dev/driver ]]; then
    echo "Video codec ready: $(grep -l qcom-iris /sys/class/video4linux/*/name | wc -l) nodes"
else
    echo 'Iris did not bind'
    exit 1
fi
