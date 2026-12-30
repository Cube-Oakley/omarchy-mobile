#!/bin/bash
# soccp-watch.sh SLEEPS SECONDS [airplane] (on the phone, as root, detached):
# does the SoCCP stay parked through DDR sleeps, and does asking for D3 again
# park it? A ddr-sleep-on boot. Wi-Fi unbound, the tunnel down, USB unbound
# (the cable in), the modem as it is (or in low power). Before each sleep:
# the SoCCP's state; not D3, ask for D3 again; still not D3, the floor holds
# for that sleep. After each: the state, CXSD and DDR LPM. Reboot after.
set -u
sleeps=${1:-12} secs=${2:-30} modem=${3:-on}
Q=/proc/1/root/sys/kernel/debug/qcom_stats
S=/sys/module/soccp_ctl/parameters/state
D3=/sys/module/pci_d3_root/parameters/allow
floor_ko=/opt/oneplus13-audio/root/lib/modules/$(uname -r)/extra/icc-hold.ko
log=/var/log/oneplus13/soccp-watch-$(date +%m%d-%H%M%S).log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
stat() { grep -o "$2: [0-9]*" $Q/$1 | tr -dc 0-9; }
floor() {
    if [[ $1 == hold ]]; then echo 0 >$D3; [[ -e /sys/module/icc_hold ]] || insmod $floor_ko dev=1c00000.pcie path=pcie-mem avg=1 peak=1
    else [[ -e /sys/module/icc_hold ]] && rmmod icc_hold; echo 1 >$D3; fi
}
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh
say "start: $sleeps x $secs s, modem $modem; soccp $(cat $S), floor $(lsmod | grep -c ^icc_hold), d3 $(cat $D3)"
/usr/local/lib/omarchy-mobile/omarchy-mobile-vpn tunnel down >/dev/null 2>&1
for s in /sys/class/ieee80211/*/rfkill*/soft; do echo 1 >"$s"; done; sleep 2
echo 0000:01:00.0 >/sys/bus/pci/drivers/ath12k_wifi7_pci/unbind; sleep 2
if [[ $modem == airplane ]]; then
    nmcli radio wwan off; sleep 3; mmcli -m any --set-power-state-low >/dev/null 2>&1
fi
say "wifi bound $(ls /sys/bus/pci/drivers/ath12k_wifi7_pci/ | grep -c 0000:), modem $(mmcli -m any 2>/dev/null | grep 'power state' | tr -s ' ')"
"${as_user[@]}" "$session_home/.local/bin/omarchy-mobile-display" off >/dev/null 2>&1
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind; sleep 5
for w in /sys/bus/pci/devices/*/power/wakeup; do echo disabled >"$w"; done
echo deep >/sys/power/mem_sleep
for i in $(seq 1 "$sleeps"); do
    st=$(cat $S) note=
    if [[ $st != 0x8 ]]; then
        echo 0 >$S 2>/dev/null; st2=$(cat $S); note=" asked D3 -> $st2"; st=$st2
    fi
    if [[ $st == 0x8 ]]; then floor release; mode=ddr; else floor hold; mode=floor; fi
    x0=$(stat cxsd Count) xd0=$(stat cxsd 'Accumulated Duration')
    echo 0 >/sys/class/rtc/rtc0/wakealarm; echo "+$secs" >/sys/class/rtc/rtc0/wakealarm
    say "sleep $i: soccp $(cat $S)$note, $mode"
    t0=$(date +%s); echo mem >/sys/power/state; rc=$?; t1=$(date +%s)
    x1=$(stat cxsd Count) xd1=$(stat cxsd 'Accumulated Duration')
    say "  back rc=$rc after $((t1 - t0)) s, irq '$(cat /sys/power/pm_wakeup_irq 2>/dev/null)', soccp $(cat $S), cxsd +$((x1 - x0)) for $(( (xd1 - xd0) / 19200 )) ms"
    sleep 1
done
floor hold
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind; sleep 8
ip link set usb0 up 2>/dev/null
ip addr show usb0 2>/dev/null | grep -q 10.77.13.1 || ip addr add 10.77.13.1/30 dev usb0 2>/dev/null
nmcli radio wwan on
say "items: $(cat /sys/module/soccp_ctl/parameters/items 2>&1 | tr '\n' ' ' | cut -c1-300)"
say "done (reboot to restore)"
