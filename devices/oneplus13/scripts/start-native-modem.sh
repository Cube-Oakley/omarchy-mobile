#!/bin/bash
# Optional modem startup: tqftpserv, then rmtfs serving the EFS and OnePlus NV
# partitions READ-ONLY (the modem's writes stay in rmtfs's RAM shadow; the
# partitions are also kernel read-only from boot), then rmtfs starts the MPSS
# remoteproc. One attempt per boot; logs in /run/oneplus13-modem*.log.
set -euo pipefail
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == 'OnePlus 13 CPH2655 Omarchy USB probe' ]]
dt=/sys/firmware/devicetree/base/soc@0/remoteproc@4080000
[[ -e $dt/firmware-name ]]
base=/opt/oneplus13-modem
# Modules for the running kernel: a release's own folder when there is
# one (probe21 and later), else the package's own (probe20).
mods=$base; [[ -f $base/$(uname -r)/KERNELRELEASE ]] && mods=$base/$(uname -r)
[[ $(cat "$mods/KERNELRELEASE") == "$(uname -r)" ]]
(cd "$base" && sha256sum --quiet -c SHA256SUMS)
[[ $mods == "$base" ]] || (cd "$mods" && sha256sum --quiet -c SHA256SUMS)
mkdir /run/oneplus13-modem-started || {
    echo 'Modem startup already attempted this boot; inspect the logs.' >&2
    exit 1
}
# Firmware for the kernel loader (recovery root) and for tqftpserv (this root),
# which serves modem_pr files from beside the remoteproc's firmware.
link() {
    if [[ -e $1 || -L $1 ]]; then [[ $(readlink "$1") == "$2" ]]; else ln -s "$2" "$1"; fi
}
link /proc/1/root/lib/firmware/qcom/oneplus13-modem /run/arch$base/firmware
mkdir -p /usr/lib/firmware/qcom
link /usr/lib/firmware/qcom/oneplus13-modem $base/firmware
# EFS and NV partitions by name, verified kernel read-only, under the names
# rmtfs asks for. Nothing is copied.
efs=/run/oneplus13-efs
rm -rf "$efs"; mkdir -m 700 "$efs"
# rmtfs -o names (its partition table's "file" column), not partition labels.
declare -A want=([modemst1]=modem_fs1 [modemst2]=modem_fs2 [fsg]=modem_fsg
                 [fsc]=modem_fsc [oplusstanvbk_a]=oem_stanvbk [oplusdycnvbk]=oem_dycnvbk)
found=0
for b in /sys/class/block/sd*[0-9]; do
    name=$(sed -n 's/^PARTNAME=//p' "$b/uevent")
    [[ -n $name && -n ${want[$name]:-} ]] || continue
    dev=/dev/${b##*/}
    [[ $(blockdev --getro "$dev") == 1 ]]
    ln -s "$dev" "$efs/${want[$name]}"
    found=$((found + 1))
done
(( found == ${#want[@]} ))
mp() { modprobe -d /opt/oneplus13-audio/root "$@"; }
mp rmtfs_mem
# ModemManager multiplexes data over rmnet links on rmnet_ipa0; the kernel
# cannot autoload rmnet from this private module tree.
mp rmnet
[[ -e /dev/qcom_rmtfs_mem1 ]]
# The boot tree keeps the IPA and modem nodes disabled; enabling one probes
# it now. IPA first: it loads its GSI firmware (from the links above) and must
# be ready for the modem's clock query and setup handshake. The helper module
# always exits with EAGAIN.
enable() {
    local path=$1 node=/sys/firmware/devicetree/base$1
    if [[ $(tr -d '\0' <"$node/status") == disabled ]]; then
        insmod "$mods/op13-of-enable.ko" node="$path" 2>/dev/null || true
    fi
    [[ $(tr -d '\0' <"$node/status") == okay ]]
}
# --no-ipa (bring-up): leave IPA out, so the modem starts without a data path.
if [[ ${1:-} != --no-ipa && -e /sys/firmware/devicetree/base/soc@0/ipa@3f40000 ]]; then
    mp ipa
    enable /soc@0/ipa@3f40000
    for n in {1..20}; do [[ -e /sys/bus/platform/drivers/ipa/3f40000.ipa ]] && break; sleep 0.5; done
    [[ -e /sys/bus/platform/drivers/ipa/3f40000.ipa ]] || echo 'IPA did not bind; the modem starts without data' >&2
fi
enable /soc@0/remoteproc@4080000
rproc=
for n in {1..40}; do
    for r in /sys/class/remoteproc/remoteproc*; do
        [[ $(readlink -f "$r") == */4080000.remoteproc/remoteproc/* ]] && rproc=$r
    done
    [[ -n $rproc ]] && break
    sleep 0.5
done
[[ -n $rproc ]]
# Bring-up: a modem crash stays down for inspection instead of restarting.
[[ ! -e $base/no-recovery ]] || echo disabled >"$rproc/recovery"
export LD_LIBRARY_PATH=$base/lib
nohup "$base/bin/tqftpserv" >/run/oneplus13-tqftpserv.log 2>&1 </dev/null &
sleep 1
# -s: rmtfs starts the modem once its storage service is published.
nohup "$base/bin/rmtfs" -o "$efs" -r -s -v >/run/oneplus13-rmtfs.log 2>&1 </dev/null &
for n in {1..60}; do
    [[ $(cat "$rproc/state") == running ]] && { echo 'Modem running'; exit 0; }
    sleep 1
done
echo 'Modem did not reach running state' >&2
exit 1
