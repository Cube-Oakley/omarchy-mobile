#!/bin/bash
# scan-sleep-test.sh connected|disconnected [CYCLES] (on the phone, as root,
# detached): sleeps that begin while a Wi-Fi scan runs, the condition before
# the firmware crash of October 20 18:01 (14 of the last sleeps woke with
# "resume with hardware scan still in progress", the phone out of its
# network). Each cycle starts a scan and suspends at once (8 s, the adapter's
# own path). disconnected: NetworkManager lets go of the network first (and
# rejoins it at the end). Stops at a firmware crash (peach_fw_dead), waits
# for wifi-recover.sh and records its dump lines. USB is unbound as if
# unplugged.
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
set -u
mode=${1:-connected} cycles=${2:-50}
R=$session_runtime
log=/var/log/oneplus13/scan-sleep-$mode-$(date +%m%d-%H%M%S).log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
dead() { cat /sys/module/ath12k/parameters/peach_fw_dead 2>/dev/null; }
wifi() { nmcli -t -f DEVICE,STATE dev | awk -F: '$1 == "wlp1s0" {print $2}'; }
warnings() { dmesg | grep -c 'resume with hardware scan still in progress'; }
say "start: $mode, $cycles cycles; wifi=$(wifi) dead=$(dead) scan-warnings=$(warnings)"
[[ $mode == disconnected ]] && nmcli device disconnect wlp1s0 >>"$log" 2>&1
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
sleep 3
w0=$(warnings) crashed=0
for n in $(seq "$cycles"); do
    iw dev wlp1s0 scan trigger >/dev/null 2>&1
    r=$(OP13_SUSPEND_ALLOW_CHARGING=1 XDG_RUNTIME_DIR=$R \
        python3 /usr/local/lib/omarchy-mobile/oneplus13/suspend.py --keep-dark --wake-after 8 2>&1)
    say "$n: $(sed -E 's/, "(irq|source|push_keepalives)": [^,}]*//g' <<<"$r") dead=$(dead)"
    if [[ $(dead) == [12] || $r == *'"wifi"'* ]]; then
        crashed=$n
        say "firmware crashed in cycle $n; waiting for the reload"
        for i in $(seq 120); do flock -n /run/oneplus13-wifi-recover.lock true && break; sleep 1; done
        break
    fi
    sleep 1
done
say "scan warnings this run: $(( $(warnings) - w0 )); crashed at cycle ${crashed:-none}"
[[ $mode == disconnected ]] && nmcli device connect wlp1s0 >>"$log" 2>&1
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind
sleep 2
ip addr add 10.77.13.1/30 dev usb0 2>/dev/null; ip link set usb0 up 2>/dev/null
tail -20 /var/log/oneplus13/wifi-recover.log >>"$log"
say "done: wifi=$(wifi)"
