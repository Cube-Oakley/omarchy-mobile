#!/bin/bash
# build-waydroid-camera.sh [OUT]: the camera provider for Android in Waydroid.
#
# Waydroid's arm64_only vendor image ships no camera provider, and the full
# arm64 image's external one is 32-bit ARM, which the Snapdragon 8 Elite
# cannot run. This builds AOSP's AIDL external camera provider (the
# android15-release code, which targets provider/device/common V1 like
# Android 13's cameraserver) as a 64-bit vendor service, with the NDK's clang
# against the container's own libraries, so cameraserver finds the stock
# camera's two webcams (adapter/webcam: /dev/video20 front, /dev/video21
# back) as a front and a back camera. Our changes to AOSP are
# adapter/waydroid-camera/patches, and adapter/waydroid-camera/src replaces its
# gralloc mapper use with AHardwareBuffer (its README.md explains why).
#
# Fetches AOSP sources and headers (gitiles archives), the SDK's aidl
# (build-tools r33, Android 13's) and generates the interface headers at the
# container's frozen versions, all into OUT (default
# out/waydroid-camera). Links against OUT/sysroot: the container's /system
# and /vendor libraries (VNDK in system/apex/com.android.vndk.current/lib64,
# LL-NDK in system/lib64), copied from the Waydroid images beforehand.
# Stages OUT/package/vendor/... with SHA256SUMS. Needs network on the first
# run; later runs reuse the downloads (delete OUT/src to fetch again).
#   NDK  the NDK (default out/android-ndk/android-ndk-r28c)
set -euo pipefail
dev=$(cd "$(dirname "$0")/.." && pwd)
here=$dev/adapter/waydroid-camera
out=$(realpath -m "${1:-$dev/out/waydroid-camera}")
ndk=${NDK:-$dev/out/android-ndk/android-ndk-r28c}
llvm=$ndk/toolchains/llvm/prebuilt/linux-x86_64
sysroot=$out/sysroot
src=$out/src
aosp=https://android.googlesource.com/platform
hal_branch=refs/heads/android15-release	# the HAL: V1 interfaces, HAL buffer manager fixed
base_branch=refs/heads/android13-release	# headers: the container's ABI
vndk=$sysroot/system/apex/com.android.vndk.current/lib64
[[ -d $vndk && -d $sysroot/system/lib64 ]] || {
    echo "$sysroot: copy the container's /system and /vendor libraries there first" >&2
    exit 1
}

# fetch REPO BRANCH PATH DEST: a directory of an AOSP repository, as a
# gitiles archive.
fetch() {
    mkdir -p "$4"
    curl -sSfL "$aosp/$1/+archive/$2/$3.tar.gz" | tar -xz -C "$4"
}
# fetch_file REPO BRANCH PATH DEST: one file (gitiles serves it base64).
fetch_file() {
    mkdir -p "$(dirname "$4")"
    curl -sSfL "$aosp/$1/+/$2/$3?format=TEXT" | base64 -d >"$4"
}

if [[ ! -e $src/.fetched ]]; then
    rm -rf "$src"
    echo "fetching AOSP sources into $src"
    for d in camera/device/default camera/provider/default camera/common/default; do
        fetch hardware/interfaces "$hal_branch" "$d" "$src/hal/$d"
    done
    fetch hardware/interfaces "$base_branch" common/support "$src/hal/common/support"
    # Frozen interface definitions, at the versions the container ships.
    for d in camera/provider/aidl camera/device/aidl camera/common/aidl camera/metadata/aidl \
             common/aidl common/fmq/aidl graphics/common/aidl; do
        fetch hardware/interfaces "$base_branch" "$d/aidl_api" "$src/aidl/$d"
    done
    inc=$src/include
    fetch system/media "$base_branch" camera/include "$inc/media"
    fetch system/media "$base_branch" private/camera/include "$inc/media-private"
    fetch system/core "$base_branch" libcutils/include "$inc/cutils"
    fetch system/core "$base_branch" libutils/include "$inc/utils"
    fetch system/core "$base_branch" libsystem/include "$inc/system"
    fetch system/core "$base_branch" libsync/include "$inc/sync"
    fetch system/logging "$base_branch" liblog/include "$inc/log"
    fetch system/libbase "$base_branch" include "$inc/base"
    fetch system/libfmq "$base_branch" include "$inc/fmq"
    fetch system/libfmq "$base_branch" base "$inc/fmq-base"
    fetch frameworks/native "$base_branch" libs/binder/ndk/include_ndk "$inc/binder/ndk"
    fetch frameworks/native "$base_branch" libs/binder/ndk/include_platform "$inc/binder/platform"
    fetch frameworks/native "$base_branch" libs/binder/ndk/include_cpp "$inc/binder/cpp"
    fetch frameworks/native "$base_branch" libs/nativewindow/include "$inc/nativewindow"
    fetch frameworks/native "$base_branch" libs/nativebase/include "$inc/nativebase"
    fetch frameworks/native "$base_branch" libs/arect/include "$inc/arect"
    fetch hardware/libhardware "$base_branch" include "$inc/hardware"
    fetch external/libyuv "$base_branch" files/include "$inc/yuv"
    fetch external/libexif "$base_branch" libexif "$inc/exif/libexif"
    for f in jpeglib.h jconfig.h jmorecfg.h jerror.h; do
        fetch_file external/libjpeg-turbo "$base_branch" "$f" "$inc/jpeg/$f"
    done
    fetch_file external/tinyxml2 "$base_branch" tinyxml2.h "$inc/tinyxml2/tinyxml2.h"
    # The SDK's aidl from build-tools r33: Android 13's generator, so the
    # generated classes match the container's *-ndk.so.
    curl -sSfL -o "$src/build-tools.zip" \
        https://dl.google.com/android/repository/build-tools_r33.0.2-linux.zip
    unzip -qo "$src/build-tools.zip" 'android-13/aidl' 'android-13/lib64/*' -d "$src"
    rm "$src/build-tools.zip"
    touch "$src/.fetched"
fi

# NDK C++ headers for the interfaces, at the frozen versions the container's
# cameraserver and VNDK libraries use (provider, device, common, metadata V1;
# android.hardware.common V2, fmq V1, graphics.common V3). Only declarations:
# the code behind them is the container's own *-ndk.so.
gen=$out/aidl
if [[ ! -e $gen/.generated ]]; then
    rm -rf "$gen"
    mkdir -p "$gen/include" "$gen/src"
    packages=(
        "camera/provider/aidl android.hardware.camera.provider 1"
        "camera/device/aidl android.hardware.camera.device 1"
        "camera/common/aidl android.hardware.camera.common 1"
        "camera/metadata/aidl android.hardware.camera.metadata 1"
        "common/aidl android.hardware.common 2"
        "common/fmq/aidl android.hardware.common.fmq 1"
        "graphics/common/aidl android.hardware.graphics.common 3"
    )
    includes=()
    for p in "${packages[@]}"; do
        read -r dir pkg ver <<<"$p"
        includes+=(-I "$src/aidl/$dir/$pkg/$ver")
    done
    for p in "${packages[@]}"; do
        read -r dir pkg ver <<<"$p"
        root=$src/aidl/$dir/$pkg/$ver
        hash=$(grep -v '^#' "$root/.hash" | tail -1)
        mapfile -t files < <(find "$root" -name '*.aidl' | sort)
        LD_LIBRARY_PATH="$src/android-13/lib64" "$src/android-13/aidl" --lang=ndk --structured \
            --stability=vintf --min_sdk_version=33 --version="$ver" --hash="$hash" \
            "${includes[@]}" -o "$gen/src" -h "$gen/include" "${files[@]}"
    done
    touch "$gen/.generated"
fi

# The HAL sources with our patches, rebuilt from the pristine download each run.
build=$out/build
rm -rf "$build"
mkdir -p "$build/obj"
cp -a "$src/hal" "$build/hal"
for p in "$here"/patches/*.patch; do
    patch -d "$build/hal" -p1 --quiet --forward <"$p"
done

# The NDK's libc++ headers in the platform's ABI namespace (std::__1, as the
# container's libc++.so; the NDK's own is std::__ndk1), as build-client.sh
# does for stock's libraries.
libcxx=$out/libcxx
if [[ ! -d $libcxx ]]; then
    cp -a "$llvm/sysroot/usr/include/c++/v1" "$libcxx"
    sed -i 's/#define _LIBCPP_ABI_NAMESPACE __ndk1/#define _LIBCPP_ABI_NAMESPACE __1/' \
        "$libcxx/__config_site"
fi

# What the service links, from the container: LL-NDK from /system/lib64,
# the rest from the VNDK APEX (a vendor process sees both).
libs=$out/libs
rm -rf "$libs"
mkdir -p "$libs"
for l in libbinder_ndk liblog libnativewindow libsync; do
    ln -s "$sysroot/system/lib64/$l.so" "$libs/"
done
for l in libc++ libcamera_metadata libcutils libutils libfmq libjpeg libexif libyuv libtinyxml2 \
         android.hardware.camera.provider-V1-ndk android.hardware.camera.device-V1-ndk \
         android.hardware.camera.common-V1-ndk android.hardware.camera.metadata-V1-ndk \
         android.hardware.common-V2-ndk android.hardware.common.fmq-V1-ndk \
         android.hardware.graphics.common-V3-ndk; do
    ln -s "$vndk/$l.so" "$libs/"
done

hal=$build/hal/camera
inc=$src/include
# PAGE_SIZE: libfmq's headers size their queues by it, as 4 KiB in the
# container's libfmq.so; the NDK no longer defines it for arm64.
cxxflags=(
    --target=aarch64-linux-android33 --sysroot="$llvm/sysroot"
    -std=gnu++20 -O2 -g -fPIE -fno-exceptions -fno-rtti -fvisibility=hidden
    -nostdinc++ -isystem "$libcxx"
    -DANDROID -D__ANDROID_VENDOR__ -D__ANDROID_VNDK__ -DLOG_NDEBUG=1
    -D__BIONIC_DEPRECATED_PAGE_SIZE_MACRO
    -Wall -Wno-unused-parameter -Wno-unused-variable -Wno-sign-compare
    -Wno-deprecated-declarations -Wno-reorder-init-list
    -I "$here/src"
    -I "$hal/device/default" -I "$hal/provider/default" -I "$hal/common/default/include"
    -I "$build/hal/common/support/include"
    -I "$gen/include"
    -I "$inc/binder/ndk" -I "$inc/binder/platform" -I "$inc/binder/cpp"
    -I "$inc/fmq" -I "$inc/fmq-base" -I "$inc/base" -I "$inc/utils" -I "$inc/cutils" -I "$inc/log" -I "$inc/system"
    -I "$inc/sync" -I "$inc/media" -I "$inc/media-private" -I "$inc/hardware"
    -I "$inc/yuv" -I "$inc/exif" -I "$inc/jpeg" -I "$inc/tinyxml2"
    -I "$inc/nativewindow" -I "$inc/nativebase" -I "$inc/arect"
)
sources=(
    "$hal/device/default/ExternalCameraDevice.cpp"
    "$hal/device/default/ExternalCameraDeviceSession.cpp"
    "$hal/device/default/ExternalCameraOfflineSession.cpp"
    "$hal/device/default/ExternalCameraUtils.cpp"
    "$hal/device/default/convert.cpp"
    "$hal/provider/default/ExternalCameraProvider.cpp"
    "$hal/provider/default/external-service.cpp"
    "$hal/common/default/CameraMetadata.cpp"
    "$hal/common/default/VendorTagDescriptor.cpp"
    "$hal/common/default/Exif.cpp"
    "$hal/common/default/SimpleThread.cpp"
    "$build/hal/common/support/NativeHandle.cpp"
    "$here/src/HandleImporter.cpp"
    "$here/src/cxx-compat.cpp"
)
objects=()
for s in "${sources[@]}"; do
    o=$build/obj/$(basename "${s%.cpp}").o
    objects+=("$o")
    echo "  CXX $(basename "$s")"
    "$llvm/bin/clang++" "${cxxflags[@]}" -c "$s" -o "$o"
done

service=android.hardware.camera.provider-V1-external-service
# -nostdlib++ and the container's libc++.so; rpath-link resolves what the
# container's libraries need from each other.
"$llvm/bin/clang++" --target=aarch64-linux-android33 --sysroot="$llvm/sysroot" -fPIE -pie \
    -o "$build/$service" "${objects[@]}" -nostdlib++ -L "$libs" \
    -Wl,-rpath-link,"$vndk" -Wl,-rpath-link,"$sysroot/system/lib64" \
    -Wl,-rpath-link,"$sysroot/system/apex/com.android.runtime/lib64/bionic" \
    -Wl,--as-needed -Wl,--gc-sections -Wl,-z,defs \
    -l:android.hardware.camera.provider-V1-ndk.so -l:android.hardware.camera.device-V1-ndk.so \
    -l:android.hardware.camera.common-V1-ndk.so -l:android.hardware.camera.metadata-V1-ndk.so \
    -l:android.hardware.common-V2-ndk.so -l:android.hardware.common.fmq-V1-ndk.so \
    -l:android.hardware.graphics.common-V3-ndk.so \
    -lbinder_ndk -lcamera_metadata -lfmq -lcutils -lutils -llog -lsync -lnativewindow \
    -ljpeg -lexif -lyuv -ltinyxml2 -lc++ -lm -ldl
echo "linked $build/$service"

# Every library the service needs must be one a vendor process finds in the
# container: in our package, /vendor/lib64, the VNDK APEX or the LL-NDK in
# /system/lib64 (bionic's own from the runtime APEX). Checked through the
# whole dependency tree.
pkg=$out/package
search=("$pkg/vendor/lib64" "$sysroot/vendor/lib64" "$vndk" "$sysroot/system/lib64"
        "$sysroot/system/apex/com.android.runtime/lib64/bionic")
needed() { "$llvm/bin/llvm-readelf" -d "$1" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'; }
resolve() {
    local d
    for d in "${search[@]}"; do
        [[ -e $d/$1 ]] && { echo "$d/$1"; return 0; }
    done
    return 1
}
rm -rf "$pkg"
install -D -m755 "$build/$service" "$pkg/vendor/bin/hw/$service"
"$llvm/bin/llvm-strip" --strip-unneeded "$pkg/vendor/bin/hw/$service"
mkdir -p "$pkg/vendor/lib64"	# nothing of ours: everything is the container's
install -D -m644 "$here/$service.rc" "$pkg/vendor/etc/init/$service.rc"
install -D -m644 "$here/$service.xml" "$pkg/vendor/etc/vintf/manifest/$service.xml"
install -D -m644 "$here/external_camera_config.xml" "$pkg/vendor/etc/external_camera_config.xml"

declare -A seen=()
queue=("$pkg/vendor/bin/hw/$service")
missing=0
echo "NEEDED by $service:"
for lib in $(needed "$pkg/vendor/bin/hw/$service"); do
    if path=$(resolve "$lib"); then echo "  $lib -> ${path#$out/}"; else echo "  $lib -> MISSING"; fi
done
while ((${#queue[@]})); do
    elf=${queue[0]}
    queue=("${queue[@]:1}")
    for lib in $(needed "$elf"); do
        [[ -n ${seen[$lib]:-} ]] && continue
        seen[$lib]=1
        if path=$(resolve "$lib"); then
            queue+=("$path")
        else
            echo "  $lib (needed by $(basename "$elf")) is not in the container" >&2
            missing=1
        fi
    done
done
((missing == 0)) || exit 1
echo "all ${#seen[@]} libraries in the dependency tree resolve in the container"
(cd "$pkg" && find vendor -type f | sort | xargs sha256sum >SHA256SUMS)
echo "packaged in $pkg"
