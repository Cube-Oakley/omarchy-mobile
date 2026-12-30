#!/bin/bash
# build-release-packages.sh TREE EXT OUT INITRAMFS_ROOT
#
# Package every module the phone loads for a new kernel release, beside the
# previous release's (docs/waydroid.md, kernel/android-container.config):
#   TREE            the built kernel tree (make Image modules done)
#   EXT             out-of-tree module builds: EXT/<dir>/*.ko (the kernel/
#                   sources and the Bluetooth driver copies built with M=)
#   OUT             OUT/pkg/<package>/... laid out as on the phone
#   INITRAMFS_ROOT  the kernel's built-in initramfs root: its *.ko replaced
#                   with this release's (then rebuild the Image)
# On the phone:
#   /opt/oneplus13-audio/root/lib/modules/RELEASE/   modules_install + extra/
#   /opt/oneplus13-{wifi,bluetooth,haptics,modem,sensors,thermal}/RELEASE/
#       *.ko, KERNELRELEASE, SHA256SUMS (the start scripts take this folder
#       when it matches the running kernel)
#   /opt/oneplus13-rtc/RELEASE/   rtc-pm8xxx.ko and its manifest.json
set -euo pipefail
tree=$(realpath "$1") ext=$(realpath "$2") out=$(realpath "$3") initramfs=$(realpath "$4")
release=$(cat "$tree/include/config/kernel.release")
mk() { make -s -C "$tree" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- "$@"; }
pkg=$out/pkg
rm -rf "$pkg"
mkdir -p "$pkg"

# The full module tree, as the audio package carries it (loaded with
# modprobe -d), and the out-of-tree modules in extra/.
mk INSTALL_MOD_PATH="$pkg/audio-root" modules_install
mods=$pkg/audio-root/lib/modules/$release
rm -f "$mods/build" "$mods/source"
mkdir -p "$mods/extra"
for m in tools/icc-hold controls/oneplus13-alert-slider controls/oneplus13-nfc \
         controls/oneplus13-cover camera/oneplus13-camera-probe fingerprint/oneplus13-fp \
         tof/oneplus13-tof-power; do
    cp "$ext/$m.ko" "$mods/extra/"
done
depmod -b "$pkg/audio-root" "$release"

# The flat packages: in-tree modules by their tree path, out-of-tree ones from
# EXT.
intree() { find "$tree" -name "$1.ko" -not -path '*/.tmp*' | head -1; }
flat() {
    local name=$1; shift
    local dir=$pkg/$name/$release
    mkdir -p "$dir"
    for m in "$@"; do
        if [[ $m == ext:* ]]; then cp "$ext/${m#ext:}.ko" "$dir/"
        else
            local f; f=$(intree "$m"); [[ -n $f ]] || { echo "missing $m" >&2; exit 1; }
            cp "$f" "$dir/"
        fi
    done
    echo "$release" > "$dir/KERNELRELEASE"
    (cd "$dir" && sha256sum *.ko > SHA256SUMS)
}
# Wi-Fi: the Peach-patched sequencer, PCIe power control and ath12k
# (kernel/peach-*.patch) and qrtr-mhi (kernel/qrtr-mhi-new-endpoint-on-
# resume.patch) are built from their patched copies in EXT.
flat oneplus13-wifi ext:wireless/pwrseq-qcom-wcn ext:wireless/pci-pwrctrl-pwrseq \
    ext:wireless/phy-qcom-qmp-pcie rfkill libarc4 cfg80211 mac80211 mhi ext:qrtr/qrtr-mhi \
    ext:ath12k/ath12k ext:ath12k/wifi7/ath12k_wifi7
flat oneplus13-bluetooth bluetooth bnep hidp rfcomm ecc ecdh_generic kpp uhid \
    ext:bt-peri/btqca ext:bt-peri/btbcm ext:bt-peri/hci_uart ext:bt-dt/peach-bluetooth-probe-dt
flat oneplus13-haptics ff-memless ext:haptics/oneplus13-haptics
flat oneplus13-modem ext:diag/op13-of-enable
flat oneplus13-sensors fastrpc
flat oneplus13-thermal qcom-vadc-common qcom-spmi-adc5-gen3
# The RTC (scripts/rtc-clock.py) checks a manifest instead.
rtc=$pkg/oneplus13-rtc/$release
mkdir -p "$rtc"
cp "$(intree rtc-pm8xxx)" "$rtc/"
printf '{\n  "kernel_release": "%s",\n  "sha256": "%s"\n}\n' "$release" \
    "$(sha256sum "$rtc/rtc-pm8xxx.ko" | cut -d' ' -f1)" > "$rtc/manifest.json"

# The initramfs's modules (loaded by file name from its root).
for f in "$initramfs"/*.ko; do
    name=$(basename "$f" .ko)
    new=$(find "$ext" -name "$name.ko" | head -1)
    [[ -n $new ]] || new=$(intree "$name")
    [[ -n $new ]] || { echo "no $name.ko for the initramfs" >&2; exit 1; }
    cp "$new" "$f"
done
for f in "$initramfs"/*.ko; do
    v=$(modinfo -F vermagic "$f" | cut -d' ' -f1)
    [[ $v == "$release" ]] || { echo "$f is for $v" >&2; exit 1; }
done
echo "packages for $release in $pkg; initramfs modules replaced"
