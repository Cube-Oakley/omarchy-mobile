#!/bin/bash
# Bounded auxiliary allocator for APS diagnostics. Registers an alternate
# service name; the camera provider's default allocator is untouched.
set -euo pipefail
[[ $# == 0 && -c /dev/dri/renderD128 && ! -e /dev/dri/renderD129 ]]
pid=$(cat /run/cam-hal-logs/lab.pid)
[[ $pid =~ ^[1-9][0-9]*$ ]] && kill -0 "$pid"
read -r hash _ < <(sha256sum /run/cam-hal/vendor/lib64/libgsl.so)
[[ $hash == acf981cc71940ec0452074f2ab717fc7a12da70bc382b9eaaefbaef8c354cb2b ]]
export ENTER_LIBS=/odm/lib64:/vendor/lib64:/vendor/lib64/hw:/system/lib64
export ENTER_PRELOAD='/data/local/omarchy-aps/cltrace/aps-gsl-drm-probe.so /data/local/omarchy-aps/aps-vendor-shim.so /data/local/omarchy-aps/aps-cxx-shim.so'
export ENTER_UID=1000 ENTER_GID=1003
export APS_GPU_ALLOCATOR=1 APS_DRM_FIX_WAIT=1
export ENTER_KEEP='APS_GPU_ALLOCATOR APS_DRM_FIX_WAIT'
unset ENTER_CAPS
ulimit -c 0
deadline=120s
if [[ ${APS_SESSION_CONTROL:-0} != 0 ]]; then
    [[ $APS_SESSION_CONTROL == 1 ]] || exit 2
    deadline=240s
    [[ ${APS_PIPELINE:-0} != 1 ]] || deadline=6h	# the app's resident session
fi
exec timeout --kill-after=5s "$deadline" nsenter -t "$pid" -m -p -r -w -- \
    unshare -m --propagation private bash -se <<'INNER'
scratch=$(mktemp -d /tmp/aps-allocator-drm.XXXXXX)
mounted=false
cleanup() {
    if $mounted; then umount /run/cam-hal/dev/dri || return; fi
    rm -rf "$scratch"
}
trap cleanup EXIT
chmod 0755 "$scratch"
cp -a /dev/dri/. "$scratch/"
ln -s renderD128 "$scratch/renderD129"
mkdir -p /run/cam-hal/dev/dri
mount --bind "$scratch" /run/cam-hal/dev/dri
mounted=true
/opt/oneplus13-camera-stock/bin/enter-android /run/cam-hal \
    /vendor/bin/hw/vendor.qti.hardware.display.allocator-service
INNER
