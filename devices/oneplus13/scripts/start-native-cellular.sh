#!/bin/bash
# Cellular after the modem runs: the SIM's provisioning session, ModemManager
# and the IMS DCM server, then stays as that server.
#
# - The firmware opens no USIM provisioning session by itself (nor after a
#   SIM is hot-inserted), and ModemManager then fails with "sim-missing".
#   Open it for the card's USIM application (read from the card status) and
#   restart ModemManager if it already gave up.
# - The modem's IMS stack asks the AP for its IMS PDN through QMI IMS DCM
#   (service 0x302): phone-qmi.py ims-dcm (from devices/oneplus7pro/scripts,
#   installed beside this script) serves it, and IMS registers with SMS and
#   voice (docs/cellular.md).
# - The data APN and MMS settings follow the SIM's carrier.
set -uo pipefail
base=/usr/local/lib/omarchy-mobile/oneplus13
qmi() { timeout 15 qmicli -p -d qrtr://0 "$@" 2>/dev/null; }
for n in {1..60}; do qmi --uim-get-card-status >/dev/null && break; sleep 2; done
status=$(qmi --uim-get-card-status)
if grep -q "Primary GW:   session doesn't exist" <<<"$status"; then
    aid=$(awk '/Application type:  .usim/{u=1} u && /Application ID:/{getline; gsub(/[ \t]/,""); print; exit}' <<<"$status")
    if [[ -n $aid ]] && qmi --uim-change-provisioning-session="session-type=primary-gw-provisioning,activate=yes,slot=1,aid=$aid" >/dev/null; then
        echo 'USIM provisioning session opened'
        if mmcli -L 2>/dev/null | grep -q Modem/ &&
           mmcli -m any 2>/dev/null | grep -q 'failed reason: .*sim-missing'; then
            pkill -x ModemManager && echo 'ModemManager restarted (it had found no SIM)'
            sleep 2
            mmcli -L >/dev/null 2>&1	# D-Bus activation starts it again
        fi
    else
        echo 'No USIM to provision'
    fi
fi
# The SIM's carrier settings (APN, MMS) once ModemManager has read it: a SIM
# from another carrier works after a restart (cellular-carrier.py).
[[ -f $base/cellular-carrier.py ]] && python3 "$base/cellular-carrier.py" &
exec python3 "$base/phone-qmi.py" ims-dcm
