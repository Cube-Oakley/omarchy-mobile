#!/bin/bash
# The alert slider (AK09970 on I2C hub 9) and the IR LED (ir-spi on SPI 5),
# when the boot tree describes them. Their modules live in the private module
# tree, which the kernel cannot autoload from.
set -euo pipefail
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == 'OnePlus 13 CPH2655 Omarchy USB probe' ]]
mp() { modprobe -d /opt/oneplus13-audio/root "$@"; }
dt=/sys/firmware/devicetree/base/soc@0
if [[ -e $dt/geniqup@9c0000/i2c@9a4000/magnetometer@10 ]]; then
    mp i2c-qcom-geni
    mp oneplus13-alert-slider && echo 'Alert slider ready'
fi
if [[ -e $dt/geniqup@9c0000/i2c@9a4000/magnetometer@f ]]; then
    mp i2c-qcom-geni
    mp oneplus13-cover && echo 'Magnetic accessory sensor ready (on demand)'
fi
if [[ -e /sys/firmware/devicetree/base/tof-power ]]; then
    mp i2c-qcom-geni
    mp oneplus13-tof-power && echo 'ToF diagnostic power ready (off)'
fi
if [[ -e $dt/geniqup@ac0000/spi@a94000/irled@0 ]]; then
    mp ir-spi && echo 'IR LED ready'
fi
# The rear torch (PM8550 flash block); the shell finds white:flash.
if [[ -e /sys/firmware/devicetree/base/soc@0/spmi@c400000 ]] && mp leds-qcom-flash; then
    ls -d /sys/class/leds/*:flash* >/dev/null 2>&1 && echo 'Torch ready'
fi
# NFC: the driver holds the controller in power-down; on only when the
# session chose it in Settings (nfc.json, read here as data).
if [[ -e /sys/firmware/devicetree/base/nfc-power ]] && mp oneplus13-nfc; then
    if grep -qs '"on": *true' /root/.local/state/omarchy-mobile/nfc.json; then
        echo 1 >/sys/module/oneplus13_nfc/parameters/nfc_ven
    fi
    echo "NFC power $(cat /sys/module/oneplus13_nfc/parameters/nfc_ven)"
fi
# NCI-equipped trees hand VEN to the transport driver. neard starts with the
# radio off; the existing Settings preference controls discovery.
if [[ -e $dt/geniqup@ac0000/i2c@a80000/nfc@28 ]]; then
    mp i2c-qcom-geni
    mp nxp-nci_i2c
    if [[ -x /opt/oneplus13-nfc/bin/neard ]]; then
        if ! pgrep -x neard >/dev/null; then
            /opt/oneplus13-nfc/bin/neard
        fi
        for ((i=0; i<30; i++)); do
            if /usr/local/lib/omarchy-mobile/oneplus13/nfc.py status >/dev/null 2>&1; then
                if grep -qs '"on": *true' /root/.local/state/omarchy-mobile/nfc.json; then
                    /usr/local/lib/omarchy-mobile/oneplus13/nfc.py on
                fi
                echo 'NFC NCI controller ready'
                break
            fi
            sleep .2
        done
    fi
fi
