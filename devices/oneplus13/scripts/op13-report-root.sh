#!/bin/bash
# The root half of a problem report (omarchy-mobile-report) on the OnePlus 13:
# what only root can read, as a tar archive on stdout. The desktop runs as
# root here, so the report runs it directly. It takes no arguments and
# writes nothing outside a private directory it removes (the Pixel's
# devices/pixel7pro/scripts/pixel-report-root.sh).
# Installed as /usr/local/sbin/omarchy-mobile-report-root.
set -u
[[ $# -eq 0 ]] || { echo 'usage: omarchy-mobile-report-root (no arguments)' >&2; exit 2; }
umask 077
dir=$(mktemp -d /run/op13-report.XXXXXX) || exit 1
trap 'rm -rf "$dir"' EXIT
run() { local name=$1; shift; timeout 20 "$@" > "$dir/$name" 2>&1; }
# debugfs is the BusyBox init's (the desktop's root is a chroot).
debug=/sys/kernel/debug
[[ -d $debug/dri ]] || debug=/proc/1/root/sys/kernel/debug
run dmesg.txt dmesg
tail -n 2000 /var/log/oneplus13/kernel-warnings.log > "$dir/kernel-warnings.txt" 2>&1
run modules.txt lsmod
run interrupts.txt cat /proc/interrupts
run wakeup-sources.txt cat "$debug/wakeup_sources"
{
    echo "last wake irq: $(cat /sys/power/pm_wakeup_irq 2>/dev/null)"
    grep -H . /sys/power/suspend_stats/* 2>/dev/null
} > "$dir/suspend.txt"
for p in /sys/module/panel_oneplus_aa569/parameters/*; do
    [[ -r $p ]] && echo "$p $(cat "$p" 2>/dev/null)"
done > "$dir/parameters.txt"
ls -la /run/oneplus13-* 2>/dev/null > "$dir/run-flags.txt"
run modem.txt mmcli -m any
# The stock camera lab: its bridge's and HAL's last lines, the service's log.
for f in bridge.log provider.log lab.log; do
    tail -n 300 "/run/cam-hal-logs/$f" > "$dir/camera-$f" 2>/dev/null
done
tail -n 100 /run/oneplus13-camera.log > "$dir/camera-service.log" 2>/dev/null
# Android: its log and state (lxc-attach waits on a frozen container: only
# a running one).
lxc=(-P /var/lib/waydroid/lxc -n waydroid)
state=$(lxc-info "${lxc[@]}" -sH 2>/dev/null)
echo "container: ${state:-none}" > "$dir/android.txt"
if [[ $state == RUNNING ]]; then
    timeout 20 lxc-attach "${lxc[@]}" --clear-env -- /system/bin/logcat -d -t 3000 </dev/null > "$dir/logcat.txt" 2>&1
    timeout 20 lxc-attach "${lxc[@]}" --clear-env -- /system/bin/dumpsys activity activities </dev/null 2>&1 \
        | grep -E 'Resumed|mFocused|Task\{' | head -40 >> "$dir/android.txt"
fi
tail -n 400 /var/lib/waydroid/waydroid.log > "$dir/waydroid.log" 2>/dev/null
tar -C "$dir" -cf - .
