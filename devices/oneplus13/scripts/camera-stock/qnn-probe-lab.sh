#!/bin/bash
# Standalone QNN test using only the original camera runtime and DSP libraries.
set -euo pipefail
[[ $# == 1 && ( $1 == --init || $1 == --add || $1 == --interrupt ) ]] || exit 2
root=/run/cam-hal
pid=$(cat /run/cam-hal-logs/lab.pid)
[[ $pid =~ ^[1-9][0-9]*$ ]] && kill -0 "$pid"
[[ $(cat /sys/module/cdsp_fastrpc_dt/parameters/context) == 2 ]]
[[ -x $root/data/local/omarchy-aps/qnn-probe ]]
[[ -c /dev/fastrpc-cdsp && -c /dev/fastrpc-cdsp-secure ]]
(cd /opt/oneplus13-cdsp/dsp/cdsp && sha256sum --quiet -c SHA256SUMS)
export ENTER_LIBS=/odm/lib64:/vendor/lib64:/vendor/lib64/hw:/system/lib64:/system_ext/lib64
export ENTER_PRELOAD='/system/lib64/omarchy-android-shim.so /system/lib64/omarchy-android-cxx-shim.so'
export ENTER_UID=0 ENTER_GID=0
export ADSP_LIBRARY_PATH='/odm/lib/rfsa/adsp;/vendor/dsp;/vendor/lib64/rfs/dsp'
export ENTER_KEEP='ADSP_LIBRARY_PATH OMARCHY_LOG_PRIORITY'
if [[ ${QNN_CORE:-0} == 1 ]]; then
    [[ $(cat /proc/sys/kernel/core_pattern) == core ]]
    private=$(mktemp -d "$root/data/local/omarchy-aps/qnn-core.XXXXXX")
    export QNN_CORE_DIR=${private#"$root"}
    export ENTER_KEEP="$ENTER_KEEP QNN_CORE_DIR"
    printf 'Private QNN core directory: %s\n' "$private"
fi
unset ENTER_CAPS
exec timeout --kill-after=5s 40s nsenter -t "$pid" -m -p -r -w -- \
    unshare -m --propagation private bash -se -- "$1" <<'INNER'
set -o pipefail
root=/run/cam-hal
mount -t tmpfs -o size=1m,mode=0755 qnn-probe-dev "$root/dev"
for name in null zero random urandom fastrpc-cdsp fastrpc-cdsp-secure; do
    touch "$root/dev/$name"
    mount --bind "/dev/$name" "$root/dev/$name"
done
mkdir "$root/dev/dma_heap"
touch "$root/dev/dma_heap/system"
mount --bind /dev/dma_heap/system "$root/dev/dma_heap/system"
mount --bind /opt/oneplus13-cdsp/dsp/cdsp "$root/vendor/dsp"
mount -o remount,bind,ro "$root/vendor/dsp"
output=$(mktemp /tmp/qnn-probe.XXXXXX)
trap 'rm -f "$output"' EXIT
set +e
/opt/oneplus13-camera-stock/bin/enter-android "$root" \
    /data/local/omarchy-aps/qnn-probe "$1" 2>&1 | tee "$output"
statuses=("${PIPESTATUS[@]}")
set -e
[[ ${statuses[1]} == 0 ]]
if [[ $1 == --interrupt ]]; then
    [[ ${statuses[0]} == 143 ]]
    grep -Fxq 'QNN interruption probe: initialized; terminating with SIGTERM' "$output"
    echo 'QNN termination observed; verify kernel context counters separately'
    exit 0
fi
[[ ${statuses[0]} == 0 ]]
grep -Eq '^QNN HTP (numerical add|initialization) and cleanup PASS' "$output"
if grep -Eq '(^|libc: )FORTIFY:|Fatal signal [0-9]+' "$output"; then exit 1; fi
INNER
