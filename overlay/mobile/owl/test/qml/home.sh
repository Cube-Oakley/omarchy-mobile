#!/bin/sh
# Runs the real HomeScreen with its OWL catalog in an offscreen Quickshell (home.qml): faces as pages left of the
# first, what they tell the status bar, the probe face's notifications, alarm, recent apps, screen and Back, a
# field and the keyboard, edit mode from a face, a widget whose package is missing, and the drawer entries the
# catalog writes for apps. Everything runs in a staged copy of the shell's folder under a temporary HOME and XDG
# dirs (the laptop's own are never read or written), without network where unshare allows, and fails on any QML
# warning:
#   overlay/mobile/owl/test/qml/home.sh [--shots DIR] [FACE.owl ...]
# Without faces it takes omalauncher's example faces from out/omalauncher (when it's there) and the probe face.
here=$(cd "$(dirname "$0")" && pwd)
owl=$(cd "$here/../.." && pwd)
mobile=$(cd "$owl/.." && pwd)
repo=$(cd "$mobile/../.." && pwd)
shots=""
faces=""
while [ $# -gt 0 ]; do
    case $1 in
        --shots) mkdir -p "$2" && shots=$(cd "$2" && pwd); shift 2 ;;
        *) faces="$faces $(realpath "$1")"; shift ;;
    esac
done
if [ -z "$faces" ]; then
    for f in "$repo"/out/omalauncher/app/src/main/assets/widgets/examples/0[0-3]-*.owl; do
        [ -f "$f" ] && faces="$faces $f"
    done
fi
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cfg=$T/config/quickshell/omarchy-mobile
shipped=$T/data/omarchy-mobile/owl-widgets
mine=$T/config/omalauncher/widgets
mkdir -p "$cfg/owl" "$shipped" "$mine" "$T/data/applications" "$T/dirs/applications" "$T/home/.local/bin" \
    "$T/state/omarchy-mobile" "$T/config/omarchy-mobile" "$T/cache" "$T/run"
chmod 700 "$T/run"
# The shell's folder as install.sh lays it out, with a MobileStatus that runs nothing.
cp "$mobile"/*.qml "$mobile/qmldir" "$cfg/"
cp "$owl"/*.qml "$owl"/*.js "$owl/owl.mjs" "$cfg/owl/"
cp "$here/MobileStatusStub.qml" "$cfg/MobileStatus.qml"
cp "$here/home.qml" "$cfg/harness.qml"
cp "$owl/test/fake.mjs" "$cfg/fake.mjs"
install -m755 "$mobile/app.py" "$T/home/.local/bin/omarchy-mobile-app"
# The faces in the shipped folder, the probe face, the needs widget and two apps in omalauncher's.
expected=""
for f in $faces; do cp "$f" "$shipped/"; expected="$expected $(basename "$f")"; done
cp "$owl/test/fixtures/face-probe.owl" "$owl/test/fixtures/widget-needs.owl" "$owl/test/fixtures/app-notes.owl" \
    "$owl/test/fixtures/app-probe.owl" "$mine/"
expected="$expected face-probe.owl"
# Page 1 holds the needs widget; the theme is Tokyo Night; two desktop entries stand in for installed apps.
printf '{"version":1,"columns":4,"rows":6,"pages":[{"uid":"p0","items":[{"uid":"n","type":"widget","widget":"owl:widget-needs.owl","col":0,"row":0,"w":4,"h":2}]}]}\n' \
    > "$T/config/omarchy-mobile/home.json"
printf '{"name":"tokyo-night","colors":{"background":"#1a1b26","foreground":"#a9b1d6","bright_foreground":"#c0caf5","accent":"#7aa2f7","lighter_background":"#24283b","muted":"#414868","dark_foreground":"#565f89","color0":"#15161e","color8":"#414868","red":"#f7768e","green":"#9ece6a","yellow":"#e0af68","blue":"#7aa2f7","magenta":"#bb9af7","cyan":"#7dcfff"},"themes":[],"device":{}}\n' \
    > "$T/state/omarchy-mobile/palette.json"
printf '[Desktop Entry]\nType=Application\nName=Clock\nExec=true\n' > "$T/dirs/applications/clock.desktop"
printf '[Desktop Entry]\nType=Application\nName=Test Clock\nExec=true\n' > "$T/dirs/applications/owl-test-clock.desktop"
net=""
unshare -rn true 2>/dev/null && net="unshare -rn"
# shellcheck disable=SC2086
out=$(env -u HYPRLAND_INSTANCE_SIGNATURE -u WAYLAND_DISPLAY -u DISPLAY -u QT_QPA_PLATFORMTHEME -u QT_STYLE_OVERRIDE \
    HOME="$T/home" XDG_CONFIG_HOME="$T/config" XDG_DATA_HOME="$T/data" XDG_STATE_HOME="$T/state" \
    XDG_CACHE_HOME="$T/cache" XDG_RUNTIME_DIR="$T/run" XDG_DATA_DIRS="$T/dirs" XDG_CONFIG_DIRS="$T/config" \
    DBUS_SESSION_BUS_ADDRESS="unix:path=$T/run/no-bus" DBUS_SYSTEM_BUS_ADDRESS="unix:path=$T/run/no-bus" \
    QT_QPA_PLATFORM=offscreen OWL_SHOTS="$shots" OWL_FACES="$(echo $expected)" \
    $net /usr/bin/quickshell --no-color -p "$cfg/harness.qml" 2>&1)
status=$?
printf '%s\n' "$out" | grep -v -E '^ *(INFO|DEBUG)?:? *(Launching config|Shell ID|Saving logs|Configuration Loaded)' \
    | sed -e 's/^ *DEBUG qml: //'
# The catalog's drawer entries for the two apps, with the probe's icon in the theme's accent.
for app in owl-app-notes owl-app-probe; do
    if [ ! -f "$T/data/applications/$app.desktop" ]; then echo "FAIL no drawer entry $app"; status=1; fi
done
if ! grep -l '#7aa2f7' "$T"/data/omarchy-mobile/owl-icons/owl-app-probe-*.svg >/dev/null 2>&1; then
    echo "FAIL the probe app's icon isn't in the accent"; status=1
fi
# A font from the web can't load without network; anything else QML says is a failure.
if printf '%s\n' "$out" | grep -E 'ERROR|\.(qml|js|mjs)(:|\[)[0-9]+|TypeError|ReferenceError|[Bb]inding loop|is not a type|is not a function' \
        | grep -v -E 'Failed to start IPC|Cannot load font' >/dev/null; then
    echo "home: QML printed warnings (above)" >&2
    exit 1
fi
exit $status
