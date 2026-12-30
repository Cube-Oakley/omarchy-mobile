#!/bin/bash
# install-webcam.sh [KERNEL_TREE]: build the OnePlus 13's webcams for other
# apps and install them in /opt/oneplus13-camera-stock/webcam:
# v4l2loopback (upstream 0.15.1 with the Pixel's kernel 7.3 patch,
# devices/pixel7pro/kernel/v4l2loopback) for KERNEL_TREE (default
# out/linux-op13-stockcam), and op13-webcam-bridge (adapter/webcam), which
# writes the stock camera's frames into it while an app captures.
# start-native-camera.sh loads and starts them at boot.
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd)
dev=$(cd -- "$here/../.." && pwd)
repo=$(cd -- "$dev/../.." && pwd)
tree=$(realpath "${1:-$dev/out/linux-op13-stockcam}")
ssh=$dev/out/native-probe17/arch-session/ssh
out=$dev/out/webcam
release=$(cat "$tree/include/config/kernel.release")

mkdir -p "$out"
if [[ ! -d $out/v4l2loopback ]]; then
    git clone -q --depth 1 --branch v0.15.1 https://github.com/umlaeute/v4l2loopback.git "$out/v4l2loopback"
    git -C "$out/v4l2loopback" apply "$repo/devices/pixel7pro/kernel/v4l2loopback/0001-kernel-7.3-file-based-v4l2-fh.patch"
fi
make -C "$tree" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$out/v4l2loopback" modules > "$out/build.log" 2>&1
[[ $(modinfo -F vermagic "$out/v4l2loopback/v4l2loopback.ko") == "$release "* ]]
aarch64-linux-gnu-g++ -O2 -Wall -Wextra -std=c++17 -static -I "$repo/overlay/mobile/camera/src" \
    "$dev/adapter/webcam/op13-webcam-bridge.cpp" -o "$out/op13-webcam-bridge"

rm -rf "$out/package"
mkdir -p "$out/package/webcam/$release"
cp "$out/v4l2loopback/v4l2loopback.ko" "$out/package/webcam/$release/"
cp "$out/op13-webcam-bridge" "$out/package/webcam/"
(cd "$out/package/webcam" && find . -type f ! -name SHA256SUMS -printf '%P\n' | sort | xargs sha256sum > SHA256SUMS)
tar -C "$out/package" -cf - webcam | "$ssh" 'set -e
    stock=/opt/oneplus13-camera-stock
    rm -rf $stock/webcam.new
    mkdir -p $stock/webcam.new
    tar -C $stock/webcam.new --strip-components=1 -xf -
    chown -R root:root $stock/webcam.new
    chmod -R go-w $stock/webcam.new
    rm -rf $stock/webcam.old
    [[ ! -d $stock/webcam ]] || mv $stock/webcam $stock/webcam.old
    mv $stock/webcam.new $stock/webcam
    rm -rf $stock/webcam.old
    (cd $stock/webcam && sha256sum --quiet -c SHA256SUMS) && echo "installed $stock/webcam"'
