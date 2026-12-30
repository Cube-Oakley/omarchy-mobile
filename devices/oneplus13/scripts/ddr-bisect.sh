#!/bin/bash
# ddr-bisect.sh PART...: the quiet DDR-sleep test (Wi-Fi, mobile data and the
# VPN off; floor off, pci-d3-root, USB unbound; sleeps of 20 and 60 s) with
# more parts stopped: modem, sensors (iio-sensor-proxy, the motion and step
# services), cdsp;
# or held: xo (bi_tcxo on), aosd (AOP told not to enter AOSD), mx (MX floor).
# A ddr-sleep-on boot (SoCCP parked). Reboot after: a stopped modem is not
# started again in place (that resets the SoC).
log=/var/log/oneplus13/ddr-bisect-$(date +%m%d-%H%M%S).log
Q=/proc/1/root/sys/kernel/debug/qcom_stats
dev=/root/op13-dev
floor=/opt/oneplus13-audio/root/lib/modules/$(uname -r)/extra/icc-hold.ko
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
subs() { for s in adsp modem cdsp; do grep -o 'Count: [0-9]*' $Q/$s | tr -dc 0-9; echo -n ' '; done; }
deep() { for s in cxsd aosd; do grep -o 'Count: [0-9]*' $Q/$s | tr -dc 0-9; echo -n ' '; done; }
lpm() { awk -F'[:\t]' '/LPM Stat Name:0xd4/ {gsub(/[^0-9]/,"",$4); gsub(/[^0-9]/,"",$6); print $4, $6}' $Q/ddr_stats; }
rproc() { for r in /sys/class/remoteproc/remoteproc*; do [ "$(cat $r/name 2>/dev/null)" = "$1" ] && echo $r; done; }
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh
say "start: stopping $*; soccp $($dev/rd32 0x1fda000 | cut -d' ' -f3)"
/usr/local/lib/omarchy-mobile/omarchy-mobile-vpn tunnel down >/dev/null 2>&1
nmcli connection down Mobile >/dev/null 2>&1
nmcli radio wifi off
for part in "$@"; do
    case $part in
        modem) r=$(rproc modem); [ -n "$r" ] && echo stop >"$r/state"; say "modem: $(cat $r/state 2>/dev/null)" ;;
        cdsp) r=$(rproc cdsp); [ -n "$r" ] && echo stop >"$r/state"; say "cdsp: $(cat $r/state 2>/dev/null)" ;;
        sensors) pkill -f '^python3 /usr/local/lib/omarchy-mobile/oneplus13/oneplus13-motion.py'
                 pkill -f '^python3 /usr/local/lib/omarchy-mobile/oneplus13/oneplus13-steps.py'
                 pkill -x iio-sensor-prox; pkill -x iio-sensor-proxy
                 for d in $(pgrep -f start-native-sensors); do kill -STOP $d; done
                 sleep 2; say "sensors: $(pgrep -c -f 'iio-sensor|op13-motion|op13-pedometer') left" ;;
        xo) insmod /root/op13-dev/clk-off.ko hold=1 clocks=sm8750-rpmh-clk,0; say "xo: $(dmesg | grep clk-off | tail -1)" ;;
        aosd) insmod /root/op13-dev/aoss-msg.ko; say "aosd: $(dmesg | grep aoss-msg | tail -1)" ;;
        gdsc) insmod /root/op13-dev/gdsc-off.ko; say "gdsc: $(dmesg | grep gdsc-off | tail -2 | tr '\n' ' ')" ;;
        nowifi) echo 0000:01:00.0 > /sys/bus/pci/drivers/ath12k_wifi7_pci/unbind; sleep 2; say "nowifi: $(ls /sys/bus/pci/drivers/ath12k_wifi7_pci/ | grep -c 0000:)" ;;
        park) for s in /sys/class/ieee80211/*/rfkill*/soft; do echo 1 >"$s"; done; sleep 2
              echo 1 >/sys/module/ath12k/parameters/peach_park; sleep 1
              say "park: $(cat /sys/module/ath12k/parameters/peach_park), bound $(ls /sys/bus/pci/drivers/ath12k_wifi7_pci/ | grep -c 0000:)" ;;
        airplane) nmcli radio wwan off; sleep 3; mmcli -m any --set-power-state-low >/dev/null 2>&1; say "airplane: $(mmcli -m any 2>/dev/null | grep 'power state' | tr -s ' ')" ;;
        nocharge) echo 0 > /sys/class/power_supply/qcom-battmgr-usb/input_current_limit; sleep 2
                  say "nocharge: input $(cat /sys/class/power_supply/qcom-battmgr-usb/input_current_limit), battery current $(cat /sys/class/power_supply/qcom-battmgr-bat/current_now)" ;;
        unplug) keepusb=1 ;;
        gccsync) f=/sys/bus/platform/devices/100000.clock-controller/state_synced
                 [ "$(cat $f)" = 1 ] || printf 1 > $f
                 say "gccsync: state_synced $(cat $f)" ;;
        snap) insmod /root/op13-dev/genpd-snap.ko; say "snap: $(dmesg | grep genpd-snap | tail -1)" ;;
        mx) insmod /root/op13-dev/arc-floor-21.ko res=mx.lvl hlvl=3; say "mx: $(dmesg | grep arc-floor | tail -1)" ;;
    esac
done
insmod $dev/resume-trace-107.ko 2>/dev/null; insmod $dev/pci-d3-root-107.ko 2>/dev/null
rmmod icc_hold 2>/dev/null; say "floor $(lsmod | grep -c ^icc_hold)"
"${as_user[@]}" "$session_home/.local/bin/omarchy-mobile-display" off >/dev/null 2>&1; sleep 4
for w in /sys/bus/pci/devices/*/power/wakeup; do echo disabled >"$w"; done
if [ -n "$keepusb" ]; then
    # USB stays bound (unbound, its power domains stay on with no device and
    # hold CX up, October 23): the cable comes out instead.
    say "waiting for the cable to come out"
    for i in $(seq 1 300); do [ "$(cat /sys/class/power_supply/qcom-battmgr-usb/online)" = 0 ] && break; sleep 1; done
    say "cable out after ${i}s (online $(cat /sys/class/power_supply/qcom-battmgr-usb/online))"; sleep 5
else
    echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind; sleep 5
fi
echo deep >/sys/power/mem_sleep
# The power domains still on just before sleeping (each on holds CX up),
# and the clocks enabled that a domain or the rail needs.
G=/proc/1/root/sys/kernel/debug/pm_genpd/pm_genpd_summary
say "domains on: $(awk '$2 ~ /^on/ {print $1}' $G | tr '\n' ' ')"
for secs in 20 60 120; do
    read c0 d0 <<<"$(lpm)"; read x0 a0 <<<"$(deep)"; read s0 m0 k0 <<<"$(subs)"
    say "sleeping $secs s"
    echo 0 >/sys/class/rtc/rtc0/wakealarm; echo "+$secs" >/sys/class/rtc/rtc0/wakealarm
    t0=$(date +%s); echo mem >/sys/power/state; rc=$?; t1=$(date +%s)
    read c1 d1 <<<"$(lpm)"; read x1 a1 <<<"$(deep)"; read s1 m1 k1 <<<"$(subs)"
    n=$((c1 - c0)); ms=$(( (d1 - d0) / 19200 ))
    say "  pcie: $(dmesg | tail -40 | grep -iE 'pcie|ath12k|link' | tail -3 | cut -c1-110 | tr '\n' '|')"
    say "  back rc=$rc after $((t1 - t0)) s, wake irq '$(cat /sys/power/pm_wakeup_irq 2>/dev/null)', lpm +$n, ${ms} ms low power, cxsd +$((x1 - x0)), aosd +$((a1 - a0)); sleeps adsp +$((s1 - s0)) modem +$((m1 - m0)) cdsp +$((k1 - k0))"
done
dmesg | grep "genpd-snap:" | tail -24 | cut -c1-120 >>"$log"
insmod $floor dev=1c00000.pcie path=pcie-mem avg=1 peak=1 && say "floor back"
[ -n "$keepusb" ] || { echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind; sleep 5; }
ip link set usb0 up 2>/dev/null; ip addr show usb0 2>/dev/null | grep -q 10.77.13.1 || ip addr add 10.77.13.1/30 dev usb0 2>/dev/null
nmcli radio wifi on; nmcli radio wwan on
say "done (reboot to restore)"
