#!/bin/bash
# Runs a program inside a running fingerprint HAL lab (fp-hal-lab.sh): in its
# mount and PID namespaces and its chroot, without capabilities, like the
# lab's own programs; ENTER_UID, ENTER_GID and ENTER_LIBS pass through.
#   fp-hal-exec.sh DIR PROGRAM [ARGS...]   e.g. DIR /system/bin/fp-client list
set -euo pipefail
dir=$(readlink -f "$1"); shift
pid=$(cat /run/fp-hal-logs/lab.pid 2>/dev/null || true)
[[ -n $pid ]] && kill -0 "$pid" 2>/dev/null || { echo 'no lab is running' >&2; exit 1; }
# -r: the lab shell's root (this system runs in a chroot; the namespace root is
# the initramfs).
exec nsenter -t "$pid" -m -p -r -- "$dir/enter-android" /run/fp-hal "$@"
