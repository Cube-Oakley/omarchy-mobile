#!/bin/bash
# desktop-watchdog.sh: start the desktop again if Hyprland exits.
#
# Hyprland asks Mesa for contexts that are lost on a GPU reset, and aborts
# when one is (an assertion in CHyprOpenGLImpl::begin), and the mobile shell's
# own watchdog stops with it, so after a GPU reset the screen stayed black
# until a reboot (October 15, docs/hardware-support.md). This starts the
# desktop and the shell again the way the session does. The shell keeps its
# lock state across the restart: it reads the session's lock file, so a
# phone that was locked comes back locked.
#
# Hyprland must be missing twice, 3 s apart. After three restarts within
# five minutes the next start uses CPU rendering, so a GPU that keeps
# failing still leaves a working screen. One copy runs (a lock).
set -uo pipefail
base=/usr/local/lib/omarchy-mobile/oneplus13
log=/var/log/oneplus13/desktop-watchdog.log
# The desktop's account (session-user.sh): its runtime holds Hyprland's.
source "$base/session-user.sh"
runtime=$session_runtime
export HOME=/root
# Waits and checks without a process each time: read on a pipe nothing
# writes is a sleep, and Hyprland is looked up by PID once known (a pgrep
# and a sleep every 3 s before, October 21).
exec {pause}<> <(:)
nap() { read -r -t "$1" -u "$pause" || true; }
is_hyprland() {
    local comm
    [[ -n $1 ]] && read -r comm 2>/dev/null < "/proc/$1/comm" && [[ $comm == Hyprland ]]
}
exec 9>/run/oneplus13-desktop-watchdog.lock
flock -n 9 || exit 0
mkdir -p "${log%/*}"
note() { echo "$(date -Is) $*" >>"$log"; sync -f "$log"; }

# A dead Hyprland leaves its instance folder behind, and start-ram-mobile.sh
# wants exactly one instance.
clear_dead_instances() {
    local dir pid
    for dir in "$runtime"/hypr/*/; do
        [[ -f $dir/hyprland.lock ]] || continue
        pid=$(head -1 "$dir/hyprland.lock")
        if ! [[ $pid =~ ^[0-9]+$ ]] || ! kill -0 "$pid" 2>/dev/null; then
            rm -rf "$dir" && note "removed the dead instance ${dir%/}"
        fi
    done
}

restarts=()
missing=0
hyprland=
while nap 3; do
    if is_hyprland "$hyprland" || hyprland=$(pgrep -o -x Hyprland 9>&-); then
        missing=0
        continue
    fi
    missing=$((missing + 1))
    (( missing < 2 )) && continue
    missing=0
    now=$(date +%s)
    recent=()
    for t in "${restarts[@]}"; do (( now - t < 300 )) && recent+=("$t"); done
    restarts=("${recent[@]}" "$now")
    mode=--gpu
    (( ${#recent[@]} >= 3 )) && mode=
    note "Hyprland is not running; starting the desktop again (${mode:-CPU rendering})"
    tail -3 "$runtime/hyprland.log" 2>/dev/null | sed 's/^/  last log: /' >>"$log"
    # The old shell lost its display; it and its helpers go first.
    pkill -f '^quickshell -n -d -p ' 9>&- && sleep 1
    clear_dead_instances
    if "$base/start-ram-desktop.sh" $mode >>"$log" 2>&1 9>&- &&
       "$base/start-ram-mobile.sh" $mode >>"$log" 2>&1 9>&-; then
        note "desktop started again"
    else
        note "starting the desktop failed"
    fi
done
