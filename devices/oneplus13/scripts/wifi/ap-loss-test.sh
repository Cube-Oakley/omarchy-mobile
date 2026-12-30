#!/bin/bash
# ap-loss-test.sh SSID MINUTES (on the phone, as root, detached): the network
# vanishing while the firmware sleeps in WoW. A test access
# point (the laptop's, switched off and on about every minute by its own
# loop) is the only network the phone may join for MINUTES: the home
# profiles' autoconnect is off meanwhile (restored on exit). Each cycle waits
# up to 10 s awake for the network when off it, then sleeps 8 s through the
# adapter. A firmware crash (peach_fw_dead) is counted and the reload waited
# for. USB is unbound as if unplugged.
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
set -u
ssid=$1 minutes=${2:-20}
R=$session_runtime
log=/var/log/oneplus13/ap-loss-$(date +%m%d-%H%M%S).log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
dead() { cat /sys/module/ath12k/parameters/peach_fw_dead 2>/dev/null; }
wifi() { nmcli -t -f DEVICE,STATE dev | awk -F: '$1 == "wlp1s0" {print $2}'; }
paused=$(nmcli -t -f NAME,TYPE,AUTOCONNECT con show | awk -F: -v s="$ssid" \
    '$2 == "802-11-wireless" && $3 == "yes" && $1 != s {print $1}')
restore() {
    while IFS= read -r c; do
        [[ -n $c ]] && nmcli con modify "$c" connection.autoconnect yes
    done <<<"$paused"
    echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind 2>/dev/null
    sleep 2
    ip addr add 10.77.13.1/30 dev usb0 2>/dev/null; ip link set usb0 up 2>/dev/null
    say "restored autoconnect: $(tr '\n' ' ' <<<"$paused")"
}
trap restore EXIT
while IFS= read -r c; do
    [[ -n $c ]] && nmcli con modify "$c" connection.autoconnect no
done <<<"$paused"
nmcli con up "$ssid" >/dev/null 2>&1
say "start: $minutes min on $ssid; wifi=$(wifi) dead=$(dead); paused: $(tr '\n' ' ' <<<"$paused")"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 3
end=$(( $(date +%s) + minutes * 60 )) n=0 crashes=0 lost=0 was=
while (( $(date +%s) < end )); do
    for i in {1..10}; do [[ $(wifi) == connected ]] && break; sleep 1; done
    before=$(wifi)
    r=$(OP13_SUSPEND_ALLOW_CHARGING=1 XDG_RUNTIME_DIR=$R \
        python3 /usr/local/lib/omarchy-mobile/oneplus13/suspend.py --keep-dark --wake-after 8 2>&1)
    n=$((n + 1)) after=$(wifi)
    [[ $before == connected && $after != connected ]] && lost=$((lost + 1))
    say "$n: $before -> $after $(sed -E 's/, "(irq|source|push_keepalives|push)": [^,}]*//g' <<<"$r") dead=$(dead)"
    if [[ $(dead) == [12] || $r == *'"wifi"'* ]]; then
        crashes=$((crashes + 1))
        say "FIRMWARE CRASH in cycle $n; waiting for the reload"
        for i in $(seq 120); do flock -n /run/oneplus13-wifi-recover.lock true && break; sleep 1; done
        say "  reload: $(tail -1 /var/log/oneplus13/wifi-recover.log)"
    fi
done
say "cycles $n, network lost across a sleep $lost times, firmware crashes $crashes"
say "scan-in-progress resumes this boot: $(dmesg | grep -c 'resume with hardware scan still in progress')"
