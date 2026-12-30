#!/bin/bash
# wifi-recover.sh [--force]: reloads the Wi-Fi driver after its firmware
# crashed. ath12k then sets peach_fw_dead and leaves the chip alone
# (kernel/peach-ath12k-crash-asleep.patch): restarting the firmware in place
# failed and left freed rings for the next start, an oops and a reset
# (October 20). Unloading and loading the modules is the boot's own path.
# Started by the suspend adapter on the wake that found a crash (it hands
# over its lock, WIFI_RECOVER_LOCK_FD; sleep is refused while the lock is
# held, the firmware booting and calibrating meanwhile), and by udev for a
# crash while awake (71-oneplus13-wifi-recover.rules). First the firmware's
# crash dump (devcoredump, peach_fw_dead 1 -> 2 once saved) goes to
# /var/log/oneplus13/wifi-crash/ (last five) with its readable lines in the
# log. At most three reloads an hour, then Wi-Fi stays off until a restart
# (or --force). Log: /var/log/oneplus13/wifi-recover.log.
set -euo pipefail
lock=/run/oneplus13-wifi-recover.lock
log=/var/log/oneplus13/wifi-recover.log
recent=/run/oneplus13-wifi-recover.times
gave_up=/run/oneplus13-wifi-recover.gave-up
state=/var/lib/omarchy-mobile/oneplus13
base=/opt/oneplus13-wifi
mods=$base; [[ -f $base/$(uname -r)/KERNELRELEASE ]] && mods=$base/$(uname -r)
dead=/sys/module/ath12k/parameters/peach_fw_dead
dumps=/var/log/oneplus13/wifi-crash
pci=/sys/bus/pci/devices/0000:01:00.0
mkdir -p "${log%/*}"
say() { echo "$(date '+%F %T') $*" >>"$log"; sync -f "$log"; }
trap 'say "failed at line $LINENO"' ERR

if [[ -n ${WIFI_RECOVER_LOCK_FD:-} ]]; then
    exec 9>&"$WIFI_RECOVER_LOCK_FD"
    exec {WIFI_RECOVER_LOCK_FD}>&-
else
    exec 9>>"$lock"
fi
flock -n 9 || { say "already running"; exit 0; }

state_now() { cat "$dead" 2>/dev/null || echo 0; }
if [[ ${1:-} != --force && $(state_now) != [12] ]]; then
    say "nothing to do: the firmware is not marked dead"
    exit 0
fi
now=$(date +%s)
times=$(awk -v t=$((now - 3600)) '$1 > t' "$recent" 2>/dev/null || true)
count=$(grep -c . <<<"$times" || true)
if [[ ${1:-} != --force ]] && (( count >= 3 )); then
    # The suspend adapter starts no more reloads after this (once per boot).
    say "not reloading: three reloads in the last hour; Wi-Fi stays off until a restart"
    touch "$gave_up"
    exit 1
fi
rm -f "$gave_up"
printf '%s\n%s\n' "$times" "$now" | grep . >"$recent"

[[ $(cat "$mods/KERNELRELEASE") == "$(uname -r)" ]]
(cd "$base" && sha256sum --quiet -c SHA256SUMS)
[[ $mods == "$base" ]] || (cd "$mods" && sha256sum --quiet -c SHA256SUMS)
[[ $(cat "$pci/vendor") == 0x17cb && $(cat "$pci/device") == 0x110e ]]

# The firmware's dump: the driver saves it before it says "2".
save_dump() {
    local n d out
    for n in {1..30}; do
        [[ $(state_now) == 1 ]] || break
        sleep 1
    done
    for d in /sys/class/devcoredump/devcd*; do
        [[ $(readlink -f "$d/failing_device" 2>/dev/null) == */0000:01:00.0 ]] || continue
        mkdir -p "$dumps"
        out=$dumps/ath12k-$(date +%Y%m%d-%H%M%S).bin
        cat "$d/data" >"$out" && echo 1 >"$d/data"
        say "dump: $out ($(stat -c %s "$out") bytes)"
        strings -n 8 "$out" | grep -aiE 'assert|fatal|exception|panic|err_fatal|watchdog|\.c[:(][0-9]' \
            | sort | uniq -c | sort -rn | head -15 | sed 's/^/  dump: /' >>"$log" || true
        saved+=("$out")
    done
}
saved=()
why=$(state_now)
[[ $why == [12] ]] && save_dump

say "reloading the driver ($([[ $why == [12] ]] && echo 'firmware crashed' || echo 'by hand'))"
t0=$(date +%s)
rmmod ath12k_wifi7
rmmod ath12k
insmod "$mods/ath12k.ko" peach_calibration_probe=1 peach_mission_probe=1
insmod "$mods/ath12k_wifi7.ko"
for n in {1..60}; do
    [[ -d /sys/class/net/wlp1s0 ]] && break
    sleep 1
done
if [[ ! -d /sys/class/net/wlp1s0 ]]; then
    say "no wlp1s0 60 s after the reload"
    exit 1
fi
# As start-native-wifi.sh: the saved local identity, WoWLAN, no PCI wakeup.
# NetworkManager already runs and took the firmware's placeholder address as
# the one to keep ("preserve" profiles), so it lets go while the address
# changes and learns the new one when it manages the device again.
mac=$(cat "$state/wifi-mac")
if [[ $mac =~ ^([0-9a-f]{2}:){5}[0-9a-f]{2}$ ]]; then
    for n in {1..10}; do
        nmcli device set wlp1s0 managed no 2>/dev/null && break
        sleep 1
    done
    ip link set wlp1s0 down
    ip link set wlp1s0 address "$mac"
    nmcli device set wlp1s0 managed yes
fi
for phy in /sys/class/ieee80211/*; do
    iw phy "${phy##*/}" wowlan enable disconnect || say "WoWLAN not enabled on ${phy##*/}"
done
for dev in /sys/bus/pci/devices/0000:00:00.0 "$pci"; do
    [[ -w $dev/power/wakeup ]] && echo disabled >"$dev/power/wakeup"
done
for n in {1..30}; do
    nmcli -t -f DEVICE,STATE device 2>/dev/null | grep -qx 'wlp1s0:connected' && break
    sleep 1
done
# A fresh driver is neither parked nor blocked (suspend.py's markers).
rm -f /run/oneplus13-wifi-parked /run/oneplus13-wifi-off-network
for f in "${saved[@]}"; do zstd -q --rm -3 "$f" || true; done
ls -t "$dumps"/ath12k-* 2>/dev/null | tail -n +6 | xargs -r rm -f || true
say "reloaded in $(( $(date +%s) - t0 )) s; wlp1s0 $(nmcli -t -f DEVICE,STATE device | awk -F: '$1 == "wlp1s0" {print $2}')"
