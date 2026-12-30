#!/bin/bash
# Optional native SSC startup; run in the Arch root after the desktop starts.
set -euo pipefail
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == 'OnePlus 13 CPH2655 Omarchy USB probe' ]]
base=/opt/oneplus13-sensors
# Use the board-tested SSC library for both discovery and sensor-proxy.
export LD_LIBRARY_PATH="$base${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
# Modules for the running kernel: a release's own folder when there is
# one (probe21 and later), else the package's own (probe20).
mods=$base; [[ -f $base/$(uname -r)/KERNELRELEASE ]] && mods=$base/$(uname -r)
[[ $(cat "$mods/KERNELRELEASE") == "$(uname -r)" ]]
(cd "$base" && sha256sum --quiet -c modules.sha256)
[[ $mods == "$base" ]] || (cd "$mods" && sha256sum --quiet -c SHA256SUMS)
listener=/usr/local/lib/omarchy-mobile/oneplus13/start-native-dsp-sensors.sh
[[ -x /usr/lib/iio-sensor-proxy && -x $base/ssccli && -x $listener ]]
[[ -s /etc/udev/rules.d/81-oneplus13-sensors.rules ]]
[[ $(cat /sys/class/remoteproc/remoteproc0/state) == running ]]
# Restarting a partially initialized firmware file service can stall in RPC.
# One attempt per boot; failed startup remains optional and needs a clean reboot.
mkdir /run/oneplus13-sensors-started || {
    echo 'Sensor startup already attempted this boot; inspect the log.' >&2
    exit 1
}
(
    flock 9
    [[ -d /sys/module/fastrpc ]] || insmod "$mods/fastrpc.ko"
) 9>/run/oneplus13-fastrpc-module.lock
[[ -c /dev/fastrpc-adsp-secure ]]
SYSTEMD_IN_CHROOT=0 udevadm control --reload
SYSTEMD_IN_CHROOT=0 udevadm trigger --subsystem-match=misc --sysname-match=fastrpc-adsp-secure --action=change
SYSTEMD_IN_CHROOT=0 udevadm settle --timeout=10
"$listener"
service=$(cat /run/oneplus13-dsp-sensors.pid)
# Listener registration precedes SSC discovery. Require actual samples before
# starting sensor-proxy and its shell clients; keep the file service running.
ready=0
deadline=$((SECONDS + 90))
while (( SECONDS < deadline )); do
    kill -0 "$service" 2>/dev/null || break
    if timeout 10 "$base/ssccli" --sensor=accelerometer --timeout=1 \
            >/run/oneplus13-accel-ready.log 2>&1 &&
            grep -q '^Accelerometer sensor measurement:' /run/oneplus13-accel-ready.log; then
        ready=1
        break
    fi
    sleep 2
done
if (( ! ready )); then
    kill "$service" 2>/dev/null || true
    echo 'SSC accelerometer did not become ready; desktop continues without rotation.' >&2
    exit 1
fi
mkdir -p /run/dbus
if ! busctl --system list >/dev/null 2>&1; then
    dbus-daemon --system --fork --nopidfile
fi
busctl --system call org.freedesktop.DBus / org.freedesktop.DBus ReloadConfig
echo 'SSC accelerometer ready; starting sensor-proxy.'
# No standard ambient_light sensor: the front under-display TCS3720 reports
# lux at index 9 of its wise_rgb payload (libssc 0002).
export LIBSSC_LIGHT_DATA_TYPE=wise_rgb LIBSSC_LIGHT_INDEX=9
# Kept running, and how it ended logged: once it ended without a word
# (October 20, between 04:19 and 08:22), and with it the always-on clock's
# face-down and pocket check, rotation and auto-brightness until the next
# boot.
for attempt in {1..20}; do
    status=0
    /usr/lib/iio-sensor-proxy || status=$?
    how="status $status"
    (( status > 128 )) && how+=" (signal $((status - 128)))"
    echo "$(date '+%F %T') sensor-proxy ended with $how; starting it again" >&2
    sleep $(( attempt < 5 ? 2 : 30 ))
done
echo 'sensor-proxy ended 20 times; left off until the next boot' >&2
