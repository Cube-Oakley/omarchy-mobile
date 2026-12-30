#!/bin/bash
# Runs inside the installed Arch root, without inherited device/systemd services.
set -euo pipefail
export PATH=/usr/local/sbin:/usr/local/bin:/usr/bin HOME=/root USER=root LOGNAME=root
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]]
[[ $(stat -f -c %T /) == ext2/ext3 ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == 'OnePlus 13 CPH2655 Omarchy USB probe' ]]
base=/usr/local/lib/omarchy-mobile/oneplus13
# The desktop's account (session-user.sh, /etc/omarchy-mobile/session): the
# desktop, its session bus and audio servers are its; the rest stays root's.
source "$base/session-user.sh"
mkdir -p /run/sshd /var/log/oneplus13
if [[ -f /var/lib/omarchy-mobile/rtc-anchor.json && -x $base/rtc-clock.py ]]; then
    python3 "$base/rtc-clock.py" --restore >/run/rtc-clock.log 2>&1 ||
        echo 'RTC time restoration unavailable; retaining software-clock fallback'
fi
floor=$(stat -c %Y /etc/omarchy-mobile-oneplus13-root)
(( $(date +%s) >= floor )) || date -u -s "@$floor"
sysctl -q fs.protected_hardlinks=1 fs.protected_symlinks=1 fs.protected_regular=1 fs.protected_fifos=1
# Ping without root, as systemd's 50-default.conf allows on Arch (systemd-
# sysctl doesn't run here; the kernel's default lets no group ping).
sysctl -q net.ipv4.ping_group_range='0 2147483647'
# Hang recovery, before the hardware starts: Gunyah's watchdog resets the phone
# when the kernel stops scheduling for 32 s (the watchdog core pings it; idle
# CPUs never count), and a panic restarts after 10 s instead of hanging.
sysctl -q kernel.panic=10
# Only warnings and worse on the console (tty0, the framebuffer): the boot
# line's loglevel=8 draws every message there synchronously, and a burst of
# info messages from an interrupt's bottom half (the stock camera driver's
# CSID errors, October 17) stalled a CPU in console output until the phone
# hung. dmesg and the kmsg keeper still get everything.
sysctl -q kernel.printk='4 4 1 7'
modprobe -d /opt/oneplus13-audio/root gunyah_wdt start=1 2>/dev/null ||
    echo 'Gunyah watchdog unavailable; a hang needs a long power-key press'
# RAM keeps nothing across a reset here (ramoops comes back empty): the kernel's
# warnings go to disk as they happen instead.
if [[ -f $base/op13-kmsg-keeper.py ]]; then
    setsid -f python3 -u "$base/op13-kmsg-keeper.py" </dev/null >/dev/null 2>&1
fi
# The system log (/dev/log): NetworkManager and wpa_supplicant (associations,
# disconnects and their reasons, scans) went nowhere without one. BusyBox's
# syslogd from the outer initramfs (the Arch BusyBox has none), rotated at
# 2 MiB with two old files kept.
if [[ -x /proc/1/root/bin/busybox ]] && ! pgrep -f "^/proc/1/root/bin/busybox syslogd" >/dev/null; then
    mkdir -p /var/log/oneplus13
    setsid -f /proc/1/root/bin/busybox syslogd -n -O /var/log/oneplus13/syslog \
        -s 2048 -b 2 </dev/null >/dev/null 2>&1
fi
# USB is a debugging transport, not a prerequisite for the local desktop.
(
    for n in {1..30}; do
        if ip -4 addr show dev usb0 2>/dev/null | grep -q '10.77.13.1/30'; then
            /usr/bin/sshd -t -f /etc/ssh/sshd_config.oneplus13
            exec /usr/bin/sshd -f /etc/ssh/sshd_config.oneplus13 -E /run/sshd-oneplus13.log
        fi
        sleep 1
    done
    echo 'USB SSH unavailable; local desktop startup continues'
) >/run/sshd-start.log 2>&1 &
# A touch driver newer than the boot image's (kernel/touch; October 19: a
# touch wakes the phone under the always-on clock), installed in the root:
# it takes the boot image's place before the desktop opens the touchscreen.
# Built for another kernel, or failing, the boot image's comes back.
tcm=$base/modules/oneplus13-tcm.ko
if [[ -f $tcm ]] && ! cmp -s "$tcm" /proc/1/root/oneplus13-tcm.ko &&
   [[ $(modinfo -F vermagic "$tcm" 2>/dev/null) == "$(uname -r) "* ]]; then
    rmmod oneplus13_tcm 2>/dev/null || true
    if ! insmod "$tcm" input_enabled=1; then
        echo 'Updated touch driver failed; the boot image one again'
        insmod /proc/1/root/oneplus13-tcm.ko input_enabled=1 || echo 'No touch driver'
    fi
fi
"$base/start-ram-desktop.sh" --gpu
"$base/start-ram-mobile.sh" --gpu
# Start the desktop again if Hyprland exits (a GPU reset aborts it).
if [[ -x $base/desktop-watchdog.sh ]]; then
    setsid -f "$base/desktop-watchdog.sh" </dev/null >/dev/null 2>&1
fi
# NetworkManager and sensor-proxy share this bus. Start it before either
# optional helper, rather than depending on asynchronous sensor discovery.
mkdir -p /run/dbus
if ! busctl --system list >/dev/null 2>&1; then
    dbus-daemon --system --fork --nopidfile || echo 'System bus unavailable' >&2
fi
# GeoClue waits for an authorization agent before handing applications a
# client. Its standard agent presents permission requests through the shell's
# notification service on the desktop bus; the GNSS engine remains on demand.
if [[ -x /usr/lib/geoclue-2.0/demos/agent ]]; then
    (
        for n in {1..60}; do [[ -S $session_runtime/bus ]] && break; sleep 1; done
        if [[ -S $session_runtime/bus ]]; then
            exec "${as_user[@]}" DBUS_SESSION_BUS_ADDRESS=unix:path=$session_runtime/bus \
                /usr/lib/geoclue-2.0/demos/agent
        fi
        echo 'No session bus; location authorization agent not started'
    ) >/run/oneplus13-location-agent.log 2>&1 </dev/null &
fi
if [[ -x $base/start-native-haptics.sh && -f /opt/oneplus13-haptics/SHA256SUMS ]]; then
    "$base/start-native-haptics.sh" >/run/oneplus13-haptics.log 2>&1 </dev/null ||
        echo 'Vibration motor unavailable; see /run/oneplus13-haptics.log'
fi
# Audio: the sound card first (it may fail and leave audio off), then the
# session's audio server, which also serves Bluetooth audio through BlueZ.
# There are no systemd user services here.
(
    if [[ -x $base/start-native-audio.sh && -f /opt/oneplus13-audio/SHA256SUMS ]]; then
        "$base/start-native-audio.sh" || echo 'Sound card unavailable'
    fi
    # The shell's start-mobile.sh creates the session bus. The servers are
    # the desktop's account's.
    bus=$session_runtime/bus
    for n in {1..60}; do [[ -S $bus ]] && break; sleep 1; done
    # Realtime audio threads without root or rtkit (neither is here): limits
    # that let PipeWire's module-rt set them itself, as the audio group's
    # PAM limits do elsewhere (as root, it had them by CAP_SYS_NICE).
    rt=(prlimit --rtprio=95 --nice=40 --memlock=unlimited --)
    if [[ -S $bus ]]; then
        for server in pipewire wireplumber pipewire-pulse; do
            setsid -f "${rt[@]}" "${as_user[@]}" DBUS_SESSION_BUS_ADDRESS=unix:path=$bus \
                sh -c "exec $server >>$session_runtime/$server.log 2>&1 </dev/null"
            sleep 0.5
        done
        # The speakers' loudness filter (high-pass and limiter, swh-plugins).
        if [[ -f /etc/pipewire/filter-chain.conf.d/60-oneplus13-speaker-loudness.conf &&
              -f /usr/lib/ladspa/fast_lookahead_limiter_1913.so ]]; then
            setsid -f "${rt[@]}" "${as_user[@]}" DBUS_SESSION_BUS_ADDRESS=unix:path=$bus \
                sh -c "exec pipewire -c filter-chain.conf >>$session_runtime/filter-chain.log 2>&1 </dev/null"
        fi
    else
        echo 'No session bus; audio server not started'
    fi
) >/run/oneplus13-audio.log 2>&1 </dev/null &
if [[ -x $base/start-native-video.sh ]]; then
    nohup "$base/start-native-video.sh" >/run/oneplus13-video.log 2>&1 </dev/null &
fi
if [[ -x $base/start-native-fingerprint.sh && -f /opt/oneplus13-fingerprint/fp-runtime.tar ]]; then
    nohup "$base/start-native-fingerprint.sh" >/run/oneplus13-fingerprint.log 2>&1 </dev/null &
fi
if [[ -x $base/start-native-camera.sh ]]; then
    nohup "$base/start-native-camera.sh" >/run/oneplus13-camera.log 2>&1 </dev/null &
fi
if [[ -x $base/start-native-controls.sh ]]; then
    nohup "$base/start-native-controls.sh" >/run/oneplus13-controls.log 2>&1 </dev/null &
fi
# Skin temperature (adapter/thermal): board thermistors, then stock's CPU/GPU
# limit steps by skin estimate; lifts the boot-time CPU cap.
if [[ -x $base/start-native-thermal.sh && -f $base/thermal/oneplus13-skin-guard.py ]]; then
    setsid -f "$base/start-native-thermal.sh" >>/run/oneplus13-skin-guard.log 2>&1 </dev/null
fi
if [[ -x $base/start-native-sensors.sh && -f /opt/oneplus13-sensors/modules.sha256 ]]; then
    nohup "$base/start-native-sensors.sh" >/run/oneplus13-sensors.log 2>&1 </dev/null &
fi
# Step counting with the sensor hub's pedometer (scripts/install-steps.sh): idle
# until Settings > Activity turns it on; the reader waits for the hub itself.
if [[ -x $base/oneplus13-steps.py && -x /opt/oneplus13-sensors/steps/op13-pedometer ]]; then
    setsid -f python3 "$base/oneplus13-steps.py" >>/run/oneplus13-steps.log 2>&1 </dev/null
fi
# Whether the phone is moving (scripts/install-motion.sh): the hub's motion
# detector, for what rests while the phone lies still (the car key at the
# edge of range, the pocket check under the clock); the reader waits for the
# hub itself.
if [[ -x $base/oneplus13-motion.py && -x /opt/oneplus13-sensors/motion/op13-motion ]]; then
    setsid -f python3 "$base/oneplus13-motion.py" >>/run/oneplus13-motion.log 2>&1 </dev/null
fi
if [[ -x $base/start-native-wifi.sh && -f /opt/oneplus13-wifi/SHA256SUMS ]]; then
    nohup "$base/start-native-wifi.sh" >/run/oneplus13-wifi.log 2>&1 </dev/null &
fi
if [[ -x $base/start-native-bluetooth.sh && -f /opt/oneplus13-bluetooth/SHA256SUMS ]]; then
    nohup "$base/start-native-bluetooth.sh" >/run/oneplus13-bluetooth.log 2>&1 </dev/null &
fi
# Crash records: ramoops keeps a crashing kernel's log in RAM, for the next
# boot if the RAM survives the reset; it saves whatever it finds.
if modprobe -d /opt/oneplus13-audio/root ramoops 2>/dev/null; then
    mountpoint -q /sys/fs/pstore || mount -t pstore pstore /sys/fs/pstore
    if compgen -G '/sys/fs/pstore/*' >/dev/null; then
        records=/var/log/oneplus13/pstore-$(date -u +%Y%m%dT%H%M%SZ)
        mkdir -p "$records" && cp /sys/fs/pstore/* "$records/" && rm -f /sys/fs/pstore/*
    fi
fi
# Modem and its data path, with a guard: a start that never finished (the SoC
# reset during it, as IPA did before its SM8750 data) leaves the marker, and
# later boots skip the modem until it is removed. ModemManager (D-Bus
# activated, adapter/modem) finds it once QRTR and rmnet_ipa0 appear.
modem_guard=/var/lib/oneplus13/modem-starting
# Without IPA (an older boot tree) ModemManager has no modem to use; leave it off.
if [[ -x $base/start-native-modem.sh && -f /opt/oneplus13-modem/SHA256SUMS &&
      -e /sys/firmware/devicetree/base/soc@0/ipa@3f40000 ]]; then
    if [[ -e $modem_guard ]]; then
        echo "Modem skipped: an earlier start did not finish ($modem_guard)" >/run/oneplus13-modem.log
    else
        (
            mkdir -p "${modem_guard%/*}"
            date -u +%FT%TZ >"$modem_guard"
            sync -f "${modem_guard%/*}"
            if "$base/start-native-modem.sh"; then
                for n in {1..30}; do [[ -e /sys/class/net/rmnet_ipa0 ]] && break; sleep 1; done
                # GNSS as an NMEA socket; the engine runs only while a client reads.
                if [[ -x $base/op13-gnss.py ]]; then
                    setsid -f sh -c "exec python3 $base/op13-gnss.py >>/run/op13-gnss.log 2>&1 </dev/null"
                fi
                # SIM session, ModemManager and the IMS DCM server (SMS, VoLTE).
                if [[ -x $base/start-native-cellular.sh && -f $base/phone-qmi.py ]]; then
                    setsid -f sh -c "exec $base/start-native-cellular.sh >>/run/oneplus13-cellular.log 2>&1 </dev/null"
                fi
                sleep 20
            fi
            rm -f "$modem_guard"
            sync -f "${modem_guard%/*}"
        ) >/run/oneplus13-modem.log 2>&1 </dev/null &
    fi
fi
# Android apps (docs/waydroid.md): the container manager, once Waydroid is set
# up and on a kernel that can run Android (probe21 and later: lmkd needs
# pressure stall information). It is idle until an Android app starts; an
# app's launch from the drawer then starts the session.
if [[ -x $base/waydroid-container.sh && -f /var/lib/waydroid/waydroid.cfg &&
      -e /proc/pressure/memory ]]; then
    setsid -f "$base/waydroid-container.sh" start >>/run/waydroid-container.log 2>&1 </dev/null
fi
# Interconnect votes, once the startups above have taken theirs.
if [[ -x $base/start-native-power.sh ]]; then
    (sleep 45; "$base/start-native-power.sh") >/run/oneplus13-power.log 2>&1 </dev/null &
fi
sleep 3
pgrep -x Hyprland >/dev/null
boot=$(cat /proc/sys/kernel/random/boot_id)
dmesg >"/var/log/oneplus13/$boot.kernel.log"
printf '%s native desktop started\n' "$(date -u +%FT%TZ)" >>/var/log/oneplus13/boots.log
sync -f /var/log/oneplus13
