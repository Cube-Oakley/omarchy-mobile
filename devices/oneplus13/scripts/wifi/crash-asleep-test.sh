#!/bin/bash
# crash-asleep-test.sh (on the phone, as root, detached): the Wi-Fi firmware
# crashes while the phone sleeps (WoW, chip in M3), as on October 20 18:01.
# Sleep 1: the firmware asserts 8 s in; the wake must not stall and the
# adapter starts wifi-recover.sh. Then the reload runs (sleep refused
# meanwhile), and sleep 2 is an ordinary WoW sleep on the reloaded driver.
# USB is unbound as if unplugged.
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
set -u
R=$session_runtime
log=/var/log/oneplus13/wifi-crash-asleep-$(date +%m%d-%H%M%S).log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
nap() {
    OP13_SUSPEND_ALLOW_CHARGING=1 XDG_RUNTIME_DIR=$R \
        python3 /usr/local/lib/omarchy-mobile/oneplus13/suspend.py --keep-dark --wake-after "$1" 2>&1
}
wifi() { nmcli -t -f DEVICE,STATE dev | grep '^wlp1s0:' | cut -d: -f2; }
mac() { cat /sys/class/net/wlp1s0/address 2>/dev/null; }
dead() { cat /sys/module/ath12k/parameters/peach_fw_dead 2>/dev/null; }
say "start: wifi=$(wifi) mac=$(mac) dead=$(dead)"
/root/op13-dev/as-desktop.sh omarchy-mobile-display idle ambient >>"$log" 2>&1
sleep 3
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 3
echo 8000 >/sys/module/ath12k/parameters/peach_test_crash_in_wow_ms
say "sleep 1 (assert armed 8000 ms): $(nap 40)"
say "  after: wifi=$(wifi) dead=$(dead)"
say "  check: $(OP13_SUSPEND_ALLOW_CHARGING=1 XDG_RUNTIME_DIR=$R python3 /usr/local/lib/omarchy-mobile/oneplus13/suspend.py --check 2>&1)"
t0=$(date +%s)
for n in $(seq 120); do flock -n /run/oneplus13-wifi-recover.lock true && break; sleep 1; done
say "  recovery done after $(( $(date +%s) - t0 )) s: wifi=$(wifi) mac=$(mac) dead=$(dead)"
for n in $(seq 30); do [[ $(wifi) == connected ]] && break; sleep 1; done
gw=$(ip -4 route show dev wlp1s0 | awk '/default/ {print $3; exit}')
say "  wifi=$(wifi) gateway ${gw:-none}: $(ping -c1 -W2 -I wlp1s0 "$gw" 2>&1 | grep -o 'time=[0-9.]* ms' || echo no answer)"
sleep 3
say "sleep 2: $(nap 30)"
gw=$(ip -4 route show dev wlp1s0 | awk '/default/ {print $3; exit}')
say "  after: wifi=$(wifi) gateway ${gw:-none}: $(ping -c1 -W2 -I wlp1s0 "$gw" 2>&1 | grep -o 'time=[0-9.]* ms' || echo no answer)"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind
sleep 2
ip addr add 10.77.13.1/30 dev usb0 2>/dev/null; ip link set usb0 up 2>/dev/null
tail -4 /var/log/oneplus13/wifi-recover.log >>"$log"
dmesg | grep -E "ath12k|mhi|PM: suspend (entry|exit)|Hardware became|Oops|Unable to handle" | grep -vE "Peach MHI|CPH2655 powerdown" | tail -50 >>"$log"
say "done"
