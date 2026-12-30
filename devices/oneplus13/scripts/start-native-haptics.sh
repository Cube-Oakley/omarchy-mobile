#!/bin/bash
# Optional vibration motor (PMIH0108 haptics, FF_RUMBLE); run in the Arch root.
set -euo pipefail
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == 'OnePlus 13 CPH2655 Omarchy USB probe' ]]
base=/opt/oneplus13-haptics
# Modules for the running kernel: a release's own folder when there is
# one (probe21 and later), else the package's own (probe20).
mods=$base; [[ -f $base/$(uname -r)/KERNELRELEASE ]] && mods=$base/$(uname -r)
[[ $(cat "$mods/KERNELRELEASE") == "$(uname -r)" ]]
(cd "$base" && sha256sum --quiet -c SHA256SUMS)
[[ $mods == "$base" ]] || (cd "$mods" && sha256sum --quiet -c SHA256SUMS)
[[ -d /sys/module/ff_memless ]] || insmod "$mods/ff-memless.ko"
[[ -d /sys/module/oneplus13_haptics ]] || insmod "$mods/oneplus13-haptics.ko"
grep -qx 'N: Name="pmih0108-haptics"' /proc/bus/input/devices
echo 'Native vibration motor ready'
