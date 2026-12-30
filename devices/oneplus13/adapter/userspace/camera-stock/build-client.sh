#!/bin/bash
# build-client.sh OUT: camera clients and APS metadata exporter, built with the NDK's
# clang against stock's own libraries (their AIDL proxies and the platform
# libc++, whose std::__1 they use; the NDK's is std::__ndk1).
#   NDK        the NDK's LLVM prebuilt (default: out/android-ndk/android-ndk-r28c/...)
#   AIDL_TOOLS aidl, AOSP interfaces and binder's NDK headers (out/aidl-tools)
#   STOCK      stock's extracted images (out/fp-survey)
# Stock libraries and generated code stay in OUT (out/cam-client); only
# declarations are generated (aidl-gen.sh), never stock code.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
dev=$(cd "$here/../../.." && pwd)
out=$(realpath -m "$1")
ndk=${NDK:-$dev/out/android-ndk/android-ndk-r28c/toolchains/llvm/prebuilt/linux-x86_64}
tools=${AIDL_TOOLS:-$dev/out/aidl-tools}
stock=$(realpath -e "${STOCK:-$dev/out/fp-survey}")
mkdir -p "$out"
[[ -d $out/aidl/include ]] || "$here/aidl-gen.sh" "$tools" "$out/aidl"
if [[ ! -d $out/libcxx ]]; then	# the NDK's libc++ headers, in the platform's namespace
    cp -a "$ndk/sysroot/usr/include/c++/v1" "$out/libcxx"
    sed -i 's/#define _LIBCPP_ABI_NAMESPACE __ndk1/#define _LIBCPP_ABI_NAMESPACE __1/' \
        "$out/libcxx/__config_site"
fi
mkdir -p "$out/libs"
while IFS= read -r lib; do
    [[ -s $stock/$lib ]] || { echo "Missing $lib under STOCK. See stage-link-libs.sh." >&2; exit 1; }
    ln -sf "$stock/$lib" "$out/libs/"
done < "$here/client-libs.txt"
b=$tools/binder
# cam-client (the lab's test client) and cam-bridge (stock's camera for the
# desktop's camera engine, overlay/mobile/camera: the protocol's header).
for tool in cam-client cam-bridge cam-aps-snapshot cam-aps-burst; do
    "$ndk/bin/clang++" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
        -std=c++20 -O2 -fno-rtti -Wall -Wno-unused-parameter -nostdinc++ -isystem "$out/libcxx" \
        -I "$out/aidl/include" -I "$b/include_cpp" -I "$b/include_ndk" -I "$b/include_platform" \
        -I "$tools/media" -I "$here/include" -I "$dev/../../overlay/mobile/camera/src" \
        -D__ANDROID_VENDOR__ -o "$out/$tool" "$here/$tool.cpp" \
        -nostdlib++ -L "$out/libs" -lc++ -lbinder_ndk -lcamera_metadata -llog -ldl \
        -l:android.hardware.camera.provider-V2-ndk.so -l:android.hardware.camera.device-V2-ndk.so \
        -l:android.hardware.camera.common-V1-ndk.so -l:android.hardware.common-V2-ndk.so \
        -l:android.hardware.common.fmq-V1-ndk.so -l:android.hardware.graphics.common-V5-ndk.so \
        -l:android.hardware.graphics.allocator-V2-ndk.so -Wl,--allow-shlib-undefined
done
# stub-services: Binder stubs for services the lab does not run.
"$ndk/bin/clang++" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
    -std=c++20 -O2 -fno-rtti -Wall -nostdinc++ -isystem "$out/libcxx" \
    -I "$b/include_ndk" -I "$b/include_platform" -I "$here/include" -D__ANDROID_VENDOR__ \
    -o "$out/stub-services" "$here/stub-services.cpp" \
    -nostdlib++ -L "$out/libs" -lc++ -lbinder_ndk -Wl,--allow-shlib-undefined
"$ndk/bin/clang++" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
    -std=c++20 -O2 -fno-rtti -Wall -nostdinc++ -isystem "$out/libcxx" -shared -fPIC \
    -o "$out/omarchy-android-cxx-shim.so" "$here/cam-cxx-shim.cpp" -nostdlib++ -L "$out/libs" -lc++
# The lab's shim (cam-shim.c), against the runtime's Bionic: never the host's glibc.
aarch64-linux-gnu-gcc -std=gnu11 -O2 -Wall -shared -fPIC -nostdlib -fno-stack-protector \
    -U_FORTIFY_SOURCE -mno-outline-atomics -o "$out/omarchy-android-shim.so" "$here/cam-shim.c" \
    -L "$stock/apex-runtime/root/lib64/bionic" -lc -ldl
echo "built camera clients, APS metadata/burst tools, stub-services and shims in $out"
