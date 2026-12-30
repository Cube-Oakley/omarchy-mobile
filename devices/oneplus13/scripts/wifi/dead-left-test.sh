#!/bin/bash
# dead-left-test.sh (on the phone, as root, detached): the firmware crashes
# asleep while the reload is rate-limited, so the dead chip stays; the
# following sleeps must not stall.
# Then the reload by hand (limit cleared) brings Wi-Fi back.
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
set -u
R=$session_runtime
log=/var/log/oneplus13/wifi-dead-left-$(date +%m%d-%H%M%S).log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
nap() {
    OP13_SUSPEND_ALLOW_CHARGING=1 XDG_RUNTIME_DIR=$R \
        python3 /usr/local/lib/omarchy-mobile/oneplus13/suspend.py --keep-dark --wake-after "$1" 2>&1
}
wifi() { nmcli -t -f DEVICE,STATE dev | grep '^wlp1s0:' | cut -d: -f2; }
dead() { cat /sys/module/ath12k/parameters/peach_fw_dead 2>/dev/null; }
t=/run/oneplus13-wifi-recover.times
cp $t $t.keep 2>/dev/null; now=$(date +%s); printf '%s\n' $((now-30)) $((now-20)) $((now-10)) >$t
say "start: wifi=$(wifi) dead=$(dead)"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 3
echo 8000 >/sys/module/ath12k/parameters/peach_test_crash_in_wow_ms
say "sleep 1 (assert armed): $(nap 40)"
sleep 2
say "  dead=$(dead) wifi=$(wifi) recover: $(tail -1 /var/log/oneplus13/wifi-recover.log)"
say "sleep 2: $(nap 25)"
sleep 2
say "sleep 3: $(nap 25)"
say "  dead=$(dead) wifi=$(wifi)"
rm -f $t
/usr/local/lib/omarchy-mobile/oneplus13/wifi-recover.sh
say "  reload by hand rc=$?: $(tail -1 /var/log/oneplus13/wifi-recover.log) dead=$(dead)"
rm -f $t
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind
sleep 2
ip addr add 10.77.13.1/30 dev usb0 2>/dev/null; ip link set usb0 up 2>/dev/null
dmesg | grep -cE "Oops|Unable to handle|BUG:" | sed 's/^/oops lines: /' >>"$log"
say "done"
