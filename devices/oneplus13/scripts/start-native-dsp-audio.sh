#!/bin/bash
# Start the private audio-PD library listener before NLC graph construction.
set -euo pipefail
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == 'OnePlus 13 CPH2655 Omarchy USB probe' ]]
base=/opt/oneplus13-fastrpc
sensor=/opt/oneplus13-sensors
node=/sys/firmware/devicetree/base/soc@0/remoteproc@6800000/glink-edge/fastrpc
[[ -e $node/qcom,static-pd-contexts ]]
[[ $(od -An -tx1 "$node/compute-cb@5/pd-type" | tr -d ' \n') == 00000002 ]]
# Modules for the running kernel: a release's own folder when there is
# one (probe21 and later), else the package's own (probe20).
mods=$sensor; [[ -f $sensor/$(uname -r)/KERNELRELEASE ]] && mods=$sensor/$(uname -r)
[[ $(cat "$mods/KERNELRELEASE") == "$(uname -r)" ]]
(cd "$sensor" && sha256sum --quiet -c modules.sha256)
[[ $mods == "$sensor" ]] || (cd "$mods" && sha256sum --quiet -c SHA256SUMS)
(cd "$base" && sha256sum --quiet -c SHA256SUMS)
[[ $(cat /sys/class/remoteproc/remoteproc0/state) == running ]]
mkdir /run/oneplus13-dsp-audio-started || {
    echo 'Audio DSP listener already attempted this boot; inspect its log.' >&2
    exit 1
}
(
    flock 9
    [[ -d /sys/module/fastrpc ]] || insmod "$mods/fastrpc.ko"
) 9>/run/oneplus13-fastrpc-module.lock
[[ -c /dev/fastrpc-adsp-secure && -c /dev/dma_heap/system ]]
# Expose read-only libraries and two device nodes, with private PID/network
# namespaces and temporary storage. Factory/NV paths are absent.
bwrap --unshare-pid --unshare-net --unshare-ipc --unshare-uts --cap-drop ALL \
    --ro-bind /usr /usr --symlink usr/lib /lib --symlink usr/lib /lib64 \
    --symlink usr/bin /bin --ro-bind "$base" /app \
    --ro-bind /sys/firmware/devicetree/base/model /sys/firmware/devicetree/base/model \
    --proc /proc --dev /dev --dir /dev/dma_heap \
    --dev-bind /dev/fastrpc-adsp-secure /dev/fastrpc-adsp-secure \
    --dev-bind /dev/dma_heap/system /dev/dma_heap/system \
    --tmpfs /tmp --tmpfs /run --chdir /tmp --clearenv \
    --setenv PATH /usr/bin --setenv LD_LIBRARY_PATH /app/lib \
    --setenv ADSP_LIBRARY_PATH '/app/files/dsp;/app/files/vendor' \
    --setenv DSP_LIBRARY_PATH '/app/files/dsp;/app/files/vendor' \
    /app/bin/adsprpcd audiopd adsp \
    >/run/oneplus13-dsp-audio.log 2>&1 </dev/null &
listener=$!
printf '%s\n' "$listener" >/run/oneplus13-dsp-audio.pid
for attempt in {1..100}; do
    kill -0 "$listener" 2>/dev/null || break
    if grep -qx 'DSP default listener ready: audiopd' /run/oneplus13-dsp-audio.log; then
        echo 'Audio DSP file service ready'
        exit 0
    fi
    sleep 0.1
done
kill "$listener" 2>/dev/null || true
wait "$listener" 2>/dev/null || true
echo 'Audio DSP file service failed; clean reboot required before retry.' >&2
exit 1
