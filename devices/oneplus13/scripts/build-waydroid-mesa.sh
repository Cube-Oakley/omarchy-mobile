#!/bin/bash
# build-waydroid-mesa.sh MESA_SRC NDK OUT: Mesa for Android in Waydroid.
#
# Builds Mesa (the host's version, 26.2.3, whose Adreno 830 entry is real)
# with the Android NDK for the Waydroid vendor image (Android 13, API 33):
# freedreno for EGL, GL ES 1 and 2 and GBM, turnip for Vulkan, the vendor's
# library names (_mesa suffixes, libgbm_mesa.so, dri_gbm.so in /vendor/lib64).
# Android's own libraries (log, sync, hardware, nativewindow) are linked
# through Mesa's stubs, libdrm resolves to the vendor's at run time and libc++
# is linked in. No LLVM, so no llvmpipe: the CPU set stays the vendor's.
# Packages OUT/gpu/lib64/... with SHA256SUMS for /opt/oneplus13-waydroid-mesa/gpu
# (scripts/waydroid-render.sh). Needs meson, mako and pyyaml (the
# out/mesa-tools-venv), and network once for the libdrm subproject.
set -euo pipefail
src=$(realpath "$1") ndk=$(realpath "$2") out=$(realpath -m "$3")
build=$out/build
cross=$out/android-aarch64.ini
mkdir -p "$out"
bin=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin
cat >"$cross" <<EOF
[binaries]
ar = '$bin/llvm-ar'
c = ['$bin/aarch64-linux-android33-clang']
cpp = ['$bin/aarch64-linux-android33-clang++', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '--start-no-unused-arguments', '-static-libstdc++', '--end-no-unused-arguments']
c_ld = 'lld'
cpp_ld = 'lld'
strip = '$bin/llvm-strip'
pkg-config = '/bin/false'

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
EOF
[[ -d $build ]] || meson setup "$build" "$src" --cross-file "$cross" \
    -Dprefix=/vendor -Dlibdir=lib64 -Dbuildtype=release -Db_ndebug=true \
    -Dplatforms=android -Dplatform-sdk-version=33 -Dandroid-stub=true \
    -Dandroid-libbacktrace=disabled \
    -Dgallium-drivers=freedreno -Dvulkan-drivers=freedreno -Dfreedreno-kmds=msm \
    -Degl=enabled -Dgles1=enabled -Dgles2=enabled -Dgbm=enabled -Dglx=disabled \
    -Degl-lib-suffix=_mesa -Dgles-lib-suffix=_mesa -Dgbm-backends-path=/vendor/lib64 \
    -Dllvm=disabled -Dxmlconfig=disabled -Dzstd=disabled -Dvalgrind=disabled \
    -Dlibunwind=disabled -Dlmsensors=disabled -Dallow-fallback-for=libdrm
ninja -C "$build"
pkg=$out/gpu
rm -rf "$pkg"
put() { install -D -m644 "$build/$1" "$pkg/lib64/$2"; "$bin/llvm-strip" "$pkg/lib64/$2"; }
put src/gallium/targets/dri/libgallium_dri.so libgallium_dri.so
put src/gbm/libgbm_mesa.so libgbm_mesa.so
put src/gbm/backends/dri/dri_gbm.so dri_gbm.so
put src/egl/libEGL_mesa.so egl/libEGL_mesa.so
put src/mesa/glapi/es1api/libGLESv1_CM_mesa.so egl/libGLESv1_CM_mesa.so
put src/mesa/glapi/es2api/libGLESv2_mesa.so egl/libGLESv2_mesa.so
put src/freedreno/vulkan/libvulkan_freedreno.so hw/vulkan.freedreno.so
(cd "$pkg" && find lib64 -type f | sort | xargs sha256sum >SHA256SUMS)
echo "packaged in $pkg"
