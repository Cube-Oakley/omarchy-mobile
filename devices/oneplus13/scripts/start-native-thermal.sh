#!/bin/bash
# Thermal: the PMK8550 ADC (board thermistors, skin among them) from the
# verified /opt/oneplus13-thermal package, then the skin guard
# (adapter/thermal), restarted 10 s after any exit. Run in the Arch root.
# Without the package or a matching kernel the guard runs on battery
# temperature alone.
set -u
base=/opt/oneplus13-thermal
lib=/usr/local/lib/omarchy-mobile/oneplus13
# Modules for the running kernel: a release's own folder when there is
# one (probe21 and later), else the package's own (probe20).
mods=$base; [[ -f $base/$(uname -r)/KERNELRELEASE ]] && mods=$base/$(uname -r)
if [[ -f $mods/SHA256SUMS && $(cat "$mods/KERNELRELEASE" 2>/dev/null) == "$(uname -r)" ]] &&
   (cd "$mods" && sha256sum --quiet -c SHA256SUMS); then
    # PMIH0108 (SID 7) thermistors are ADC5 Gen4 (kernel/thermal/0001); the
    # parameter covers boot trees without the channels' qcom,adc5-gen4.
    for module in qcom-vadc-common qcom-spmi-adc5-gen3; do
        args=()
        [[ $module == qcom-spmi-adc5-gen3 ]] && args=(gen4_sids=0x80)
        [[ -d /sys/module/${module//-/_} ]] || insmod "$mods/$module.ko" "${args[@]}" ||
            echo "$module did not load" >&2
    done
    for i in {1..20}; do
        grep -qx pm8550_skin_therm /sys/bus/iio/devices/iio:device*/in_temp*_label 2>/dev/null && break
        sleep 0.5
    done
    grep -qx pm8550_skin_therm /sys/bus/iio/devices/iio:device*/in_temp*_label 2>/dev/null &&
        echo 'Board thermistors ready' || echo 'No skin thermistor; using battery temperature' >&2
else
    echo 'Thermal package missing or for another kernel; using battery temperature' >&2
fi
# USB connector overheat guard (stock's usbtemp v2): it stops the charger
# input by writing 0 to the battery manager's USB input current limit
# (kernel/power/0002). The boot image's initramfs loads an older
# qcom_battmgr without that, so swap in the audio package's verified one.
usb=/sys/class/power_supply/qcom-battmgr-usb/input_current_limit
audio=/opt/oneplus13-audio
battmgr=lib/modules/$(uname -r)/kernel/drivers/power/supply/qcom_battmgr.ko
if [[ -e $usb && ! $(stat -c %a "$usb") =~ ^6 ]] &&
   (cd "$audio" && grep -F "  ./root/$battmgr" SHA256SUMS | sha256sum --quiet -c -); then
    rmmod qcom_battmgr && insmod "$audio/root/$battmgr" &&
        echo 'Battery manager reloaded with a writable USB input limit' ||
        echo 'Battery manager reload failed' >&2
    sleep 2
fi
if grep -qx pmih010x_usb_therm /sys/bus/iio/devices/iio:device*/in_temp*_label 2>/dev/null; then
    (while :; do
        python3 -u "$lib/thermal/oneplus13-usbtemp-guard.py"
        sleep 10
    done) >>/run/oneplus13-usbtemp-guard.log 2>&1 </dev/null &
else
    echo 'No USB connector thermistor; usbtemp guard not started' >&2
fi
while :; do
    python3 -u "$lib/thermal/oneplus13-skin-guard.py"
    sleep 10
done
