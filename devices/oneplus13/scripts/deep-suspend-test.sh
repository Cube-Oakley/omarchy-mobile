#!/bin/bash
# (scripts/deep-suspend-test.sh: staged to /root/op13-dev/deep-test.sh on the phone; NOUNBIND=1 keeps USB bound with its wake-up disabled, KEEPBT=1 leaves Bluetooth on, NOPCIE=1 powers the Wi-Fi endpoint off, PCIWAKE=1 leaves PCI wakeup on for WoWLAN, MEMSLEEP=s2idle suspends to idle instead of PSCI system suspend)
# deep-test.sh LABEL SECONDS [SPM_LVL]: one suspend to RAM with USB unbound (as
# if unplugged), Wi-Fi unloaded, Bluetooth blocked; logs to disk before and
# after, then rebinds USB (or reboots if it does not come back).
label=$1 secs=${2:-30} spm=${3:-}
log=/var/log/oneplus13/deep-test-$label.log
Q=/proc/1/root/sys/kernel/debug/qcom_stats
G=/proc/1/root/sys/kernel/debug/pm_genpd/pm_genpd_summary
counts() { for x in apss cxsd aosd ddr; do printf '%s=%s/%s ' $x "$(sed -n 1p $Q/$x | awk '{print $2}')" "$(sed -n 4p $Q/$x | awk '{print $3}')"; done; }
say() { echo "$(date -u +%T) $*" >>"$log"; sync -f "$log"; }
export XDG_RUNTIME_DIR=/run/user/0
: >"$log"
[ "${KEEPBT:-}" = 1 ] || rfkill block bluetooth
if [ "${KEEPWIFI:-}" != 1 ]; then
    nmcli con down "$(nmcli -t -f NAME,DEVICE con show --active | awk -F: '$2 ~ /^wl/ {print $1}')" >/dev/null 2>&1
    sleep 1; rmmod ath12k_wifi7 2>/dev/null
    if [ "${NOPCIE:-}" = 1 ]; then    # power the endpoint off so the link is down (Wi-Fi needs a reboot after)
        echo 1 >/sys/bus/pci/devices/0000:01:00.0/remove; sleep 1
        echo '1c00000.pcie:pcie@0:wifi@0' >/sys/bus/platform/drivers/pci-pwrctrl-pwrseq/unbind; sleep 2
        say "pcie endpoint removed and powered off: $(ls /sys/bus/pci/devices | tr '\n' ' ')"
    fi
fi
[ "${PCIWAKE:-}" = 1 ] || for w in /sys/bus/pci/devices/*/power/wakeup; do echo disabled >"$w"; done
[ -n "$spm" ] && echo "$spm" >/sys/bus/platform/devices/1d84000.ufs/spm_lvl
say "prep: wifi=$(lsmod | grep -c '^ath12k_wifi7') $(nmcli -t -f DEVICE,STATE dev 2>/dev/null | grep '^wl' | tr '\n' ' ')spm_lvl=$(cat /sys/bus/platform/devices/1d84000.ufs/spm_lvl)"
/root/.local/bin/omarchy-mobile-display off >/dev/null 2>&1; sleep 4
if [ "${PLUGGED:-}" = 1 ]; then
    say "usb left as it is (plugged control); domains on: $(awk '$2 ~ /^on/ {printf "%s:%s ", $1, $3}' $G)"
elif [ "${NOUNBIND:-}" = 1 ]; then
    for w in $(find /sys/devices/platform/soc@0/a600000.usb -name wakeup -path "*power*"); do echo disabled >"$w"; done
    sleep 2
    say "usb bound, wakeup disabled; domains on: $(awk '$2 ~ /^on/ {printf "%s:%s ", $1, $3}' $G)"
else
    echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
    sleep 5
    say "usb unbound; domains on: $(awk '$2 ~ /^on/ {printf "%s:%s ", $1, $3}' $G)"
fi
say "before $(counts)"
if [ "${NOSUSPEND:-}" = 1 ]; then
    for i in 1 2 3 4 5 6; do sleep 10; say "awake ${i}0 s after unbind $(counts)"; done
    rc=skipped
else
echo 0 >/sys/class/rtc/rtc0/wakealarm; echo "+$secs" >/sys/class/rtc/rtc0/wakealarm
[ "${WIFIOFF:-}" = 1 ] && { rfkill block wlan; sleep 2; say "wlan blocked: $(rfkill list wlan | grep Soft)"; }
echo "${MEMSLEEP:-deep}" >/sys/power/mem_sleep
[ -n "${PMTEST:-}" ] && echo "$PMTEST" >/sys/power/pm_test
echo mem >/sys/power/state; rc=$?
[ -n "${PMTEST:-}" ] && echo none >/sys/power/pm_test
fi
say "resumed rc=$rc wake_irq=$(cat /sys/power/pm_wakeup_irq 2>/dev/null) $(counts)"
say "ddr lpm: $(awk -F'[:\t]' '/LPM/ {printf "%s=%s ", $2, $4}' $Q/ddr_stats)"
dmesg | grep -iE "error|fail|timeout|PM: " | grep -v "calling\|returned 0" | tail -15 >>"$log"; sync -f "$log"
[ "${NOUNBIND:-}${PLUGGED:-}" = 1 ] || { echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind; sleep 5; ip link set usb0 up; ip addr add 10.77.13.1/30 dev usb0; }
say "usb rebound"
if [ "${WIFIOFF:-}" = 1 ]; then
    rfkill unblock wlan
    n=0; until nmcli -t -f DEVICE,STATE dev 2>/dev/null | grep -q "^wl.*:connected" || [ $n -ge 30 ]; do sleep 2; n=$((n+1)); done
    say "wifi after $((n * 2)) s: $(nmcli -t -f DEVICE,STATE dev | grep '^wl') ping=$(ping -c 2 -W 2 -I wlp1s0 1.1.1.1 >/dev/null 2>&1 && echo ok || echo fail)"
fi
[ "${KEEPBT:-}" = 1 ] || rfkill unblock bluetooth
sleep 90
[ "$(cat /sys/class/udc/a600000.usb/state 2>/dev/null)" = configured ] || { say "usb not back; rebooting"; bash /usr/local/lib/omarchy-mobile/oneplus13/native-reboot.sh 2>/dev/null || reboot -f; }
