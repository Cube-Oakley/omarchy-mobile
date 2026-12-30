#!/bin/sh
# Opens OWL apps in the real app window (apps/owl/shell.qml) in an offscreen Quickshell, one process per app as
# `omarchy-mobile-app launch owl FILE` starts them (app.qml): each compiles and draws, with its title, edge and Back,
# and a field taking the keys. The window runs from a folder laid out as install.sh lays it (the renderer copied
# beside it, the kit on the import path) under a temporary HOME and XDG dirs, without network where unshare allows,
# and any QML warning fails:
#   overlay/mobile/owl/test/qml/app.sh [--shots DIR] [APP.owl ...]
# Without files it opens omalauncher's example apps (test/fixtures/app-*.owl, from its README) and the probe app.
here=$(cd "$(dirname "$0")" && pwd)
owl=$(cd "$here/../.." && pwd)
mobile=$(cd "$owl/.." && pwd)
shots=""
apps=""
while [ $# -gt 0 ]; do
    case $1 in
        --shots) mkdir -p "$2" && shots=$(cd "$2" && pwd); shift 2 ;;
        *) apps="$apps $(realpath "$1")"; shift ;;
    esac
done
[ -n "$apps" ] || apps=$(ls "$owl"/test/fixtures/app-*.owl)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
window=$T/config/quickshell/omarchy-mobile-apps/owl
kit=$T/data/omarchy-mobile/qml/OmarchyMobile
shipped=$T/data/omarchy-mobile/owl-widgets
mkdir -p "$window/owl" "$kit" "$shipped" "$T/data/omarchy-mobile/apps/owl" "$T/dirs/applications" \
    "$T/home/.local/bin" "$T/state/omarchy-mobile" "$T/cache" "$T/run"
chmod 700 "$T/run"
# As install.sh installs the window, its renderer and the kit.
cp "$mobile/apps/owl/shell.qml" "$mobile/apps/owl/qmldir" "$mobile/MobileTheme.qml" "$window/"
cp "$owl/OwlRuntime.qml" "$owl/OwlView.qml" "$owl/OwlNode.qml" "$owl/OwlNeeds.qml" "$owl"/*.js "$owl/owl.mjs" "$window/owl/"
cp "$mobile/apps/owl/manifest.json" "$T/data/omarchy-mobile/apps/owl/"
cp "$mobile/MobileTheme.qml" "$mobile/TouchButton.qml" "$mobile/TouchTextField.qml" "$mobile/DetailRow.qml" \
    "$mobile/Avatar.qml" "$mobile"/kit/*.qml "$mobile/kit/qmldir" "$kit/"
cp "$here/app.qml" "$window/harness.qml"
# The helpers it calls, as stand-ins that only say they were called.
printf '#!/bin/sh\necho "$*" >> "%s/keyboard.log"\n' "$T" > "$T/home/.local/bin/omarchy-mobile-keyboard"
printf '#!/bin/sh\necho "{\\"next_alarm\\": null}"\n' > "$T/home/.local/bin/omarchy-mobile-clock"
chmod 755 "$T/home/.local/bin/"*
printf '{"name":"tokyo-night","colors":{"background":"#1a1b26","foreground":"#a9b1d6","bright_foreground":"#c0caf5","accent":"#7aa2f7","lighter_background":"#24283b","muted":"#414868","dark_foreground":"#565f89","color0":"#15161e","color8":"#414868","red":"#f7768e","green":"#9ece6a","yellow":"#e0af68","blue":"#7aa2f7","magenta":"#bb9af7","cyan":"#7dcfff"},"themes":[],"device":{}}\n' \
    > "$T/state/omarchy-mobile/palette.json"
printf '["owl-test-clock"]\n' > "$T/state/omarchy-mobile/recent.json"
printf '[Desktop Entry]\nType=Application\nName=Test Clock\nExec=true\n' > "$T/dirs/applications/owl-test-clock.desktop"
net=""
unshare -rn true 2>/dev/null && net="unshare -rn"
status=0
for app in $apps; do
    cp "$app" "$shipped/"
    file=$shipped/$(basename "$app")
    # shellcheck disable=SC2086
    out=$(env -u HYPRLAND_INSTANCE_SIGNATURE -u WAYLAND_DISPLAY -u DISPLAY -u QT_QPA_PLATFORMTHEME -u QT_STYLE_OVERRIDE \
        HOME="$T/home" XDG_CONFIG_HOME="$T/config" XDG_DATA_HOME="$T/data" XDG_STATE_HOME="$T/state" \
        XDG_CACHE_HOME="$T/cache" XDG_RUNTIME_DIR="$T/run" XDG_DATA_DIRS="$T/dirs" XDG_CONFIG_DIRS="$T/config" \
        DBUS_SESSION_BUS_ADDRESS="unix:path=$T/run/no-bus" DBUS_SYSTEM_BUS_ADDRESS="unix:path=$T/run/no-bus" \
        QML_IMPORT_PATH="$T/data/omarchy-mobile/qml" QML2_IMPORT_PATH="$T/data/omarchy-mobile/qml" \
        QT_QPA_PLATFORM=offscreen OWL_SHOTS="$shots" OMARCHY_MOBILE_APP=owl OMARCHY_MOBILE_APP_ARG="$file" \
        $net timeout 60 /usr/bin/quickshell --no-color -p "$window/harness.qml" 2>&1) || status=1
    [ -n "$OWL_DEBUG" ] && printf "%s\n" "$out"
    printf '%s\n' "$out" | sed -e 's/^ *DEBUG qml: //' | grep -E '^(ok|FAIL) |^OWL app'
    # Network can't reach an image or a request here; anything else QML says is a failure.
    if printf '%s\n' "$out" | grep -E 'ERROR|\.(qml|js|mjs)(:|\[)[0-9]+|TypeError|ReferenceError|[Bb]inding loop|is not a type|is not a function' \
            | grep -v -E 'Failed to start IPC|Cannot load font|Network unreachable' >/dev/null; then
        printf '%s\n' "$out" | grep -v -E 'DEBUG qml: (ok|OWL)'
        echo "app: QML printed warnings for $(basename "$app") (above)" >&2
        status=1
    fi
done
exit $status
