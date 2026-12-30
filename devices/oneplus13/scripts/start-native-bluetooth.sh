#!/bin/bash
# Optional CPH2655 Bluetooth startup. A failed attempt is skipped next boot.
set -euo pipefail
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == 'OnePlus 13 CPH2655 Omarchy USB probe' ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/aliases/serial0) == /soc@0/geniqup@8c0000/serial@898000 ]]
base=/opt/oneplus13-bluetooth
# Modules for the running kernel: a release's own folder when there is
# one (probe21 and later), else the package's own (probe20).
mods=$base; [[ -f $base/$(uname -r)/KERNELRELEASE ]] && mods=$base/$(uname -r)
[[ $(cat "$mods/KERNELRELEASE") == "$(uname -r)" ]]
(cd "$base" && sha256sum --quiet -c SHA256SUMS)
[[ $mods == "$base" ]] || (cd "$mods" && sha256sum --quiet -c SHA256SUMS)
[[ -x /usr/lib/bluetooth/bluetoothd && ! -d /sys/module/bluetooth ]]
busctl --system list >/dev/null
# Bluetooth shares Wi-Fi's rails. Wait for the verified Wi-Fi initialization
# to finish before taking independent regulator votes or enabling the UART.
for n in {1..90}; do
    [[ -d /sys/class/net/wlp1s0 && ! -e /var/lib/omarchy-mobile/oneplus13/wifi-starting ]] && break
    sleep 1
done
[[ -d /sys/class/net/wlp1s0 && ! -e /var/lib/omarchy-mobile/oneplus13/wifi-starting ]]
state=/var/lib/omarchy-mobile/oneplus13
mkdir -p "$state"
[[ ! -e $state/bluetooth-starting ]]
mkdir /run/oneplus13-bluetooth-started
touch "$state/bluetooth-starting"
sync -f "$state/bluetooth-starting"
link=/proc/1/root/lib/firmware/qca
target=/run/arch/opt/oneplus13-bluetooth/firmware/qca
if [[ -e $link || -L $link ]]; then
    [[ $(readlink "$link") == "$target" ]]
else
    ln -s "$target" "$link"
fi
# Images from native-persistent22 describe Bluetooth in the base tree; older
# ones need the runtime overlay, whose loader checks their exact phandles.
if [[ ! -e /sys/firmware/devicetree/base/soc@0/geniqup@8c0000/serial@898000/bluetooth/compatible ]]; then
    insmod "$mods/peach-bluetooth-probe-dt.ko" apply=1
fi
for module in kpp ecc ecdh_generic; do
    [[ -d /sys/module/$module ]] || insmod "$mods/$module.ko"
done
# All Bluetooth modules below are built together with LE-enabled headers.
for module in uhid bluetooth btbcm btqca rfcomm bnep hidp; do
    args=()
    if [[ $module == bluetooth ]] && modinfo -p "$mods/$module.ko" | grep -q '^suspend_keep_wake_le:'; then
        args+=(suspend_keep_wake_le=1)
    fi
    insmod "$mods/$module.ko" "${args[@]}"
done
insmod "$mods/hci_uart.ko" peach_version_probe=1 peach_firmware_probe=1 peach_radio_probe=1 peach_highspeed_probe=1 peach_peri_patch=1
python3 /usr/local/lib/omarchy-mobile/oneplus13/configure-bluetooth.py
nohup /usr/lib/bluetooth/bluetoothd --nodetach >/run/oneplus13-bluetoothd.log 2>&1 </dev/null &
echo $! >/run/oneplus13-bluetoothd.pid
for n in {1..30}; do
    if busctl get-property org.bluez /org/bluez/hci0 org.bluez.Adapter1 Powered 2>/dev/null | grep -qx 'b true'; then
        busctl set-property org.bluez /org/bluez/hci0 org.bluez.Adapter1 Alias s 'Omarchy OnePlus 13'
        # Asleep, the scan for wake devices (a phone key's car; none listed,
        # no scan) listens 30 ms every 300 ms, as Android's low-power scan:
        # the kernel's 11.25 ms every 1.28 s missed a device advertising
        # every 1.28 s, and this costs nothing measurable (docs/bluetooth.md).
        timeout 5 btmgmt set-sysconfig -v 000f:2:e001 0010:2:3000 >/dev/null 2>&1 || true
        rm "$state/bluetooth-starting"
        sync -f "$state"
        echo 'Native Bluetooth ready; factory address retrieval and accessory validation remain pending.'
        exit 0
    fi
    sleep 1
done
echo 'Bluetooth startup incomplete; retaining failure marker for recovery.' >&2
exit 1
