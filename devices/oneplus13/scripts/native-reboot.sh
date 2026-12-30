#!/bin/sh
# Execute from the recovery initramfs, outside the installed Arch chroot.
set -eu
export PATH=/bin
case "${1:-}" in
    --bootloader|--restart|--poweroff) action=$1 ;;
    *) echo 'Usage: native-reboot.sh --bootloader|--restart|--poweroff' >&2; exit 2 ;;
esac
[ "$(stat -f -c %T /)" = tmpfs ]
[ "$(tr -d '\000' </sys/firmware/devicetree/base/model)" = 'OnePlus 13 CPH2655 Omarchy USB probe' ]
[ "$(cat /run/arch/etc/omarchy-mobile-oneplus13-root)" = oneplus13-cph2655-v1 ]
# A degraded system (a driver stuck in D state, storage stalled behind it) can
# block this script in a kill, an unmount or sync, with nothing left to log in
# with: the kernel still runs, so the watchdog never fires. After a minute,
# an emergency sync and an immediate reset (into boot_a) instead.
echo 1 >/proc/sys/kernel/sysrq 2>/dev/null || true
( sleep 60; echo s >/proc/sysrq-trigger; sleep 2; echo b >/proc/sysrq-trigger ) &
# The modem first, while rmtfs still serves its storage: a modem that loses
# rmtfs under it crashes, and an orderly stop lets IPA clean up.
for rproc in /sys/class/remoteproc/remoteproc*; do
    [ "$(cat "$rproc/name" 2>/dev/null)" = modem ] || continue
    [ "$(cat "$rproc/state")" = running ] || continue
    echo stop >"$rproc/state" 2>/dev/null || true
done
# Stop only processes rooted in this device's installed filesystem. Some take
# seconds to exit (with the modem up, polkitd and D-Bus helpers did), so KILL
# repeats until none is left, for up to ten seconds.
signal=TERM
for n in 1 2 3 4 5 6 7 8 9 10 11; do
    left=0
    for link in /proc/[0-9]*/root; do
        case "$(readlink "$link" 2>/dev/null || true)" in
            /run/arch|/run/arch/*)
                pid=${link#/proc/}; pid=${pid%/root}
                kill -"$signal" "$pid" 2>/dev/null || true
                left=1 ;;
        esac
    done
    [ "$left" = 0 ] && break
    signal=KILL
    sleep 1
done
# An orderly shutdown is not a crash: clear the markers that startups leave
# while running (a start interrupted by this reboot would otherwise be
# skipped on every later boot, as Bluetooth and the modem were on October 13).
for marker in /run/arch/var/lib/oneplus13/modem-starting \
    /run/arch/var/lib/omarchy-mobile/oneplus13/bluetooth-starting \
    /run/arch/var/lib/omarchy-mobile/oneplus13/wifi-starting; do
    rm -f "$marker"
done
sync
# Unmount deepest first; retry while exiting processes release their mounts.
for n in 1 2 3 4 5; do
    grep -q ' /run/arch' /proc/mounts || break
    awk '$2 == "/run/arch" || index($2, "/run/arch/") == 1 { print $2 }' /proc/mounts |
        sort -r | while read -r path; do umount "$path" 2>/dev/null || true; done
    grep -q ' /run/arch' /proc/mounts && sleep 1
done
! grep -q ' /run/arch ' /proc/mounts
sync
case "$action" in
    --bootloader) exec /bin/reboot-bootloader ;;
    --restart) exec /bin/reboot -f ;;
    --poweroff) exec /bin/poweroff -f ;;
esac
