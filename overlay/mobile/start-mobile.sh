#!/usr/bin/env bash
set -euo pipefail
# Desktop Exec entries use user-installed commands, including webapp helpers.
# The bring-up initramfs supplies only system directories in PATH.
# mise's shims: the tools it installs (coding agents, node) for everything
# the session starts, as on Omarchy.
export PATH="$HOME/.local/bin:$HOME/.local/share/mise/shims:/usr/local/bin:$PATH"
export QML_IMPORT_PATH="${XDG_DATA_HOME:-$HOME/.local/share}/omarchy-mobile/qml${QML_IMPORT_PATH:+:$QML_IMPORT_PATH}"
export QML2_IMPORT_PATH="$QML_IMPORT_PATH${QML2_IMPORT_PATH:+:$QML2_IMPORT_PATH}"
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
config=${XDG_CONFIG_HOME:-$HOME/.config}
shell_config="$config/quickshell/omarchy-mobile/shell.qml"
# Desktop launchers should inherit WAYLAND_DISPLAY from the session. The
# OnePlus bootstrap wrapper supplies it for its initramfs/chroot environment.
: "${WAYLAND_DISPLAY:?Launch from a Wayland session}"
if [[ -z ${HYPRLAND_INSTANCE_SIGNATURE:-} ]]; then
    # The instance that answers: a Hyprland stopped with a signal leaves its
    # directory and socket behind (October 7: a restarted session's shell
    # took the dead one and lost workspaces and windows).
    for socket in "$XDG_RUNTIME_DIR"/hypr/*/.socket.sock; do
        [[ -S $socket ]] || continue
        instance=${socket%/.socket.sock}
        HYPRLAND_INSTANCE_SIGNATURE=${instance##*/} hyprctl version >/dev/null 2>&1 || continue
        export HYPRLAND_INSTANCE_SIGNATURE=${instance##*/}
        break
    done
    [[ -n ${HYPRLAND_INSTANCE_SIGNATURE:-} ]] || exit 1
fi
# Chroot/embedded sessions may lack a user bus. Reuse normal desktop buses;
# create one at the standard runtime path only for a standalone mobile launch.
if [[ ${1:-prepare} == launch && -z ${DBUS_SESSION_BUS_ADDRESS:-} ]]; then
    if [[ ! -S "$XDG_RUNTIME_DIR/bus" ]]; then
        dbus-daemon --session --address="unix:path=$XDG_RUNTIME_DIR/bus" --fork --nopidfile
    fi
    export DBUS_SESSION_BUS_ADDRESS="unix:path=$XDG_RUNTIME_DIR/bus"
fi
if [[ ${1:-prepare} == launch ]]; then
    # Opts in only when the separate, version-matched Kitty touch backend is installed.
    export KITTY_MOBILE_TOUCH=1
    exec quickshell -n -d -p "$shell_config"
fi
"$HOME/.local/bin/omarchy-mobile-theme" sync >/dev/null
# Start the shell again if it ever exits (one watchdog per session).
state=${XDG_STATE_HOME:-$HOME/.local/state}/omarchy-mobile
mkdir -p "$state"
# Android's session (Waydroid) draws through the compositor it started
# under: one that outlived a compositor restart has no display (its
# hwcomposer cannot open the Wayland socket and every Android app opens and
# closes at once; October 20, after a GPU hang took Hyprland down). So when
# it is older than this compositor it starts again, and once booted goes to
# sleep unless one of its apps is in front (it boots awake, and the shell
# asks only on changes).
if command -v waydroid >/dev/null; then
    android=$(pgrep -u "$(id -u)" -o -f '^python3 /usr/bin/waydroid session start$' || true)
    compositor=$(pgrep -u "$(id -u)" -n -x Hyprland || true)
    if [[ -n $android && -n $compositor ]] &&
        (( $(ps -o etimes= -p "$android") > $(ps -o etimes= -p "$compositor") )); then
        (
            waydroid session stop >/dev/null 2>&1 || true
            sleep 2
            setsid -f waydroid session start </dev/null >/dev/null 2>&1
            sleep 60
            front=$(hyprctl activewindow -j 2>/dev/null | python3 -c 'import json, sys; print(json.load(sys.stdin).get("class", ""))' 2>/dev/null || true)
            fifo=$XDG_RUNTIME_DIR/omarchy-mobile/android-power
            [[ $front == waydroid.* || ! -p $fifo ]] || timeout 2 sh -c 'printf "asleep\n" > "$1"' power "$fifo" || true
        ) </dev/null >>"$state/android-restart.log" 2>&1 &
    fi
fi
setsid "$HOME/.local/bin/omarchy-mobile-shell-watchdog" </dev/null >>"$state/shell-watchdog.log" 2>&1 &
# herdr (herdr.dev), where it is installed: its server from the start, for
# the coding agents it keeps and the herdr widget's own workspaces.
if command -v herdr >/dev/null && ! herdr status 2>/dev/null | grep -q 'status: running'; then
    setsid -f herdr server </dev/null >/dev/null 2>&1
fi
# What plays (MPRIS: the browser, Android, music apps) for Bluetooth: a car
# or headphones see the track and its progress and its buttons control it
# (BlueZ's mpris-proxy, the AVRCP target).
if command -v mpris-proxy >/dev/null && ! pgrep -u "$(id -u)" -x mpris-proxy >/dev/null; then
    setsid -f mpris-proxy </dev/null >>"$state/mpris-proxy.log" 2>&1
fi
# The artwork too (AVRCP 1.6 cover art: a BlueZ obexd with the bip_avrcp
# plugin, as built for the OnePlus 13): obexd with that plugin alone, which
# serves only the file a player names as its art, read-only.
obexd=/usr/lib/bluetooth/obexd
if [[ -x $obexd ]] && grep -qa bip_avrcp "$obexd" && ! pgrep -u "$(id -u)" -x obexd >/dev/null; then
    setsid -f "$obexd" -n -p bluetooth,bip_avrcp </dev/null >>"$state/obexd.log" 2>&1
fi
# The account's own background programs: each executable file in
# ~/.config/omarchy-mobile/autostart, started once with the session (an
# app's helper, such as a phone-key accessory's), its output in the state
# directory. Each runs under a lock in the runtime directory: this script
# runs again when the session restarts after a compositor crash, and the
# first copy lives on (October 20: two phone-key helpers fought over the
# car's connection and the car stopped opening).
for program in "$config/omarchy-mobile/autostart"/*; do
    [[ -f $program && -x $program ]] || continue
    setsid -f flock -n "${XDG_RUNTIME_DIR:-/tmp}/autostart-${program##*/}.lock" "$program" \
        </dev/null >>"$state/autostart-${program##*/}.log" 2>&1
done
if [[ -x "$config/omarchy-mobile/session-prepare" ]]; then
    "$config/omarchy-mobile/session-prepare"
else
    # A standard Hyprland session sources ~/.config/hypr/mobile.lua itself.
    hyprctl reload
fi
errors=$(hyprctl configerrors)
[[ -z ${errors//[[:space:]]/} ]] || { printf '%s\n' "$errors" >&2; exit 1; }
