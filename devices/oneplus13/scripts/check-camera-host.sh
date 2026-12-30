#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host-only. No SSH, device discovery, system install, or vendor runtime.
set -euo pipefail
if (( $# > 1 )); then
    echo "usage: $0 [libcamera-v0.7.2.tar.gz]" >&2
    exit 2
fi
dev=$(cd "$(dirname "$0")/.." && pwd)
repo=$(cd "$dev/../.." && pwd)
mkdir -p "$dev/out"
out=$(mktemp -d "$dev/out/camera-host.XXXXXXXX")
echo "Host build directory: $out"
export BUILD_JOBS=${BUILD_JOBS:-4}
python3 -B -m unittest discover -s "$dev/tests" -p 'test_camera_*.py'
if (( $# )); then
    "$dev/scripts/stage-libcamera.sh" "$1" "$out/src"
    (
        cd "$out/src"
        srcdir=$PWD
        pkgdir=$out/host
        # Use the phone recipe but keep the host libraries in this build only.
        # shellcheck source=../adapter/camera/libcamera/PKGBUILD
        source ./PKGBUILD
        tar -xzf "${source[0]##*/}"
        (prepare)
        build
        package
    )
    "$dev/scripts/check-camera-sensors.sh" "$out/src/libcamera-v0.7.2" "$out/src/build" "$out/host/usr"
    pc=$out/host/usr/lib/pkgconfig
    for file in "$pc"/libcamera*.pc; do
        # Relocate the staged prefix without embedding checkout-specific paths.
        sed -i 's|^prefix=/usr$|prefix=${pcfiledir}/../..|' "$file"
    done
    export PKG_CONFIG_PATH="$pc${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
    export LD_LIBRARY_PATH="$out/host/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
src=$repo/overlay/mobile/camera
cmake -S "$src" -B "$out/OmarchyCamera" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$out/OmarchyCamera" --parallel "$BUILD_JOBS"
# shellcheck disable=SC2046
"${CXX:-c++}" -std=c++17 -O2 -I "$src/src" $(pkg-config --cflags Qt6Core) \
    "$dev/scripts/camera-stock/test/hyperwarp-test.cpp" -o "$out/hyperwarp-test" \
    $(pkg-config --libs Qt6Core)
"$out/hyperwarp-test"
qml=${QML6:-$(pkg-config --variable=bindir Qt6Core)/qml}
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QT_FORCE_STDERR_LOGGING=1 QML_DISABLE_DISK_CACHE=1 \
    timeout 20 "$qml" -I "$out" "$dev/tests/CameraSmoke.qml"
