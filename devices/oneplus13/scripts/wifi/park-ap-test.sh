#!/bin/bash
# park-ap-test.sh SSID (on the phone, as root, detached): leaving a network
# and coming back, with a test access point (the laptop's) as the only one
# the phone may join: it is switched off 60 s after the start and on again
# 330 s after it (the laptop's own timer). Expected: WoWLAN sleeps while
# connected; the chip parked about two minutes after the network is gone,
# parked wakes as quick; a due look with the network still off parks again
# after its scan; a due look with it back joins, WoWLAN sleeps after that.
# The home profiles' autoconnect is off meanwhile (restored on exit). USB is
# unbound as if unplugged.
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
set -u
ssid=$1
R=$session_runtime
B=/usr/local/lib/omarchy-mobile/oneplus13
log=/var/log/oneplus13/park-ap-$(date +%m%d-%H%M%S).log
say() { echo "$(date +%T) +$(( $(date +%s) - t0 ))s $*" >>"$log"; sync -f "$log"; }
nap() {
    OP13_SUSPEND_ALLOW_CHARGING=1 XDG_RUNTIME_DIR=$R python3 $B/suspend.py --keep-dark --wake-after 8 2>&1 |
        sed -E 's/, "(irq|source|push_keepalives|push)": [^,}]*//g'
}
st() { echo "park=$(cat /sys/module/ath12k/parameters/peach_park) wifi=$(nmcli -t -f DEVICE,STATE dev | awk -F: '$1 == "wlp1s0" {print $2}')"; }
paused=$(nmcli -t -f NAME,TYPE,AUTOCONNECT con show | awk -F: -v s="$ssid" '$2 == "802-11-wireless" && $3 == "yes" && $1 != s {print $1}')
autoconnect() { while IFS= read -r c; do [[ -n $c ]] && nmcli con modify "$c" connection.autoconnect "$1"; done <<<"$paused"; }
restore() {
    autoconnect yes
    [[ $(cat /sys/module/ath12k/parameters/peach_park) == Y ]] && python3 $B/suspend.py --wifi-back >/dev/null 2>&1
    echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind 2>/dev/null
    sleep 2
    ip addr add 10.77.13.1/30 dev usb0 2>/dev/null; ip link set usb0 up 2>/dev/null
    say "restored: $(st)"
}
trap restore EXIT
t0=$(date +%s)
autoconnect no
nmcli con up "$ssid" >/dev/null 2>&1
say "start: $(st); paused autoconnect: $(tr '\n' ' ' <<<"$paused")"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 3
until (( $(date +%s) - t0 > 280 )); do say "$(nap) $(st)"; sleep 1; done
echo $(( $(date +%s) - 1000 )) >/run/oneplus13-wifi-parked
say "look due, network still off"
say "$(nap) $(st)"
until (( $(date +%s) - t0 > 345 )); do say "$(nap) $(st)"; sleep 1; done
echo $(( $(date +%s) - 1000 )) >/run/oneplus13-wifi-parked
say "look due, network back"
for i in {1..6}; do say "$(nap) $(st)"; sleep 1; done
say "oopses: $(dmesg | grep -cE 'Oops|Unable to handle|BUG:'), firmware dead: $(cat /sys/module/ath12k/parameters/peach_fw_dead)"
say "done"
