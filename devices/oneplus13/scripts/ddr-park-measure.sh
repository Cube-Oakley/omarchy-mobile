#!/bin/bash
# ddr-park-measure.sh MINUTES [park|unbind] [on|airplane] [check|ignore] (on the phone, as root,
# detached: setsid nohup ... &): everyday sleep in a ddr-sleep-on boot (GCC
# synced; the adapter's gate releases the floor for each sleep while the
# chip is parked), the Wi-Fi chip parked as the adapter parks it after 15
# minutes dark ('idle') or unbound (unbind), measured with the cable in.
# Mobile data, Bluetooth, the car key and the sensors stay as they are. USB
# is unbound (its domains then go off and CX can collapse; no SSH
# meanwhile) and the charger input is stopped (it stays stopped until a
# restart: reboot after). The adapter sleeps until the time is up; the
# charge counter gives the average, qcom_stats the time CX and DDR spent
# down.
set -u
minutes=${1:-20} wifi=${2:-park} modem=${3:-on} soccp=${4:-check}
B=/sys/class/power_supply/qcom-battmgr-bat
U=/sys/class/power_supply/qcom-battmgr-usb
Q=/proc/1/root/sys/kernel/debug/qcom_stats
log=/var/log/oneplus13/ddr-park-$(date +%m%d-%H%M%S).log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
stat() { grep -o "$2: [0-9]*" $Q/$1 | tr -dc 0-9; }
lpm() { awk -F'[:\t]' '/LPM Stat Name:0xd4/ {gsub(/[^0-9]/,"",$4); gsub(/[^0-9]/,"",$6); print $4, $6}' $Q/ddr_stats; }
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh
say "start: $minutes min; floor $(lsmod | grep -c ^icc_hold), pci_d3_root $(lsmod | grep -c ^pci_d3_root), gcc synced $(cat /sys/bus/platform/devices/100000.clock-controller/state_synced), battery $(cat $B/capacity)%"
say "active: $(nmcli -t -f NAME connection show --active | tr '\n' ' ')"
for s in /sys/class/ieee80211/*/rfkill*/soft; do echo 1 >"$s"; done; sleep 2
if [[ $wifi == unbind ]]; then
    # WIFI unbind: no driver on the chip at all (the reset tests' nowifi).
    echo 0000:01:00.0 >/sys/bus/pci/drivers/ath12k_wifi7_pci/unbind; sleep 2
    say "unbound: $(ls /sys/bus/pci/drivers/ath12k_wifi7_pci/ | grep -c 0000:) bound"
else
    echo 1 >/sys/module/ath12k/parameters/peach_park; sleep 1
    echo "$(date +%s) idle" >/run/oneplus13-wifi-parked
fi
say "park $(cat /sys/module/ath12k/parameters/peach_park); bluetooth links $(bluetoothctl devices Connected | wc -l)"
if [[ $modem == airplane ]]; then
    nmcli radio wwan off; sleep 3; mmcli -m any --set-power-state-low >/dev/null 2>&1
    say "airplane: $(mmcli -m any 2>/dev/null | grep 'power state' | tr -s ' ')"
fi
# The tunnel down, as the shell's sleep policy takes it down before sleeping
# (its server's keepalives would wake the phone every 10 s).
/usr/local/lib/omarchy-mobile/omarchy-mobile-vpn tunnel down >/dev/null 2>&1
say "tunnel down: $(nmcli -t -f NAME connection show --active | tr '\n' ' ')"
# Android as on the battery: with the cable in it sees AC power, never
# dozes, and WhatsApp (no Google push) pings its server every 10 s.
droid() { timeout 15 lxc-attach -P /var/lib/waydroid/lxc -n waydroid --clear-env -- /system/bin/dumpsys "$@" </dev/null >/dev/null 2>&1; }
droid battery unplug; droid deviceidle force-idle light
say "android: $(timeout 15 lxc-attach -P /var/lib/waydroid/lxc -n waydroid --clear-env -- /system/bin/dumpsys deviceidle </dev/null 2>/dev/null | grep -oE 'mLightState=[A-Z_]+|mState=[A-Z_]+' | tr '\n' ' ')"
limit=$(cat $U/input_current_limit)
echo 0 >$U/input_current_limit || { say "input could not be stopped"; exit 1; }
"${as_user[@]}" "$session_home/.local/bin/omarchy-mobile-display" off >/dev/null 2>&1
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind; sleep 10
say "input stopped, USB unbound: battery current $(cat $B/current_now) uA (positive: discharging)"
c0=$(cat $B/charge_counter) t0=$(date +%s) n=0 alarms=0 slept=0
x0=$(stat cxsd Count) xd0=$(stat cxsd 'Accumulated Duration') a0=$(stat aosd Count)
read l0 ld0 <<<"$(lpm)"
while (( (left = minutes * 60 - ($(date +%s) - t0)) > 5 )); do
    out=$(env HOME=/root XDG_RUNTIME_DIR="$session_runtime" OP13_SUSPEND_ALLOW_CHARGING=1 OP13_DDR_IGNORE_SOCCP=$([[ $soccp == ignore ]] && echo 1 || echo 0) \
        python3 /usr/local/lib/omarchy-mobile/oneplus13/suspend.py --keep-dark --wake-after "$left" 2>&1)
    n=$((n + 1))
    [[ $out == *'"woke": "alarm"'* ]] && alarms=$((alarms + 1))
    s=$(sed -n 's/.*"slept": \([0-9.]*\).*/\1/p' <<<"$out"); slept=$(python3 -c "print(round($slept + ${s:-0}, 1))")
    say "sleep $n: $(cut -c1-160 <<<"$out")"
    sleep 1
done
c1=$(cat $B/charge_counter) t1=$(date +%s)
x1=$(stat cxsd Count) xd1=$(stat cxsd 'Accumulated Duration') a1=$(stat aosd Count)
read l1 ld1 <<<"$(lpm)"
say "end: counter $c0 -> $c1 uAh in $((t1 - t0)) s ($slept s asleep, $n sleeps, $alarms on the alarm): $(( (c0 - c1) * 3600 / (t1 - t0) / 1000 )) mA average"
say "pcie L2 entry timeouts: $(dmesg | grep -c 'Timeout waiting for L2 entry'); modem $(cat /sys/class/remoteproc/remoteproc1/state 2>/dev/null)"
say "cxsd +$((x1 - x0)) for $(( (xd1 - xd0) / 19200000 )) s, ddr lpm +$((l1 - l0)) for $(( (ld1 - ld0) / 19200000 )) s, aosd +$((a1 - a0))"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind; sleep 8
ip link set usb0 up 2>/dev/null
ip addr show usb0 2>/dev/null | grep -q 10.77.13.1 || ip addr add 10.77.13.1/30 dev usb0 2>/dev/null
echo "$limit" >$U/input_current_limit
droid deviceidle unforce; droid battery reset
[[ $modem == airplane ]] && nmcli radio wwan on
say "done (reboot to restore the charger input and the floor)"
