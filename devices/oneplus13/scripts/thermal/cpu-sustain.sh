#!/bin/bash
# cpu-sustain.sh SECONDS: all-core CPU load for SECONDS, logging every 10 s
# CPU clocks and limits, the skin thermistor, the hottest CPU junction, the
# battery and the skin guard's latest line; stops the load at the end.
secs=${1:-480}
log=/var/log/oneplus13/sustain-test.log
iio() { for l in /sys/bus/iio/devices/iio:device*/in_temp*_label; do [ "$(cat $l)" = "$1" ] && echo $(( $(cat ${l%_label}_input) / 100 )); done; }
hot() { m=0; for z in /sys/class/thermal/thermal_zone*; do case $(cat $z/type) in cpu*) t=$(cat $z/temp); [ $t -gt $m ] && m=$t;; esac; done; echo $((m / 100)); }
: >$log
pids=()
for i in $(seq $(nproc)); do (while :; do :; done) & pids+=($!); done
end=$(( $(date +%s) + secs ))
while [ $(date +%s) -lt $end ]; do
    f=$(cat /sys/devices/system/cpu/cpufreq/policy*/scaling_cur_freq | tr '\n' '/')
    mx=$(cat /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq | tr '\n' '/')
    echo "$(cut -d' ' -f1 /proc/uptime) cur=$f max=$mx skin=$(iio pm8550_skin_therm) cpu_max=$(hot) bat=$(( $(cat /sys/class/power_supply/qcom-battmgr-bat/temp) )) cap=$(cat /sys/class/power_supply/qcom-battmgr-bat/capacity) uA=$(cat /sys/class/power_supply/qcom-battmgr-bat/current_now) uV=$(cat /sys/class/power_supply/qcom-battmgr-bat/voltage_now) guard=$(tail -1 /run/oneplus13-skin-guard.log 2>/dev/null | cut -c1-60)" >>$log
    sync -f $log
    sleep 10
done
kill "${pids[@]}" 2>/dev/null
echo "done $(cut -d' ' -f1 /proc/uptime)" >>$log
sync -f $log
