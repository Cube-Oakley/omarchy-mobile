#!/usr/bin/env bash
# Start the mobile shell again if it exits. Without it nothing draws the
# screen or answers the power button's animation, so the phone looks dead
# (September 24: Hyprland 0.56.2 disconnected the shell when a window closed
# during a preview capture). One per session: the session's prepare step starts
# it every time the shell starts, and the lock keeps the first. A deliberate
# restart takes under a second, so the shell must be missing twice, 3 s apart;
# quickshell -n refuses a second copy anyway. The screen is left as it was.
# A shell that dies leaves its helpers running, and the new one starts its
# own: they are stopped first, found in the dead shell's session (the shell
# leads one) by name, so the board start scripts the session also started are
# left alone.
set -uo pipefail
runtime=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
# Waits and checks without a process each time: read on a pipe nothing
# writes is a sleep, and the processes it knows are looked up by PID; two
# pgreps and a sleep every 3 s were a process a second (October 21).
exec {pause}<> <(:)
nap() { read -r -t "$1" -u "$pause" || true; }
exec 9>"$runtime/omarchy-mobile-shell-watchdog.lock"
flock -n 9 || exit 0
# Nothing this starts may keep the lock (9>&- below): a shell started here
# would hold it for its whole life, and a leftover sleep for a moment.
config=${XDG_CONFIG_HOME:-$HOME/.config}/quickshell/omarchy-mobile/shell.qml
helpers='^(/bin/|/usr/bin/)?(dbus-monitor|nmcli monitor|udevadm monitor|pactl subscribe|wl-paste --watch|monitor-sensor)|/\.local/bin/omarchy-mobile-'
stop_helpers() {
    local sid=$1 pid s args
    while read -r pid s args; do
        [[ $s == "$sid" && $args =~ $helpers ]] && kill "$pid" 2>/dev/null && echo "  stopped $pid: $args"
    done < <(ps -eo pid=,sid=,args= 9>&-)
}
is_hyprland() {
    local comm
    [[ -n $1 ]] && read -r comm 2>/dev/null < "/proc/$1/comm" && [[ $comm == Hyprland ]]
}
is_shell() {
    local args
    [[ -n $1 ]] && mapfile -d '' args 2>/dev/null < "/proc/$1/cmdline" &&
        [[ "${args[*]}" == "quickshell -n -d -p $config" ]]
}
missing=0
shell=
hyprland=
while nap 3; do
    is_hyprland "$hyprland" || hyprland=$(pgrep -o -x Hyprland 9>&-) || exit 0
    if is_shell "$shell" || { pid=$(pgrep -o -f "^quickshell -n -d -p $config\$" 9>&-) && shell=$pid; }; then
        missing=0
        continue
    fi
    missing=$((missing + 1))
    (( missing < 2 )) && continue
    echo "$(date -Is) the shell is not running; starting it"
    if [[ -n $shell ]]; then
        # Quickshell relaunches a crashed shell in place: the same PID, with
        # only the binary for a command line, which the match above misses.
        # Left running, two shells draw (October 2), so it goes too.
        [[ $(cat "/proc/$shell/comm" 2>/dev/null) == quickshell ]] && kill "$shell" 2>/dev/null &&
            echo "  stopped $shell: the shell Quickshell relaunched after a crash"
        stop_helpers "$shell"
    fi
    "$HOME/.local/bin/omarchy-mobile-session" launch </dev/null >/dev/null 2>&1 9>&- ||
        echo "$(date -Is) starting the shell failed"
    missing=0
done
