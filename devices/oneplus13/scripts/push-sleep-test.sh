#!/bin/bash
# push-sleep-test.sh: Android running; the adapter sleeps with its connections on mobile
# data. 1: a host request over mobile data answers after 40 s (a wake, "network"; Wi-Fi
# stays off); 2: a 60 s sleep, Wi-Fi already off ("data"), Wi-Fi back at the end.
log=/var/log/oneplus13/push-sleep-$(date +%H%M).log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
export XDG_RUNTIME_DIR=/run/user/0 OP13_SUSPEND_ALLOW_CHARGING=1
A=/root/.config/omarchy-mobile/suspend
pid=$(lxc-info -P /var/lib/waydroid/lxc -n waydroid -pH)
conns() { nsenter -t $pid -n ss -tnH state established "( ! dst 127.0.0.0/8 and ! dst [::1] and ! dst [::ffff:127.0.0.1] )" | awk "{print \$4}" | tr "\n" " "; }
data() { echo $(( $(cat /sys/class/net/qmapmux0.0/statistics/rx_bytes) + $(cat /sys/class/net/qmapmux0.0/statistics/tx_bytes) )); }
/root/.local/bin/omarchy-mobile-display off >/dev/null 2>&1; sleep 3
say "start: android $pid; uplink $(ip route get 8.8.8.8 | grep -o "dev [^ ]*"); connections: $(conns)"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind; sleep 3
(curl -s -o /dev/null --max-time 120 -4 --interface qmapmux0.0 https://httpbingo.org/delay/40; echo "curl exit $?" > /run/push-curl) &
d0=$(data); t0=$(date +%s)
say "1: $($A --keep-dark --wake-after 120 2>&1 | tail -1) after $(( $(date +%s) - t0 )) s; data bytes +$(( $(data) - d0 ))"
say "   uplink $(ip route get 8.8.8.8 | grep -o "dev [^ ]*"); radio $(nmcli -t radio wifi); marker $(ls /run/oneplus13-sleep-wifi 2>/dev/null); connections: $(conns)"
wait; say "   $(cat /run/push-curl)"
t0=$(date +%s)
say "2: $($A --keep-dark --wake-after 60 2>&1 | tail -1) after $(( $(date +%s) - t0 )) s"
sleep 5
say "   uplink $(ip route get 8.8.8.8 | grep -o "dev [^ ]*"); radio $(nmcli -t radio wifi); marker $(ls /run/oneplus13-sleep-wifi 2>/dev/null); connections: $(conns)"
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind; sleep 5
ip link set usb0 up 2>/dev/null; ip addr show usb0 | grep -q 10.77.13.1 || ip addr add 10.77.13.1/30 dev usb0
[ -e /run/oneplus13-sleep-wifi ] && $A --wifi-back >/dev/null 2>&1
/root/.local/bin/omarchy-mobile-display ambient >/dev/null 2>&1
say done
