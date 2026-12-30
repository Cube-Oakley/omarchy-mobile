# Sourced by the OnePlus 13's session scripts: the desktop's account, from
# /etc/omarchy-mobile/session ("user=NAME"); without that file root, as before
# the move to an account (a one-file rollback, devices/oneplus13/docs/user-session.md).
# Sets session_user, session_uid, session_gid, session_home, session_runtime
# and as_user, a command prefix (not a function: one started in the
# background would be a subshell, and $! not the program's PID) that runs a
# program as that account with its own environment.
session_user=root
if [[ -f /etc/omarchy-mobile/session ]]; then
    session_user=$(sed -n 's/^user=\([a-z_][a-z0-9_-]*\)$/\1/p' /etc/omarchy-mobile/session | head -1)
    if [[ -z $session_user ]] || ! id "$session_user" >/dev/null 2>&1; then
        echo "Invalid account in /etc/omarchy-mobile/session" >&2
        exit 1
    fi
fi
session_uid=$(id -u "$session_user")
session_gid=$(id -g "$session_user")
session_home=$(getent passwd "$session_user" | cut -d: -f6)
session_runtime=/run/user/$session_uid
as_user=(env HOME="$session_home" XDG_RUNTIME_DIR="$session_runtime")
if (( session_uid != 0 )); then
    as_user=(setpriv --reuid="$session_uid" --regid="$session_gid" --init-groups
             env HOME="$session_home" USER="$session_user" LOGNAME="$session_user" SHELL=/bin/bash
             XDG_RUNTIME_DIR="$session_runtime")
fi
