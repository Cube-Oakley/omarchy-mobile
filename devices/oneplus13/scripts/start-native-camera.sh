#!/bin/bash
# The camera stack, early in the boot, when the boot tree describes the
# cameras (CAMSS at 0xad27000): the camera clock controllers first, then the
# CSI PHYs, CCI, the four sensors, the lens drivers and CAMSS, plus the
# system dma-buf heap libcamera's software ISP allocates from. Loaded late
# (minutes after boot) the stack once stalled RPMh with UFS I/O behind it,
# so it loads here or not at all. PHYs and CAMSS that timed out waiting for
# the clock controllers are bound by hand. Modules from the private tree.
#
# A tree with stock's camera nodes (kernel/camera-stock: stockcam-bus, the
# mainline camera nodes disabled) gets stock's stack instead: the same clock
# controllers now, then, once boot-time TrustZone traffic is over (40 s), the
# firmware, stock's camera modules from /opt/oneplus13-camera-stock
# (scripts/camera-stock/install-camera-stock.sh) and the HAL lab with the
# camera bridge, which the camera engine finds at
# /run/cam-hal/omarchy/camera.sock. The lab runs until it is stopped; when it
# ends by itself (a service of it died: CamX's health monitor aborts the
# provider on a stalled pipeline) it starts again, a few times a boot.
set -uo pipefail
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]] || exit 1
mp() { modprobe -d /opt/oneplus13-audio/root "$@"; }
stock=/opt/oneplus13-camera-stock
if [[ -e /sys/firmware/devicetree/base/soc@0/stockcam-bus ]]; then
    exec 9>/run/oneplus13-camera.lock
    flock -n 9 || { echo 'Camera service already running'; exit 1; }
    mp system_heap
    for m in camcc-sm8750 cambistmclkcc-sm8750; do
        mp $m || echo "$m failed"
    done
    mods=$stock/modules/$(uname -r)
    [[ -d $mods ]] && (cd "$stock" && sha256sum --quiet -c SHA256SUMS) ||
        { echo "No stock camera package for $(uname -r)"; exit 1; }
    while (( $(cut -d. -f1 /proc/uptime) < 40 )); do sleep 2; done
    # The kernel reads firmware in init's root (the initramfs, in RAM): ICP's
    # and EVA's images go there, EVA's split set under its .mbn name too.
    fw=/proc/1/root/opt/oneplus13-camera-fw
    mkdir -p "$fw"
    cp -a /opt/oneplus13-camera-fw/CAMERA_ICP.* /opt/oneplus13-camera-fw/CAMERA_ICP_1.* "$fw/"
    cp -a /var/lib/omarchy-stock/vendor/firmware/evass.* "$fw/"
    ln -sf evass.mdt "$fw/evass.mbn"
    echo -n /opt/oneplus13-camera-fw > /sys/module/firmware_class/parameters/path
    # led-class-flash: camera.ko drives the flash LED through it.
    mp -a videodev mc qcom_common led-class-flash
    # IPCLite and synx (fences shared with the EVA and ICP firmwares), EVA's
    # clocks (camera.ko provides their GDSCs), the camera, OPLUS's extension,
    # EVA.
    for m in ipclite synx-driver evacc-sm8750 camera camera_extension msm-eva; do
        grep -q "^${m//-/_} " /proc/modules && continue
        timeout 90 insmod "$mods/$m.ko" || { echo "$m did not load"; exit 1; }
    done
    echo 'Stock camera modules loaded'
    # Webcams for other apps (the browser, Waydroid): v4l2loopback nodes
    # /dev/video20 (front) and /dev/video21 (back), which op13-webcam-bridge
    # fills from the stock camera while an app captures
    # (camera-stock/install-webcam.sh).
    webcam=$stock/webcam
    if [[ -f $webcam/$(uname -r)/v4l2loopback.ko ]] && (cd "$webcam" && sha256sum --quiet -c SHA256SUMS); then
        grep -q '^v4l2loopback ' /proc/modules ||
            insmod "$webcam/$(uname -r)/v4l2loopback.ko" devices=2 video_nr=20,21 \
                card_label="Front camera,Back camera" exclusive_caps=1,1 max_buffers=2
        for side in front back; do
            node=/dev/video2$([[ $side == front ]] && echo 0 || echo 1)
            for ((i = 0; i < 20; i++)); do [[ -c $node ]] && break; sleep 0.1; done
            chgrp video "$node" && chmod 0660 "$node"
            setsid "$webcam/op13-webcam-bridge" "$node" $side > /run/op13-webcam-$side.log 2>&1 < /dev/null &
        done
    fi
    for ((run = 1; run <= 10; run++)); do
        # Stock photo processing (aps/aps-ready.sh: HDR, Night, AI zoom),
        # once this run's bridge is up; Omarchy Camera takes basic photos,
        # and says so, while /run/omarchy-aps/ready is absent.
        if [[ -x $stock/aps/aps-ready.sh ]]; then
            ( sleep 5
              for ((wait = 0; wait < 120; wait++)); do
                  grep -qs 'cameras at' /run/cam-hal-logs/bridge.log && break
                  sleep 2
              done
              bash "$stock/aps/aps-ready.sh" ) &
        fi
        bash "$stock/cam-hal-lab.sh" "$stock/bin" 0
        rm -f /run/omarchy-aps/ready
        [[ -e /run/cam-hal-logs/stopped ]] && exit 0
        echo "Camera lab ended by itself at $(date +%T) (run $run); starting it again"
        sleep 5
    done
    echo 'Camera lab ended ten times; giving up until the next boot'
fi
[[ -e /sys/firmware/devicetree/base/soc@0/isp@ad27000 ]] || { echo 'No cameras in this boot tree'; exit 0; }
mp system_heap
mp phy-qcom-mipi-csi2
# dw9719: the ultrawide's DW9800K lens (image 83 on); without it a tree that links
# the lens never completes the camera graph.
for m in camcc-sm8750 cambistmclkcc-sm8750 i2c-qcom-cci s5kjn5 imx615 lyt808 lyt600 ak7375 dw9719 qcom-camss; do
    mp $m || echo "$m failed"
done
sleep 3
for p in adab000.phy adaf000.phy adb1000.phy adb3000.phy; do
    [[ -e /sys/bus/platform/drivers/qcom-mipi-csi2-phy/$p ]] ||
        echo $p > /sys/bus/platform/drivers/qcom-mipi-csi2-phy/bind 2>/dev/null
done
[[ -e /dev/media0 ]] || echo ad27000.isp > /sys/bus/platform/drivers/qcom-camss/bind 2>/dev/null
for n in {1..10}; do [[ -e /dev/media0 ]] && break; sleep 1; done
if [[ -e /dev/media0 ]]; then
    echo "Cameras ready: $(media-ctl -d /dev/media0 -p | grep -cE '^- entity [0-9]+: (lyt|imx|s5k)')"
else
    echo 'CAMSS did not come up'
fi
