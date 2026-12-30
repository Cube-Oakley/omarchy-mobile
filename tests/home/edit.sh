#!/bin/sh
# Runs the real HomeScreen in an offscreen Quickshell (edit.qml) and edits it with synthetic touches, as a finger
# would: carrying apps (nothing else may move while one is carried, and a dropped tile takes its cell at once),
# folders (an app dropped on another, opened, renamed, an app carried out until one is left), resizing a widget by
# its handles (its sizes, the grid and other tiles respected, the size saved), a long press that lifts and carries
# an app without paging, 10 rows, and an old version 1 home.json. Everything runs in a staged copy of the shell's
# folder under a temporary HOME and XDG dirs (the laptop's own are never read or written), and fails on any QML
# warning:
#   tests/home/edit.sh [--shots DIR] [--framed]
# With --shots it also saves the home screen at 4x6, 5x8 and 6x10, names on and off, in the style asked for.
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
mobile=$repo/overlay/mobile
shots=""
style=classic
while [ $# -gt 0 ]; do
    case $1 in
        --shots) mkdir -p "$2" && shots=$(cd "$2" && pwd); shift 2 ;;
        --framed) style=framed; shift ;;
        *) echo "usage: $0 [--shots DIR] [--framed]" >&2; exit 2 ;;
    esac
done
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cfg=$T/config/quickshell/omarchy-mobile
kit=$T/data/omarchy-mobile/qml/OmarchyMobile
mkdir -p "$cfg/owl" "$kit" "$T/data/omarchy-mobile/widgets" "$T/data/omarchy-mobile/owl-widgets" \
    "$T/config/omalauncher/widgets" "$T/data/applications" "$T/dirs/applications" "$T/home/.local/bin" \
    "$T/state/omarchy-mobile" "$T/config/omarchy-mobile" "$T/cache" "$T/run"
chmod 700 "$T/run"
# The shell's folder and its kit as install.sh lays them out, with a MobileStatus that runs nothing.
cp "$mobile"/*.qml "$mobile"/*.js "$mobile/qmldir" "$cfg/"
cp "$mobile"/owl/*.qml "$mobile"/owl/*.js "$mobile/owl/owl.mjs" "$cfg/owl/"
cp "$mobile/owl/test/qml/MobileStatusStub.qml" "$cfg/MobileStatus.qml"
cp "$here/edit.qml" "$cfg/harness.qml"
cp "$mobile/MobileTheme.qml" "$mobile/TouchButton.qml" "$mobile/TouchTextField.qml" "$mobile/DetailRow.qml" \
    "$mobile/Avatar.qml" "$mobile"/kit/*.qml "$mobile/kit/qmldir" "$kit/"
cp -r "$mobile/widgets/clock" "$mobile/widgets/system" "$T/data/omarchy-mobile/widgets/"
cp "$mobile/owl/widgets/10-today.owl" "$T/data/omarchy-mobile/owl-widgets/"
# A plugin that comes in two sizes only (no minSize).
mkdir -p "$T/data/omarchy-mobile/widgets/fixed"
printf '{"id":"fixed","name":"Fixed","sizes":[[2,1],[2,4]]}\n' > "$T/data/omarchy-mobile/widgets/fixed/manifest.json"
printf 'import QtQuick\nRectangle { property var host; property bool active; property int spanX; property int spanY; color: "#334" }\n' \
    > "$T/data/omarchy-mobile/widgets/fixed/Widget.qml"
install -m755 "$mobile/app.py" "$T/home/.local/bin/omarchy-mobile-app"
# A version 1 home.json, as the phones have them.
cat > "$T/config/omarchy-mobile/home.json" <<'JSON'
{"version":1,"columns":6,"rows":8,"transition":"slide","labels":true,"iconScale":1,"agent":"wisp","pages":[{"uid":"p0","items":[
 {"uid":"clock","type":"widget","widget":"clock","col":0,"row":0,"w":4,"h":2},
 {"uid":"today","type":"widget","widget":"owl:10-today.owl","col":0,"row":2,"w":2,"h":2},
 {"uid":"a1","type":"app","app":"a1","col":0,"row":5,"w":1,"h":1},
 {"uid":"a2","type":"app","app":"a2","col":1,"row":5,"w":1,"h":1},
 {"uid":"a3","type":"app","app":"a3","col":2,"row":5,"w":1,"h":1},
 {"uid":"a4","type":"app","app":"a4","col":3,"row":5,"w":1,"h":1},
 {"uid":"a5","type":"app","app":"a5","col":5,"row":7,"w":1,"h":1},
 {"uid":"fixed","type":"widget","widget":"fixed","col":4,"row":0,"w":2,"h":1}]}]}
JSON
printf '{"name":"tokyo-night","colors":{"background":"#1a1b26","foreground":"#a9b1d6","bright_foreground":"#c0caf5","accent":"#7aa2f7","lighter_background":"#24283b","muted":"#414868","dark_foreground":"#565f89","red":"#f7768e","green":"#9ece6a"},"themes":[],"device":{},"homeStyle":"%s","homeIcons":"color"}\n' "$style" \
    > "$T/state/omarchy-mobile/palette.json"
net=""
unshare -rn true 2>/dev/null && net="unshare -rn"
out=$(env -u HYPRLAND_INSTANCE_SIGNATURE -u WAYLAND_DISPLAY -u DISPLAY -u QT_QPA_PLATFORMTHEME -u QT_STYLE_OVERRIDE \
    HOME="$T/home" XDG_CONFIG_HOME="$T/config" XDG_DATA_HOME="$T/data" XDG_STATE_HOME="$T/state" \
    XDG_CACHE_HOME="$T/cache" XDG_RUNTIME_DIR="$T/run" XDG_DATA_DIRS="$T/dirs" XDG_CONFIG_DIRS="$T/config" \
    QML_IMPORT_PATH="$T/data/omarchy-mobile/qml" QML2_IMPORT_PATH="$T/data/omarchy-mobile/qml" \
    DBUS_SESSION_BUS_ADDRESS="unix:path=$T/run/no-bus" DBUS_SYSTEM_BUS_ADDRESS="unix:path=$T/run/no-bus" \
    QT_QPA_PLATFORM=offscreen HOME_SHOTS="$shots" HOME_STYLE="$style" HOME_FILE="$T/config/omarchy-mobile/home.json" \
    $net /usr/bin/quickshell --no-color -p "$cfg/harness.qml" 2>&1)
status=$?
printf '%s\n' "$out" | grep -v -E '^ *(INFO|DEBUG)?:? *(Launching config|Shell ID|Saving logs|Configuration Loaded)' \
    | sed -e 's/^ *DEBUG qml: //'
if printf '%s\n' "$out" | grep -E 'ERROR|\.(qml|js|mjs)(:|\[)[0-9]+|TypeError|ReferenceError|[Bb]inding loop|is not a type|is not a function' \
        | grep -v -E 'Failed to start IPC|Cannot load font' >/dev/null; then
    echo "home edit: QML printed warnings (above)" >&2
    exit 1
fi
exit $status
