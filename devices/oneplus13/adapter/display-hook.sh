#!/bin/bash
# The shell's display hook on the OnePlus 13 (~/.config/omarchy-mobile/display-hook,
# called by omarchy-mobile-display): on | off | ambient | ambient-exit as the
# screen lights or goes dark. Root's: the desktop's account runs it through
# oneplus13-root (session/, devices/oneplus13/docs/user-session.md).
#
# Dark (off, ambient): the touchscreen is inhibited. oneplus13-tcm then turns
# its attention interrupt off and puts the S3910 into deep sleep; lit (on,
# ambient-exit) opens it again, which wakes the chip and rezeroes its baseline
# (the vendor resume path). Ambient is dark for touch, as on the Pixel.
# When the always-on display shows the fingerprint sensor (Settings →
# Security; the shell writes 1 to $XDG_RUNTIME_DIR/omarchy-mobile-ambient-touch),
# the chip senses gestures there instead of sleeping (oneplus13-tcm
# aod_gestures): a finger held on the sensor and a double tap come as keys,
# and wake the phone from its sleep under the clock. Left fully on instead
# (October 19, first try), the chip sensed nothing while the phone slept.
# Face down or in a pocket the clock goes off (ambient-sleep: off here), and
# the gestures with it.
#
# ambient is the always-on display once its clock shows: the panel's own AOD
# (idle) mode at the low AOD brightness, the ambient parameter of whichever
# display driver runs (the bootloader-scanout module or mainline's panel
# driver). on, ambient-exit and off leave it (the panel wakes from sleep in
# normal mode).
set -uo pipefail
NAME='OnePlus 13 S3910 native touch'
AMBIENT=/sys/module/oneplus13_scanout/parameters/ambient
[[ -e $AMBIENT ]] || AMBIENT=/sys/module/panel_oneplus_aa569/parameters/ambient
# The clock's fade-in (AmbientDisplay.qml, 300 ms) ends before AOD freezes it.
AMBIENT_SETTLE=0.6
# AOD low: 10 nit (2: high, 50 nit).
AMBIENT_LEVEL=1

touch_inhibited() {
    local d
    for d in /sys/class/input/input*; do
        [[ $(cat "$d/name" 2>/dev/null) == "$NAME" ]] || continue
        [[ $(cat "$d/inhibited") == "$1" ]] || echo "$1" > "$d/inhibited"
    done
}

ambient() {
    [[ -w $AMBIENT ]] && echo "$1" >"$AMBIENT" 2>/dev/null
}

ambient_touch() {
    [[ $(cat "${XDG_RUNTIME_DIR:-/run/user/0}/omarchy-mobile-ambient-touch" 2>/dev/null) == 1 ]]
}

GESTURES=/sys/bus/spi/drivers/oneplus13-tcm/spi0.0/aod_gestures
gestures() {
    [[ -w $GESTURES ]] && echo "$1" >"$GESTURES" 2>/dev/null
}

# Wi-Fi again once the screen lights, when a sleep turned it off to keep
# Android's connections on mobile data or parked the chip off a network (the
# suspend adapter's --wifi-back, in the background: it boots the chip, waits
# for the network and moves them back).
wifi_back() {
    # The screen lit: the dark stretch the adapter counts (WIFI_IDLE_FOR) ends.
    rm -f /run/oneplus13-dark-since
    [[ -e /run/oneplus13-sleep-wifi || -e /run/oneplus13-wifi-parked ]] || return 0
    local adapter=/usr/local/lib/omarchy-mobile/oneplus13/suspend.py
    [[ -f $adapter ]] || adapter=$HOME/.config/omarchy-mobile/suspend
    setsid -f python3 "$adapter" --wifi-back >/dev/null 2>&1 </dev/null
}

# The helper starts on, off and ambient in the background (through pkexec,
# whose delay varies), so two of them can run out of order: an ambient whose
# settle outlasted the next off left the panel in AOD with the display off,
# and the next suspend came straight back (October 19); a late off could
# leave touch inhibited on a lit screen. They apply the state the helper
# wrote last (its screen file), one at a time; ambient-exit, which the
# helper waits for before the clock fades, is applied as asked.
state_file=${XDG_RUNTIME_DIR:-/run/user/0}/omarchy-mobile/screen
exec 9>/run/oneplus13-display-hook.lock
wanted() {
    local state
    state=$(cat "$state_file" 2>/dev/null) || true
    case $state in on|off|ambient) echo "$state" ;; *) echo "$1" ;; esac
}

case ${1:-} in
    on|off|ambient) ;;
    ambient-exit) flock 9; ambient 0; touch_inhibited 0; gestures 0; exit 0 ;;
    *) echo 'Usage: display-hook on|off|ambient|ambient-exit' >&2; exit 2 ;;
esac
flock 9
case $(wanted "$1") in
    on) ambient 0; touch_inhibited 0; gestures 0; flock -u 9; wifi_back ;;
    off) gestures 0; touch_inhibited 1; ambient 0 ;;
    ambient)
        # Before the touchscreen closes, so it goes straight to gestures.
        if ambient_touch; then gestures 1; else gestures 0; fi
        touch_inhibited 1
        flock -u 9
        sleep "$AMBIENT_SETTLE"
        flock 9
        [[ $(wanted ambient) == ambient ]] && ambient "$AMBIENT_LEVEL"
        ;;
esac
exit 0
