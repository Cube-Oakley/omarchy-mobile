#!/bin/bash
# Release the bootloader's maximum interconnect votes. Until every
# interconnect provider has synced its state, the interconnect core keeps
# each node at the maximum (DDR at 4224 MHz all the time). Two providers wait
# for the crypto engine, which has no driver here, so they never sync alone.
#
# Only when the display holds its own memory bandwidth vote: the scanout's
# bus_vote, or mainline's display driver (DPU), which votes per frame. The
# display was the remaining user of the boot votes.
#
# Rails (rpmhpd) likewise keep every rail at its boot maximum until their
# last consumers bind: camcc, cambistmclkcc and videocc (and the CSI2 PHYs
# on an image with CAMSS). Loading them syncs the rails (unplugged, screen
# off: 126 to 77 mA), only on an image whose devices vote their levels: GCC on
# CX and the display's SVS (kernel/sm8750-oneplus13-power.dts).
set -euo pipefail
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == 'OnePlus 13 CPH2655 Omarchy USB probe' ]]
dpu=/sys/bus/platform/drivers/msm_dpu/ae01000.display-controller
if [[ $(cat /sys/module/oneplus13_scanout/parameters/bus_vote 2>/dev/null) != Y && ! -e $dpu ]]; then
    echo 'Display holds no bandwidth vote (older boot image); interconnect votes left at boot levels'
    exit 0
fi
mp() { modprobe -d /opt/oneplus13-audio/root "$@"; }
# CPU-to-DDR bandwidth follows measured traffic (and its two monitors are
# interconnect consumers that would otherwise keep a provider waiting).
mp icc-bwmon
# SoC sleep and DDR statistics in debugfs (qcom_stats).
mp qcom_stats || true
# DDR floor before the boot votes go: waking out of DDR low power hangs this
# SoC (the wake never reaches Linux; a watchdog resets it), so the sleep set
# must always hold a DDR vote. Wi-Fi's PCIe controller holds 1 kBps while its
# link is up; without Wi-Fi (a failed start leaves it skipped) nothing does,
# and the phone reset within seconds once the screen was off and USB unbound,
# as soon as the CPUs idled. Hold the same 1 kBps on that path ourselves.
floor=/opt/oneplus13-audio/root/lib/modules/$(uname -r)/extra/icc-hold.ko
if [[ -e /sys/module/icc_hold ]]; then
    echo 'DDR floor already held'
elif insmod "$floor" dev=1c00000.pcie path=pcie-mem avg=1 peak=1; then
    echo 'DDR floor held: 1 kBps on the PCIe memory path, all sets'
else
    echo 'DDR floor NOT held' >&2
fi
# The cause of that hang (found October 19, after armada-os's SM8750 port):
# the bootloader leaves an early SoCCP image running in D0, with no bus vote
# of its own, and it never hands over. Stock's kernel loads soccp.mbn from
# the modem partition at boot (PAS 51), and that image parks itself in D3
# once the APPS side of its SMP2P link is up (kernel/tools/soccp-boot.c and
# soccp-ctl.c; TCSR 0x1fda000 reads 8). With it parked DDR sleeps and wakes
# (DDR low power entered 97 times over two suspends, every wake fine), so
# the floor goes, and the PCIe root port may reach D3 in suspend, taking
# Wi-Fi's own 1 kBps with the link (pci-d3-root). Anything short of D3 keeps
# the floor.
# Opt-in (/var/lib/oneplus13/ddr-sleep-on): the first night in everyday
# use (October 20, unplugged, Wi-Fi and modem up) reset the phone three
# times in 15 minutes, each at a suspend entry with no exit. Not understood
# yet (October 23: the SoCCP leaves D3 with each CX collapse, and the modem
# crashed in two of these boots), so the floor stays here and the port starts
# with D3 refused (allow=0); the suspend adapter releases both for a sleep
# only while the Wi-Fi chip is parked and the SoCCP is in D3.
extra=/opt/oneplus13-audio/root/lib/modules/$(uname -r)/extra
soccp_fw=/proc/1/root/lib/firmware/qcom/sm8750/oneplus13/soccp.mbn
# With the SoCCP's node in the image (scripts/soccp-dtb.py, image test110
# on), the SoCCP is a remoteproc (qcom_soccp_pas, kernel/power/0011, after
# armada-os): it boots stock's image at probe, votes its path to DDR until it
# parks, and is never asked for a D-state. Images without the node use the
# bring-up tools (soccp-boot, soccp-ctl).
soccp_node=/sys/firmware/devicetree/base/remoteproc-soccp
if [[ -e /sys/module/icc_hold && -e /var/lib/oneplus13/ddr-sleep-on && -f $extra/pci-d3-root.ko ]] &&
   [[ ( -e $soccp_node && -f $extra/qcom_soccp_pas.ko ) ||
      ( -f $extra/soccp-boot.ko && -f $extra/soccp-ctl.ko ) ]]; then
    if [[ ! -f $soccp_fw ]]; then
        modem=$(blkid -t PARTLABEL=modem_a -o device || true)
        mkdir -p /run/oneplus13-modem-ro "${soccp_fw%/*}"
        if [[ -n $modem ]] && mount -t vfat -o ro,noexec,nosuid,nodev "$modem" /run/oneplus13-modem-ro; then
            cp /run/oneplus13-modem-ro/image/soccp.mbn "$soccp_fw" || true
            umount /run/oneplus13-modem-ro || true
        fi
    fi
    state= param=
    if [[ ! -f $soccp_fw ]]; then
        :
    elif [[ -e $soccp_node ]]; then
        insmod "$extra/qcom_soccp_pas.ko" && param=/sys/module/qcom_soccp_pas/parameters/soccp_dstate
    elif insmod "$extra/soccp-boot.ko" && insmod "$extra/soccp-ctl.ko"; then
        param=/sys/module/soccp_ctl/parameters/state
    fi
    if [[ -n $param ]]; then
        for _ in {1..40}; do
            state=$(cat "$param" 2>/dev/null || true)
            [[ $state == 0x8 ]] && break
            sleep 0.25
        done
    fi
    if [[ $state == 0x8 ]] && insmod "$extra/pci-d3-root.ko" allow=0 &&
       [[ -e /sys/module/pci_d3_root/parameters/allow ]]; then
        echo "SoCCP parked in D3 (${param%%/parameters*}): DDR may sleep while the Wi-Fi chip is parked"
    else
        echo "SoCCP not in D3 (${state:-not loaded}): DDR floor kept" >&2
    fi
fi
sleep 2
for dev in /sys/bus/platform/devices/*interconnect*; do
    [[ -e $dev/state_synced && $(cat "$dev/state_synced") == 0 ]] || continue
    printf 1 >"$dev/state_synced"
    echo "synced ${dev##*/}"
done
dt=/sys/firmware/devicetree/base/soc@0
rails=/sys/devices/platform/soc@0/16500000.rsc/16500000.rsc:power-controller/state_synced
# The display's vote: the scanout's required-opps, or mainline DPU and DSI
# by their clocks' OPP tables.
if [[ -e $dt/clock-controller@100000/power-domains && -e $rails &&
      ( -e $dt/display-subsystem@ae00000/required-opps || -e $dpu ) ]]; then
    for m in camcc-sm8750 cambistmclkcc-sm8750 videocc-sm8750; do mp $m; done
    for phy in $dt/phy@*; do
        [[ -e $phy/compatible ]] || continue
        # DT nodes without a status property are enabled by default.
        [[ ! -e $phy/status || $(tr -d '\0' <"$phy/status") == okay ]] || continue
        grep -q sm8750-csi2-phy "$phy/compatible" && { mp phy-qcom-mipi-csi2; break; }
    done
    sleep 2
    echo "rails synced: $(cat $rails)"
else
    echo 'No rail votes in this image; rails left at boot levels'
fi
# GCC never syncs its state alone either (camera and CVP nodes reference it
# with no driver here), and until it does genpd keeps every GCC power domain
# the boot left on, on (stay_on): the USB3 PHY's, which nothing uses on this
# USB2 phone, then held CX on, at the USB controller's last level (nominal),
# through every suspend, and CX never collapsed (October 23). Synced, the
# unused domains go off and CX can collapse. Exactly "1", no newline.
gcc=/sys/bus/platform/devices/100000.clock-controller/state_synced
if [[ -e $gcc && $(cat "$gcc") == 0 ]]; then
    printf 1 >"$gcc" && echo "GCC synced: $(cat "$gcc")"
fi
# The GPU's management core (GMU) sometimes fails to start when the GPU wakes
# from idle ("GMU firmware initialization timed out", then a GPU hang that
# Hyprland does not survive: a desktop restart about once a day, October 20).
# The GPU powers down after 66 ms idle by default, so the GMU starts
# thousands of times a day; 500 ms cuts that by an order of magnitude for
# little power, and nothing changes with the screen off.
gpu_pm=/sys/devices/platform/soc@0/3d00000.gpu/power/autosuspend_delay_ms
if [[ -w $gpu_pm ]] && echo 500 >"$gpu_pm"; then
    echo "GPU autosuspend: $(cat "$gpu_pm") ms"
fi
