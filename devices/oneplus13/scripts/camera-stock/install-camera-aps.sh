#!/bin/bash
# install-camera-aps.sh [KERNEL_TREE]: build the OnePlus 13's stock photo
# processing runtime (the APS session: collector, ART worker, shims, OpenCL
# adapter, coherent-import module, helpers) and install it on the phone in
# /opt/oneplus13-camera-stock/aps, with aps-ready.sh, which stages it into
# the camera lab and tells Omarchy Camera (/run/omarchy-aps/ready).
#
# KERNEL_TREE is the built kernel the phone runs (default out/linux-op13-stockcam);
# msm-coherent-import and the CDSP modules are built against it (the FastRPC
# driver from the patched probe21 source, checked against the tested build).
# Stock's own pieces never come from git: the camera unit SDK jar and ART
# boot classpath are taken from the phone's existing lab staging (or kept
# from an earlier install), the OpenCL clone from build-aps-cl-trace.sh
# (stock's library, in ignored out/).
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd)
dev=$(cd -- "$here/../.." && pwd)
adapter=$dev/adapter/userspace/camera-stock
tree=$(realpath "${1:-$dev/out/linux-op13-stockcam}")
ssh=$dev/out/native-probe17/arch-session/ssh
out=$dev/out/aps-install
release=$(cat "$tree/include/config/kernel.release")

rm -rf "$out"
mkdir -p "$out/aps/helpers" "$out/aps/runtime/cltrace" "$out/aps/stock/cltrace" "$out/aps/modules/$release"
bash "$adapter/build-client.sh" "$dev/out/cam-client" > "$out/build-client.log"
bash "$adapter/build-aps-sdk-probe.sh" "$out/sdk" > "$out/build-sdk.log" 2>&1
bash "$adapter/build-aps-cl-trace.sh" "$out/cl" > "$out/build-cl.log"
bash "$dev/kernel/camera-stock/gpu/build.sh" "$tree" "$out/mci" > "$out/build-mci.log"
bash "$dev/kernel/camera-stock/cdsp/build.sh" "$tree" "$out/cdsp" > "$out/build-cdsp.log" 2>&1
bash "$dev/kernel/camera-stock/cdsp/build-release-fix.sh" "$tree" \
    "$out/release" > "$out/build-release.log" 2>&1
read -r hash _ < <(sha256sum "$out/release/fastrpc-cdsp-release.ko")
[[ $hash == ee4084c29155be4a571032195f82756599d42e15b1f678367579efd0a68b12fb ]] ||
    { echo 'fastrpc-cdsp-release.ko differs from the tested build' >&2; exit 1; }

cp "$dev/out/cam-client/cam-aps-burst" "$dev/out/cam-client/cam-aps-snapshot" "$out/aps/runtime/"
for f in aps-sdk-probe.jar aps-sdk-shim.so aps-art-shim.so aps-vendor-shim.so aps-cxx-shim.so \
         aps-worker-loader.so aps-shared-buffer.so; do
    cp "$out/sdk/$f" "$out/aps/runtime/"
done
cp "$here/aps-linker-config.py" "$out/aps/runtime/"
cp "$out/cl/libOpenCL.so" "$out/cl/aps-gsl-drm-probe.so" "$out/aps/runtime/cltrace/"
cp "$out/cl/libCLorig.so" "$out/aps/stock/"
for f in aps-photo-supervisor.py aps-photo-lab.sh aps-burst-lab.sh aps-sdk-probe-lab.sh \
         aps-gpu-allocator-lab.sh aps-session-control.py aps_result_check.py; do
    cp "$here/$f" "$out/aps/helpers/"
done
cp "$here/aps-ready.sh" "$here/cdsp-start.sh" "$out/aps/"
cp "$out/mci/msm-coherent-import.ko" "$out/cdsp/cdsp-probe-dt.ko" "$out/cdsp/cdsp-fastrpc-dt.ko" \
   "$out/release/fastrpc-cdsp-release.ko" "$out/aps/modules/$release/"
rmdir "$out/aps/stock/cltrace"

# One foreground transfer, then the phone-side pieces and the checksums.
tar -C "$out" -cf - aps | "$ssh" 'set -e
    stock=/opt/oneplus13-camera-stock
    rm -rf $stock/aps.new
    mkdir -p $stock/aps.new
    tar -C $stock/aps.new --strip-components=1 -xf -
    for f in ocs-sdk.jar art-classpath.sh; do
        if [[ -f $stock/aps/stock/$f ]]; then cp -a $stock/aps/stock/$f $stock/aps.new/stock/
        elif [[ $f == ocs-sdk.jar ]]; then cp /run/cam-hal/data/local/omarchy-aps/ocs-sdk.jar $stock/aps.new/stock/
        else cp /root/op13-dev/art-classpath.sh $stock/aps.new/stock/; fi
    done
    chown -R root:root $stock/aps.new
    chmod -R go-w $stock/aps.new
    (cd $stock/aps.new && find . -type f ! -name SHA256SUMS -printf "%P\n" | sort | xargs sha256sum > SHA256SUMS)
    rm -rf $stock/aps.old
    [[ ! -d $stock/aps ]] || mv $stock/aps $stock/aps.old
    mv $stock/aps.new $stock/aps
    rm -rf $stock/aps.old
    echo "installed $stock/aps:"; wc -l < $stock/aps/SHA256SUMS'
echo "Run /opt/oneplus13-camera-stock/aps/aps-ready.sh on the phone (start-native-camera.sh does at boot)."
