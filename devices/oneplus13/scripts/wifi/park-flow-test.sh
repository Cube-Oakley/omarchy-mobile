#!/bin/bash
# park-flow-test.sh (on the phone, as root, detached): the off-network park
# through the suspend adapter's own path. The home network's autoconnect is
# paused and it is left, so the phone is off a network: after two minutes of
# sleeps the chip parks; the wakes that follow must be quick (no chip boot).
# Then --wifi-back (the screen lighting) unparks; the phone parks again; and
# with the home network allowed back, a due look (its time moved back) must
# join it, the sleeps after that on WoWLAN. Everything is put back on exit.
# USB is unbound as if unplugged.
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
set -u
R=$session_runtime
B=/usr/local/lib/omarchy-mobile/oneplus13
log=/var/log/oneplus13/park-flow-$(date +%m%d-%H%M%S).log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
nap() {
    OP13_SUSPEND_ALLOW_CHARGING=1 XDG_RUNTIME_DIR=$R python3 $B/suspend.py --keep-dark --wake-after "$1" 2>&1 |
        sed -E 's/, "(irq|source|push_keepalives|push)": [^,}]*//g'
}
st() { echo "park=$(cat /sys/module/ath12k/parameters/peach_park) wifi=$(nmcli -t -f DEVICE,STATE dev | awk -F: '$1 == "wlp1s0" {print $2}')"; }
paused=$(nmcli -t -f NAME,TYPE,AUTOCONNECT con show | awk -F: '$2 == "802-11-wireless" && $3 == "yes" {print $1}')
autoconnect() { while IFS= read -r c; do [[ -n $c ]] && nmcli con modify "$c" connection.autoconnect "$1"; done <<<"$paused"; }
restore() {
    autoconnect yes
    [[ $(cat /sys/module/ath12k/parameters/peach_park) == Y ]] && python3 $B/suspend.py --wifi-back >/dev/null 2>&1
    for s in /sys/class/ieee80211/*/rfkill*/soft; do echo 0 >"$s"; done
    echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind 2>/dev/null
    sleep 2
    ip addr add 10.77.13.1/30 dev usb0 2>/dev/null; ip link set usb0 up 2>/dev/null
    say "restored: $(st)"
}
trap restore EXIT
autoconnect no
nmcli device disconnect wlp1s0 >/dev/null 2>&1; nmcli device set wlp1s0 autoconnect yes >/dev/null 2>&1
say "start: off the network; $(st); paused autoconnect: $(tr '\n' ' ' <<<"$paused")"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 3
t0=$(date +%s) n=0
while (( $(date +%s) - t0 < 150 )) || [[ $(cat /sys/module/ath12k/parameters/peach_park) != Y ]]; do
    n=$((n + 1)); say "off $n: $(nap 8) $(st)"; sleep 1
    (( $(date +%s) - t0 > 300 )) && { say "no park in 300 s"; exit 1; }
done
for i in {1..10}; do n=$((n + 1)); say "parked $n: $(nap 8) $(st)"; sleep 1; done
s=$(date +%s%N); w=$(XDG_RUNTIME_DIR=$R python3 $B/suspend.py --wifi-back 2>&1)
say "wifi-back: $w in $(( ($(date +%s%N) - s) / 1000000 )) ms; $(st)"
for i in {1..20}; do [[ $(cat /sys/module/ath12k/parameters/peach_park) == Y ]] && break; n=$((n + 1)); say "again $n: $(nap 8) $(st)"; sleep 1; done
autoconnect yes
echo $(( $(date +%s) - 1000 )) >/run/oneplus13-wifi-parked
say "home network allowed again, look due"
for i in {1..5}; do n=$((n + 1)); say "look $n: $(nap 8) $(st)"; sleep 1; done
gw=$(ip -4 route show dev wlp1s0 | awk '/default/ {print $3; exit}')
say "gateway ${gw:-none}: $(ping -c1 -W2 -I wlp1s0 "$gw" 2>&1 | grep -o 'time=[0-9.]* ms' || echo no answer)"
say "oopses: $(dmesg | grep -cE 'Oops|Unable to handle|BUG:')"
say "done"
