#!/bin/bash
# data-wake-test.sh: does a packet over mobile data wake the phone from suspend?
# Dark screen, USB unbound; per sleep a request whose answer comes 10 s later
# (httpbingo.org/delay/10 over qmapmux0.0), or none (control); RTC at 60 s.
log=/var/log/oneplus13/data-wake-$(date +%H%M).log
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
ipa() { for w in /sys/class/wakeup/wakeup*; do [ "$(cat $w/name)" = 3f40000.ipa ] && cat $w/event_count; done; }
export XDG_RUNTIME_DIR=/run/user/0
/root/.local/bin/omarchy-mobile-display off >/dev/null 2>&1; sleep 3
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind; sleep 3
for kind in data data control; do
    if [ $kind = data ]; then
        (curl -s -o /run/data-wake-body --max-time 120 -4 --interface qmapmux0.0 https://httpbingo.org/delay/10; echo "curl exit $?" > /run/data-wake-curl) &
        sleep 1.5
    fi
    a=$(ipa); t0=$(date +%s.%N)
    echo 0 >/sys/class/rtc/rtc0/wakealarm; echo +60 >/sys/class/rtc/rtc0/wakealarm
    echo deep >/sys/power/mem_sleep; echo mem >/sys/power/state
    t1=$(date +%s.%N); irq=$(cat /sys/power/pm_wakeup_irq 2>/dev/null)
    say "$kind: slept $(python3 -c "print(round($t1-$t0,1))") s; wake irq [$irq] $(cat /sys/kernel/irq/$irq/actions 2>/dev/null); ipa wakeups $a -> $(ipa)"
    wait; [ $kind = data ] && say "  $(cat /run/data-wake-curl 2>/dev/null)"
    sleep 3
done
echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind; sleep 5
ip link set usb0 up 2>/dev/null; ip addr show usb0 | grep -q 10.77.13.1 || ip addr add 10.77.13.1/30 dev usb0
/root/.local/bin/omarchy-mobile-display ambient >/dev/null 2>&1
say done
