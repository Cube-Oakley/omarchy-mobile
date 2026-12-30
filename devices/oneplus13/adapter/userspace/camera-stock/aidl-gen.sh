#!/bin/bash
# aidl-gen.sh TOOLS OUT: NDK C++ headers for stock's camera provider and
# gralloc interfaces, at the frozen versions stock's provider links (provider
# V2, device V2, common V1, metadata V2; android.hardware.common V2, fmq V1,
# graphics.common V5, allocator V2). The client links stock's own
# *-ndk.so proxies; only the declarations are generated here.
#
# TOOLS holds the SDK's aidl (android-15/aidl from build-tools r35) and
# AOSP's android15-release interface directories under hw/ (camera,
# common_aidl, common_fmq_aidl, graphics_common_aidl,
# graphics_allocator_aidl).
set -euo pipefail
tools=$(realpath "$1") out=$(realpath -m "$2")
api() {	# api DIR PACKAGE VERSION
    echo "$tools/hw/$1/aidl_api/$2/$3"
}
packages=(
    "camera/provider/aidl android.hardware.camera.provider 2"
    "camera/device/aidl android.hardware.camera.device 2"
    "camera/common/aidl android.hardware.camera.common 1"
    "camera/metadata/aidl android.hardware.camera.metadata 2"
    "common_aidl android.hardware.common 2"
    "common_fmq_aidl android.hardware.common.fmq 1"
    "graphics_common_aidl android.hardware.graphics.common 5"
    "graphics_allocator_aidl android.hardware.graphics.allocator 2"
)
includes=()
for p in "${packages[@]}"; do
    read -r dir pkg ver <<<"$p"
    includes+=(-I "$(api "$dir" "$pkg" "$ver")")
done
rm -rf "$out"
mkdir -p "$out/include" "$out/src"
for p in "${packages[@]}"; do
    read -r dir pkg ver <<<"$p"
    root=$(api "$dir" "$pkg" "$ver")
    hash=$(grep -v '^#' "$root/.hash" | tail -1)
    mapfile -t files < <(find "$root" -name '*.aidl' | sort)
    LD_LIBRARY_PATH="$tools/android-15/lib64" "$tools/android-15/aidl" --lang=ndk --structured \
        --stability=vintf --min_sdk_version=34 --version="$ver" --hash="$hash" \
        "${includes[@]}" -o "$out/src" -h "$out/include" "${files[@]}"
done
echo "NDK headers in $out/include"
