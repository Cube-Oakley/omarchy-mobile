#!/bin/bash
# Run on the phone after copying the two probe binaries into
# /run/cam-hal/data/local/omarchy-aps/. Does not restart/reconfigure the lab.
# Each accelerator test gets its own process and a bounded lifetime.
# --mesa uses the already-installed Android Mesa package in a private mount
# namespace. It does not change the camera service's driver or properties.
set -euo pipefail
mesa=false
if [[ ${1:-} == --mesa ]]; then mesa=true; shift; fi
[[ $# == 1 ]] || { echo "usage: $0 [--mesa] --inventory|--lifecycle|--egl|--opencl|--fastrpc|--fastrpc-upstream" >&2; exit 2; }
case $1 in
    --inventory|--lifecycle) program=aps-probe ;;
    --gpu-layout|--egl|--opencl|--fastrpc|--fastrpc-upstream) program=aps-runtime-probe ;;
    *) echo "unknown probe: $1" >&2; exit 2 ;;
esac
root=/run/cam-hal
pid=$(cat /run/cam-hal-logs/lab.pid)
[[ $pid =~ ^[1-9][0-9]*$ ]] && kill -0 "$pid"
[[ -x $root/data/local/omarchy-aps/$program ]]
[[ -f $root/system/lib64/omarchy-android-cxx-shim.so ]]
# Vendor-first is essential: stock's system-side mapper fallback picked
# mapper.mediatek.so. The existing C++ shim supplies EGL's missing libbase
# Join symbols, allowing the vendor libbase to remain first.
export ENTER_LIBS=/odm/lib64:/vendor/lib64:/vendor/lib64/hw:/system/lib64:/system_ext/lib64
export ENTER_PRELOAD='/system/lib64/omarchy-android-shim.so /system/lib64/omarchy-android-cxx-shim.so'
export ENTER_UID=1047 ENTER_GID=1006
# Keep the probe independent of the caller's optional enter-android settings.
unset ENTER_CAPS ENTER_KEEP
if [[ ${APS_CL_TRACE:-0} == 1 ]]; then
    [[ $1 == --opencl && $mesa == false ]] || {
        echo 'OpenCL tracing requires the stock OpenCL probe' >&2; exit 2;
    }
    exec timeout --kill-after=5s 30s nsenter -t "$pid" -m -p -r -w -- \
        unshare -m --propagation private bash -se <<'CLTRACE'
[[ -s /run/cam-hal/data/local/omarchy-aps/cltrace/libCLorig.so ]]
mount --bind /run/cam-hal/data/local/omarchy-aps/cltrace/libOpenCL.so /run/cam-hal/vendor/lib64/libOpenCL.so
trap 'umount /run/cam-hal/vendor/lib64/libOpenCL.so' EXIT
/opt/oneplus13-camera-stock/bin/enter-android /run/cam-hal \
    /data/local/omarchy-aps/aps-runtime-probe --opencl
CLTRACE
fi
if [[ $1 == --fastrpc || $1 == --fastrpc-upstream ]]; then
    $mesa && { echo 'FastRPC and Mesa are separate probes' >&2; exit 2; }
    [[ -c /dev/fastrpc-cdsp-secure ]]
    # Access only for this capability-only worker; no production device modes change.
    export ENTER_UID=0 ENTER_GID=0
    if [[ $1 == --fastrpc-upstream ]]; then
        [[ -s $root/data/local/omarchy-aps/fastrpc/libcdsprpc.so ]]
        export ENTER_LIBS=/data/local/omarchy-aps/fastrpc:$ENTER_LIBS
    fi
    exec timeout --kill-after=5s 30s nsenter -t "$pid" -m -p -r -w -- \
        unshare -m --propagation private bash -se <<'FASTRPC'
mount -t tmpfs -o size=1m,mode=0755 aps-rpc-dev /run/cam-hal/dev
for name in null zero random urandom fastrpc-cdsp fastrpc-cdsp-secure; do
    touch "/run/cam-hal/dev/$name"
    mount --bind "/dev/$name" "/run/cam-hal/dev/$name"
done
mkdir /run/cam-hal/dev/dma_heap
touch /run/cam-hal/dev/dma_heap/system
mount --bind /dev/dma_heap/system /run/cam-hal/dev/dma_heap/system
/opt/oneplus13-camera-stock/bin/enter-android /run/cam-hal \
    /data/local/omarchy-aps/aps-runtime-probe --fastrpc
FASTRPC
fi
if $mesa; then
    [[ -f /opt/oneplus13-waydroid-mesa/gpu/lib64/egl/libEGL_mesa.so ]]
    [[ -c /dev/dri/renderD128 ]]
    # The timeout covers setup, probe and cleanup. Namespace teardown also
    # removes private mounts if the probe hangs and the timeout kills us.
    exec timeout --kill-after=5s 30s nsenter -t "$pid" -m -p -r -w -- \
        unshare -m --propagation private bash -se -- "$program" "$1" <<'MESA'
set -euo pipefail
root=/run/cam-hal
scratch=$(mktemp -d /tmp/aps-mesa.XXXXXX)
props_mounted=false libs_mounted=false dri_mounted=false
cleanup() {
    # A driver helper can briefly retain mappings after the client exits.
    # Do not remove overlay backing files while that mount remains busy.
    if $dri_mounted; then umount "$root/dev/dri" || return; fi
    if $libs_mounted; then
        local released=false
        for attempt in 1 2 3 4 5 6 7 8 9 10; do
            if umount "$root/vendor/lib64" 2>/dev/null; then released=true; break; fi
            sleep 0.1
        done
        if ! $released; then
            echo "private Mesa mount still busy; retaining backing files at $scratch" >&2
            return 0
        fi
    fi
    if $props_mounted; then umount "$root/properties" || return; fi
    rm -rf "$scratch"
}
trap cleanup EXIT
mkdir -p "$scratch/upper" "$scratch/work" "$scratch/props"
cp -a "$root/properties/." "$scratch/props/"
mount --bind "$scratch/props" "$root/properties"
props_mounted=true
printf mesa > "$root/properties/ro.hardware.egl"
mount -t overlay aps-mesa \
    -o "lowerdir=$root/vendor/lib64,upperdir=$scratch/upper,workdir=$scratch/work" "$root/vendor/lib64"
libs_mounted=true
cp -a /opt/oneplus13-waydroid-mesa/gpu/lib64/. "$root/vendor/lib64/"
# At most an empty mountpoint is added to the lab's temporary /dev.
mkdir -p "$root/dev/dri"
mount --bind /dev/dri "$root/dev/dri"
dri_mounted=true
/opt/oneplus13-camera-stock/bin/enter-android "$root" "/data/local/omarchy-aps/$1" "$2"
MESA
fi
exec timeout --kill-after=5s 30s nsenter -t "$pid" -m -p -r -w -- \
    /opt/oneplus13-camera-stock/bin/enter-android "$root" \
    "/data/local/omarchy-aps/$program" "$1"
