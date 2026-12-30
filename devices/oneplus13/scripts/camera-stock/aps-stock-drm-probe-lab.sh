#!/bin/bash
# Diagnostic stock GLES/OpenCL backend test. libgsl selects its MSM DRM backend
# only when /dev/dri/renderD129 exists. Mainline exposes this GPU as renderD128.
# Provide an alias and the real DRM devices in a private mount namespace.
set -euo pipefail
[[ $# == 1 && ( $1 == --gpu-layout || $1 == --opencl || $1 == --opencl-contexts || $1 == --opencl-dmabuf || $1 == --opencl-dmabuf-threads || $1 == --egl ) ]] || exit 2
pid=$(cat /run/cam-hal-logs/lab.pid)
[[ $pid =~ ^[1-9][0-9]*$ ]] && kill -0 "$pid"
[[ -c /dev/dri/renderD128 ]]
export ENTER_LIBS=/odm/lib64:/vendor/lib64:/vendor/lib64/hw:/system/lib64:/system_ext/lib64
export ENTER_PRELOAD='/system/lib64/omarchy-android-shim.so /system/lib64/omarchy-android-cxx-shim.so'
if [[ ${APS_DRM_WC:-0} == 1 ]]; then
    read -r hash _ < <(sha256sum /run/cam-hal/vendor/lib64/libgsl.so)
    [[ $hash == acf981cc71940ec0452074f2ab717fc7a12da70bc382b9eaaefbaef8c354cb2b ]]
    export ENTER_PRELOAD="/data/local/omarchy-aps/cltrace/aps-gsl-drm-probe.so $ENTER_PRELOAD"
fi
export ENTER_UID=1047 ENTER_GID=1006
unset ENTER_CAPS
export ENTER_KEEP='APS_DRM_FIX_WAIT APS_CL_SYNC_IMPORT'
if [[ ${APS_CL_SYNC_IMPORT:-0} == 1 ]]; then
    [[ ${APS_CL_TRACE:-0} == 1 && ${APS_DRM_WC:-0} == 1 && ${APS_DRM_FIX_WAIT:-0} == 1 ]] || {
        echo 'Synchronous imports require the CL wrapper and context-aware GSL fence adapter' >&2
        exit 2
    }
fi
export APS_CL_TRACE=${APS_CL_TRACE:-0}
export APS_DMA_CACHE=${APS_DMA_CACHE:-writeback}
export APS_DMA_CL_SYNC_ONLY=${APS_DMA_CL_SYNC_ONLY:-0}
export APS_DMA_DIRECT_HOST=${APS_DMA_DIRECT_HOST:-0}
exec timeout --kill-after=5s 30s nsenter -t "$pid" -m -p -r -w -- \
    unshare -m --propagation private bash -se -- "$1" <<'INNER'
set -euo pipefail
scratch=$(mktemp -d /tmp/aps-stock-drm.XXXXXX)
mounted=false
cl_mounted=false
output=$(mktemp /tmp/aps-stock-drm-output.XXXXXX)
cleanup() {
    if $cl_mounted; then umount /run/cam-hal/vendor/lib64/libOpenCL.so || return; fi
    if $mounted; then umount /run/cam-hal/dev/dri || return; fi
    rm -rf "$scratch"
    rm -f "$output"
}
trap cleanup EXIT
chmod 0755 "$scratch"
cp -a /dev/dri/. "$scratch/"
# Preserve a real renderD129 if the numbering ever changes: do not guess then.
[[ ! -e $scratch/renderD129 ]]
ln -s renderD128 "$scratch/renderD129"
mkdir -p /run/cam-hal/dev/dri
mount --bind "$scratch" /run/cam-hal/dev/dri
mounted=true
if [[ $APS_CL_TRACE == 1 ]]; then
    mount --bind /run/cam-hal/data/local/omarchy-aps/cltrace/libOpenCL.so /run/cam-hal/vendor/lib64/libOpenCL.so
    cl_mounted=true
fi
if [[ $1 == --opencl-dmabuf-threads ]]; then
    /opt/oneplus13-camera-stock/bin/enter-android /run/cam-hal \
        /data/local/omarchy-aps/aps-dmabuf-thread-probe
elif [[ $1 == --opencl-dmabuf ]]; then
    args=()
    [[ $APS_DMA_CACHE != iocoherent ]] || args+=(--iocoherent)
    [[ $APS_DMA_CL_SYNC_ONLY != 1 ]] || args+=(--cl-sync-only)
    [[ $APS_DMA_DIRECT_HOST != 1 ]] || args+=(--direct-host)
    /opt/oneplus13-camera-stock/bin/enter-android /run/cam-hal \
        /data/local/omarchy-aps/aps-dmabuf-probe "${args[@]}"
else
    /opt/oneplus13-camera-stock/bin/enter-android /run/cam-hal \
        /data/local/omarchy-aps/aps-runtime-probe "$1"
fi 2>&1 | tee "$output"
# A correct pixel/sample alone must not hide a context/teardown failure.
# ETIMEDOUT (110) is used by stock's nonblocking fence polls and is expected.
if grep -Eq 'GSLDRM unscoped wait|GSLDRM unexpected|GSLDRM ioctl .*errno=22|unsubmitted timestamp|IMPORT fatal:|Fatal signal|FORTIFY:' "$output"; then
    echo 'GPU context or native runtime failed' >&2
    exit 1
fi
INNER
