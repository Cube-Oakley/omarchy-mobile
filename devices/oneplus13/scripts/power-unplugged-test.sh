#!/bin/bash
# Unplugged power measurement (the battery gauge is only trustworthy without
# USB power): waits for the cable to come out, then logs battery current and
# voltage every 2 s through phases, with SoC sleep
# statistics per phase (screen on, always-on display, screen off), and stops
# when the cable comes back. With `sync` as the second argument, a last phase
# syncs the rails (rpmhpd: loads its last three consumers, camcc,
# cambistmclkcc and videocc) and measures the dark screen again; only on an
# image with the rail votes (sm8750-oneplus13-power.dts). With `radios`, two
# more dark phases follow: Bluetooth off, then Wi-Fi off as well (rfkill,
# both restored at the end), to show what each keeps awake. With `suspend`,
# only the dark phase runs, then one suspend to RAM (PSCI system suspend;
# s2idle resets this SoC) for the phase length, woken by the RTC, with
# Wi-Fi and Bluetooth on (both suspend and resume since October 14); the battery
# gauge has no charge counter, so that phase reports the SoC sleep states'
# counts and times instead of current. `suspend-nowifi` unloads the Wi-Fi
# driver (and turns off PCIe wake-up) before that suspend.
# Samples go to /run and are copied to the result after every phase, so the
# logging itself does not keep UFS awake.
# Result: /var/log/oneplus13/power-unplugged-<time>.log
set -uo pipefail
export XDG_RUNTIME_DIR=/run/user/0 HOME=/root
P=/sys/class/power_supply
mountpoint -q /sys/kernel/debug || mount -t debugfs none /sys/kernel/debug
Q=/sys/kernel/debug/qcom_stats
[[ -d $Q ]] || Q=/proc/1/root/sys/kernel/debug/qcom_stats
display=/root/.local/bin/omarchy-mobile-display
result=/var/log/oneplus13/power-unplugged-$(date -u +%Y%m%dT%H%M%SZ).log
log=/run/power-unplugged.log
phase_s=${1:-120}
also=${2:-}
synced=/sys/devices/platform/soc@0/16500000.rsc/16500000.rsc:power-controller/state_synced

plugged() { [[ $(cat $P/qcom-battmgr-usb/online) == 1 ]]; }
stats() { for x in apss cxsd aosd ddr; do printf '%s=%s ' "$x" "$(sed -n 4p "$Q/$x" | awk '{print $3}')"; done; }
counts() { for x in cxsd aosd ddr; do printf '%s=%s/%s ' "$x" "$(sed -n 1p "$Q/$x" | awk '{print $2}')" "$(sed -n 4p "$Q/$x" | awk '{print $3}')"; done; }
save() { cp "$log" "$result"; sync -f "$result"; }
sample() {   # phase seconds -> average mA and mW over the phase
    local n=$(( $2 / 2 )) i sum_ma=0 sum_mw=0 ma mv
    echo "phase $1 start $(date +%T) $(stats)" >>"$log"
    for i in $(seq 1 "$n"); do
        plugged && return 1
        ma=$(( $(cat $P/qcom-battmgr-bat/current_now) / 1000 ))
        mv=$(( $(cat $P/qcom-battmgr-bat/voltage_now) / 1000 ))
        echo "$(date +%T) $1 ${ma}mA ${mv}mV" >>"$log"
        sum_ma=$(( sum_ma + ma )); sum_mw=$(( sum_mw + ma * mv / 1000 ))
        sleep 2
    done
    echo "phase $1 end $(date +%T) $(stats) avg $(( sum_ma / n ))mA $(( sum_mw / n ))mW" >>"$log"
    save
}
suspend_phase() {   # seconds: one RTC-woken suspend to RAM (Bluetooth stays on)
    sleep 2
    echo "phase deep_suspend start $(date +%T) $(counts)" >>"$log"; save
    echo 0 >/sys/class/rtc/rtc0/wakealarm
    echo "+$1" >/sys/class/rtc/rtc0/wakealarm
    echo deep >/sys/power/mem_sleep
    echo mem >/sys/power/state
    local rc=$? ma=$(( $(cat $P/qcom-battmgr-bat/current_now) / 1000 ))
    echo "phase deep_suspend end $(date +%T) rc=$rc wake_irq=$(cat /sys/power/pm_wakeup_irq 2>/dev/null) $(counts) ${ma}mA right after" >>"$log"
    save
}

echo "waiting for the cable to come out" >"$log"; save
until ! plugged; do sleep 1; done
sleep 10    # let the charger and gauge settle
if [[ $also == suspend || $also == suspend-nowifi ]]; then
    "$display" off >/dev/null 2>&1
    sleep 5
    sample screen_off "$phase_s" || exit 0
    if [[ $also == suspend-nowifi ]]; then
        nmcli con down "$(nmcli -t -f NAME,DEVICE con show --active | awk -F: '$2 ~ /^wl/ {print $1}')" >/dev/null 2>&1
        sleep 1
        rmmod ath12k_wifi7
        for w in /sys/bus/pci/devices/*/power/wakeup; do echo disabled >"$w"; done
        echo "wifi unloaded: $(lsmod | grep -c '^ath12k_wifi7')" >>"$log"
    fi
    suspend_phase "$phase_s"
    plugged || sample screen_off_after "$phase_s"
    "$display" on >/dev/null 2>&1
    echo "done; plug the cable back in" >>"$log"; save
    exit 0
fi
"$display" on >/dev/null 2>&1
sample screen_on "$phase_s" || exit 0
"$display" ambient >/dev/null 2>&1
sleep 3
sample ambient "$phase_s" || exit 0
"$display" off >/dev/null 2>&1
sleep 5
sample screen_off "$phase_s" || exit 0
if [[ $also == sync && $(cat $synced) == 0 ]]; then
    for m in camcc-sm8750 cambistmclkcc-sm8750 videocc-sm8750; do
        modprobe -d /opt/oneplus13-audio/root $m
    done
    sleep 5
    echo "rails synced: $(cat $synced)" >>"$log"
    sample screen_off_synced "$phase_s" || exit 0
fi
if [[ $also == radios ]]; then
    trap 'rfkill unblock bluetooth; rfkill unblock wlan' EXIT
    rfkill block bluetooth
    sleep 5
    sample screen_off_bt_off "$phase_s" || exit 0
    rfkill block wlan
    sleep 5
    sample screen_off_radios_off "$phase_s" || exit 0
    rfkill unblock bluetooth; rfkill unblock wlan
fi
"$display" on >/dev/null 2>&1
echo "done; plug the cable back in" >>"$log"; save
