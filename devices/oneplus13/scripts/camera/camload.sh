#!/bin/bash
# camload.sh [PHY-PARAMS...]: load the camera stack from the private module
# tree on a camera image (47b and on) and bind what timed out. The camera
# clock controllers must be up before the CSI PHYs and CAMSS probe; loaded
# late, those fail their probe after the 28 s deferral timeout ("Failed to
# attach power-domain list") and are bound here by hand.
R=/opt/oneplus13-audio/root
# libcamera's software ISP allocates from the system dma-buf heap (no CMA
# heap: it would take contiguous memory for every output buffer).
modprobe -d $R system_heap
modprobe -d $R phy-qcom-mipi-csi2 "$@"
for m in camcc-sm8750 cambistmclkcc-sm8750 i2c-qcom-cci s5kjn5 imx615 lyt808 lyt600 ak7375 qcom-camss; do
    modprobe -d $R $m
done
sleep 3
for p in adab000.phy adaf000.phy adb1000.phy adb3000.phy; do
    [ -e /sys/bus/platform/drivers/qcom-mipi-csi2-phy/$p ] || echo $p > /sys/bus/platform/drivers/qcom-mipi-csi2-phy/bind
done
[ -e /dev/media0 ] || echo ad27000.isp > /sys/bus/platform/drivers/qcom-camss/bind
sleep 2
media-ctl -d /dev/media0 -p | grep -E '^- entity' | grep -iE 'lyt|imx|s5k|csiphy'
