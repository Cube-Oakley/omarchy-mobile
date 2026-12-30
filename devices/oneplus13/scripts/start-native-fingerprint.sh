#!/bin/bash
# Stock fingerprint/Gatekeeper/KeyMint, native QTEE transport, and the
# shared shell's credential socket. The package contains private stock code;
# encrypted templates and credential handles live separately on native ext4.
set -euo pipefail
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]]
dir=/opt/oneplus13-fingerprint
[[ -f $dir/fp-runtime.tar && -x $dir/fp-client &&
   -f $dir/firmware/keymaster64.elf ]] || { echo 'Fingerprint package missing'; exit 1; }
exec 9>/run/oneplus13-fingerprint.lock
flock -n 9 || { echo 'Fingerprint service already running'; exit 1; }
if [[ -f /run/fp-hal-logs/lab.pid ]] && kill -0 "$(cat /run/fp-hal-logs/lab.pid)" 2>/dev/null; then
    echo 'Stop the diagnostic fingerprint lab before starting the service' >&2
    exit 1
fi
cleanup() {
    trap - EXIT INT TERM
    bash "$dir/fp-hal-lab.sh" stop || true
    rm -f /run/omarchy-fingerprint/fingerprint.sock
}
trap cleanup EXIT
trap 'exit 143' TERM
trap 'exit 130' INT
FP_STATE_DIR=/var/lib/omarchy-fingerprint RPMB_ALLOW_AUTH_WRITE=1 FP_CREDENTIALS=1 \
    bash "$dir/fp-hal-lab.sh" "$dir" 0 >/run/oneplus13-fingerprint-hal.log 2>&1 &
lab=$!
ready=0
for ((i=0; i<60; i++)); do
    kill -0 "$lab" 2>/dev/null || { echo 'Fingerprint HAL startup failed'; exit 1; }
    active=$(cat /run/fp-hal-logs/lab.pid 2>/dev/null || true)
    parent=$(ps -o ppid= -p "${active:-0}" 2>/dev/null | tr -d ' ' || true)
    if [[ $parent == "$lab" ]] &&
       grep -q 'success to init UFF FP HAL!' /run/fp-hal-logs/fingerprint.log 2>/dev/null; then
        ready=1
        break
    fi
    sleep 1
done
(( ready )) || { echo 'Fingerprint HAL readiness timed out'; exit 1; }
bash "$dir/fp-client-oneplus13.sh" "$dir" serve /run/omarchy-fingerprint/fingerprint.sock &
client=$!
# The lock screen and Settings run as the desktop's account (session-user.sh):
# its group may use the socket, once the client has made it (it replaces a
# stale one first, which would otherwise take the shared one's place).
session=/usr/local/lib/omarchy-mobile/oneplus13/session-user.sh
if [[ -f $session ]]; then
    source "$session"
    if (( session_uid != 0 )); then
        for ((i=0; i<60; i++)); do
            [[ -S /run/omarchy-fingerprint/fingerprint.sock ]] && break
            sleep 0.5
        done
        chgrp "$session_gid" /run/omarchy-fingerprint /run/omarchy-fingerprint/fingerprint.sock &&
            chmod 0750 /run/omarchy-fingerprint && chmod 0660 /run/omarchy-fingerprint/fingerprint.sock ||
            echo 'Fingerprint socket not shared with the desktop' >&2
    fi
fi
wait "$client"
