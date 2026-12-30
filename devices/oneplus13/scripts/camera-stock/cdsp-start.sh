#!/bin/bash
# cdsp-start.sh: start the OnePlus 13's CDSP for stock photo processing (the
# AI passes and Night's denoiser run on it), once a boot.
#
# The boot tree keeps the CDSP's reserved memory (prepare-probe-dtb.py
# --cdsp) and leaves it disabled. cdsp-probe-dt enables and boots it; then,
# with only the CDSP stopped, cdsp-fastrpc-dt exposes FastRPC's unsigned-user
# context through fastrpc-cdsp-release (the CDSP-only driver with the heap,
# signal, interrupted-call and last-close fixes, kernel/fastrpc 0004-0006)
# and it starts again. Never rebind a live channel: that crashed the CDSP.
# None of these modules unloads; a boot that set them up differently needs
# a reboot. Run by aps-ready.sh; a no-op once done.
set -euo pipefail
aps=$(cd -- "$(dirname -- "$0")" && pwd)
mods=$aps/modules/$(uname -r)
firmware=/opt/oneplus13-cdsp/firmware

ready() {
    [[ $(cat /sys/module/cdsp_fastrpc_dt/parameters/context 2>/dev/null) == 2 &&
       $(cat /sys/module/cdsp_fastrpc_dt/parameters/release_driver 2>/dev/null) == Y ]] &&
        grep -q '^fastrpc_cdsp_release ' /proc/modules && [[ -c /dev/fastrpc-cdsp ]]
}
cdsp() {
    for r in /sys/class/remoteproc/remoteproc*; do
        [[ -e $r/name && $(cat "$r/name") == cdsp ]] && { echo "$r"; return 0; }
    done
    return 1
}
state() {	# REMOTEPROC STATE SECONDS
    for ((i = 0; i < $3 * 10; i++)); do
        [[ $(cat "$1/state") == "$2" ]] && return 0
        sleep 0.1
    done
    echo "CDSP is $(cat "$1/state"), not $2" >&2
    return 1
}

ready && exit 0
grep -q '^cdsp_fastrpc_dt ' /proc/modules &&
    { echo 'CDSP FastRPC was set up differently this boot; reboot to change it' >&2; exit 1; }
[[ -e /sys/firmware/devicetree/base/reserved-memory/cdsp@9d200000 ]] ||
    { echo 'This boot tree has no CDSP memory (prepare-probe-dtb.py --cdsp)' >&2; exit 1; }
grep -q '^fastrpc ' /proc/modules || { echo 'FastRPC (the ADSP driver) is not loaded' >&2; exit 1; }
(cd "$firmware" && sha256sum --quiet -c SHA256SUMS) || { echo 'CDSP firmware differs from its SHA256SUMS' >&2; exit 1; }
for m in cdsp-probe-dt cdsp-fastrpc-dt fastrpc-cdsp-release; do
    [[ -f $mods/$m.ko ]] || { echo "No $m for $(uname -r)" >&2; exit 1; }
done

# The kernel reads firmware in init's root.
link=/proc/1/root/lib/firmware/qcom/oneplus13-cdsp
mkdir -p "${link%/*}"
if [[ -e $link || -L $link ]]; then
    [[ $(readlink "$link") == /run/arch$firmware ]] || { echo "$link points elsewhere" >&2; exit 1; }
else ln -s "/run/arch$firmware" "$link"; fi

grep -q '^fastrpc_cdsp_release ' /proc/modules || insmod "$mods/fastrpc-cdsp-release.ko"
if ! r=$(cdsp); then
    grep -q '^cdsp_probe_dt ' /proc/modules || insmod "$mods/cdsp-probe-dt.ko" apply=1
    for ((i = 0; i < 100; i++)); do r=$(cdsp) && break; sleep 0.1; done
    [[ -n ${r:-} ]] || { echo 'The CDSP remoteproc did not appear' >&2; exit 1; }
    state "$r" running 30	# it boots by itself, its FastRPC child still disabled
fi
# As tested: a crashed CDSP stays down (no automatic recovery).
echo disabled > "$r/recovery"
if [[ $(cat "$r/state") != offline ]]; then
    echo stop > "$r/state"
    state "$r" offline 10
fi
insmod "$mods/cdsp-fastrpc-dt.ko" context=2 release_driver=1
echo start > "$r/state"
state "$r" running 30
for ((i = 0; i < 100; i++)); do ready && break; sleep 0.1; done
ready || { echo 'The CDSP FastRPC device did not appear' >&2; exit 1; }
echo 'CDSP started with the unsigned FastRPC context'
