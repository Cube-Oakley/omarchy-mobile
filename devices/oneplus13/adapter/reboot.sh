#!/bin/bash
set -euo pipefail
# The power menu's restart adapter on the OnePlus 13 (~/.config/omarchy-mobile/reboot).
# The installed root is a chroot (/run/arch) under the recovery initramfs, in
# the same mount namespace; a clean reboot runs out there
# (scripts/native-reboot.sh, /bin/native-reboot): it stops the modem first,
# then this root's processes (the shell among them), clears the startup
# markers, syncs and unmounts, and resets by itself after a minute if anything
# blocks. It runs detached and rooted in the initramfs, so its own sweep of
# the chroot's processes passes it by. Without this file the menu offered no
# restart (October 18: Restart greyed out, a forced restart instead).
native=/proc/1/root
case ${1:-} in
    --check)
        (( EUID == 0 ))
        [[ -x $native/bin/native-reboot && -x $native/bin/reboot-bootloader ]]
        echo '{"restart":true,"bootloader":true}'
        ;;
    restart|bootloader)
        (( EUID == 0 ))
        action=--restart
        [[ $1 == bootloader ]] && action=--bootloader
        setsid -f chroot "$native" /bin/native-reboot "$action" >/dev/null 2>&1 </dev/null
        ;;
    *) echo 'Unsupported restart action' >&2; exit 2 ;;
esac
