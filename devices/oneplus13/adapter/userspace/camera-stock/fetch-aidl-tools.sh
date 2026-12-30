#!/bin/bash
# fetch-aidl-tools.sh OUT: what build-client.sh needs besides the NDK and
# stock's images: the SDK's aidl (build-tools r35), AOSP's camera, common,
# fmq and graphics interfaces, binder's NDK headers and the camera metadata
# headers, all from android15-release.
set -euo pipefail
out=$(realpath -m "$1")
aosp=https://android.googlesource.com/platform
branch=refs/heads/android15-release
mkdir -p "$out" && cd "$out"
curl -sSfL -o build-tools.zip https://dl.google.com/android/repository/build-tools_r35_linux.zip
unzip -qo build-tools.zip 'android-15/aidl' 'android-15/lib64/*'
for d in camera common/aidl common/fmq/aidl graphics/common/aidl graphics/allocator/aidl; do
    dest=hw/$(echo "$d" | tr / _)
    [[ $d == camera ]] && dest=hw/camera
    mkdir -p "$dest"
    curl -sSfL "$aosp/hardware/interfaces/+archive/$branch/$d.tar.gz" | tar -xz -C "$dest"
done
mkdir -p binder media
curl -sSfL "$aosp/frameworks/native/+archive/$branch/libs/binder/ndk.tar.gz" | tar -xz -C binder
curl -sSfL "$aosp/system/media/+archive/$branch/camera/include.tar.gz" | tar -xz -C media
echo "aidl tools in $out"
