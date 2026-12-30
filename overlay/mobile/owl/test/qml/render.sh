#!/bin/sh
# Draws OWL widgets through the QML renderer, offscreen, with fake data (render.qml), and fails on a
# widget that doesn't lay out, an engine error, or any warning QML prints (a TypeError in a binding,
# a binding loop, a missing type):
#   overlay/mobile/owl/test/qml/render.sh [--shots DIR] [--dump] [FILE.owl ...]
# Without files it draws the widgets the shell ships (owl/widgets/). --shots saves each tile (and
# its screen) as a PNG; --dump prints every node's geometry. Then reverse.qml: a reversed list keeps
# its end in view; and drag.qml: a list keeps the drags it can follow from the home screen.
here=$(cd "$(dirname "$0")" && pwd)
args=""
files=0
while [ $# -gt 0 ]; do
    case $1 in
        --shots) mkdir -p "$2" && args="$args --shots $(cd "$2" && pwd)"; shift 2 ;;
        --dump) args="$args --dump"; shift ;;
        *) args="$args $(realpath "$1")"; files=$((files + 1)); shift ;;
    esac
done
[ "$files" -gt 0 ] || args="$args $(realpath "$here"/../../widgets/*.owl | tr '\n' ' ')"
# shellcheck disable=SC2086
out=$(QML_XHR_ALLOW_FILE_READ=1 QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 \
    /usr/lib/qt6/bin/qml "$here/render.qml" -- $args 2>&1)
status=$?
# A reversed lazy list keeping its end in view as its rows change (reverse.qml).
more=$(QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 timeout 60 /usr/lib/qt6/bin/qml "$here/reverse.qml" 2>&1) || status=1
out="$out
$more"
# Touch drags on a scrolling list under a parent that wants vertical drags too (drag.qml).
more=$(QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 timeout 60 /usr/lib/qt6/bin/qml "$here/drag.qml" 2>&1) || status=1
out="$out
$more"
printf '%s\n' "$out"
# A Terminal tile's live terminal (OwlTerminal.qml) needs Quickshell and
# qmltermwidget, which this runner lacks: the tile falls back to its card.
if printf '%s\n' "$out" | grep -v -E 'OwlTerminal\.qml:[0-9]+:[0-9]+: module "[^"]+" (plugin "[^"]+" not found|is not installed)' \
        | grep -E '\.(qml|js|mjs):[0-9]+|TypeError|ReferenceError|[Bb]inding loop|is not a type' >/dev/null; then
    echo "render: QML printed warnings (above)" >&2
    exit 1
fi
exit $status
