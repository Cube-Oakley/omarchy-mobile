// Stand-in for the Quickshell singleton when running pure Qt input tests.
pragma Singleton
import QtQuick

QtObject {
    readonly property string fontFamily: "monospace"
    readonly property color surface: "#24283b"
    readonly property color foreground: "#c0caf5"
    readonly property color secondary: "#a9b1d6"
    readonly property color accent: "#7aa2f7"
    readonly property color selection: "#292e42"
    readonly property color muted: "#414868"

    function radius(size) { return size; }
}
