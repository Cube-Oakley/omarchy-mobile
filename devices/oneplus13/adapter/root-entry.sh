#!/bin/bash
# The desktop account's device adapters on the OnePlus 13, installed as
# ~/.config/omarchy-mobile/{suspend,reboot,display-hook,call-audio,nfc,ble-wake,wifi,vpn-tunnel} when
# the desktop runs as an account (session/setup-user.sh): root's programs,
# through pkexec and /usr/local/sbin/oneplus13-root, which checks every
# argument. pkexec clears the environment, so the sleep policy's choices for
# the suspend adapter go as flags. pkexec runs as a child, not exec'd: it
# refuses to run once its parent has exited ("Refusing to render service to
# dead parents"), and the display helper starts the hook in the background
# and exits at once (October 19: the always-on display never came on).
set -euo pipefail
name=${0##*/}
case $name in
    suspend)
        extra=()
        [[ -z ${OMARCHY_MOBILE_MINUTE_TICK:-} ]] || extra+=(--minute-tick)
        [[ -z ${OMARCHY_MOBILE_WAKE_PURPOSE:-} ]] || extra+=(--purpose "$OMARCHY_MOBILE_WAKE_PURPOSE")
        [[ -z ${OMARCHY_MOBILE_CHECK_NETWORK:-} ]] || extra+=(--network "$OMARCHY_MOBILE_CHECK_NETWORK")
        pkexec /usr/local/sbin/oneplus13-root suspend "$@" "${extra[@]}"
        ;;
    reboot|display-hook|call-audio|nfc|ble-wake|wifi|vpn-tunnel)
        pkexec /usr/local/sbin/oneplus13-root "$name" "$@"
        ;;
    *)
        echo "root-entry.sh: no adapter named $name" >&2
        exit 2
        ;;
esac
