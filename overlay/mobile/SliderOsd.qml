import QtQuick
import Quickshell
import Quickshell.Wayland

// Where the alert slider went (Ring, Vibrate or Silent), shown for a moment
// near the slider at the phone's top left, as OnePlus's own does and as the
// volume keys show their level. It takes no touches.
PanelWindow {
    id: osd
    property string position: ""
    property bool shown: false
    function show(where) {
        position = where;
        shown = true;
        hide.restart();
    }
    readonly property var modes: ({
        ring: { icon: "\u{F009A}", label: "Ring" },
        vibrate: { icon: "\u{F0566}", label: "Vibrate" },
        silent: { icon: "\u{F009B}", label: "Silent" }
    })
    readonly property var mode: modes[position] || modes.ring

    visible: shown || pill.opacity > 0
    anchors { top: true; left: true }
    // Below the status bar, beside the slider on the left edge.
    margins { top: 110; left: 12 }
    implicitWidth: pill.width
    implicitHeight: pill.height
    exclusionMode: ExclusionMode.Ignore
    color: "transparent"
    mask: Region {}
    WlrLayershell.layer: WlrLayer.Overlay
    WlrLayershell.namespace: "omarchy-mobile-slider"
    WlrLayershell.keyboardFocus: WlrKeyboardFocus.None

    Timer { id: hide; interval: 1800; onTriggered: osd.shown = false }
    Rectangle {
        id: pill
        width: row.implicitWidth + 36
        height: 52
        radius: MobileTheme.radius(26)
        color: MobileTheme.surface
        border.color: MobileTheme.muted
        opacity: osd.shown ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 180 } }
        Row {
            id: row
            anchors.centerIn: parent
            spacing: 10
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: osd.mode.icon
                color: osd.position === "ring" ? MobileTheme.accent : MobileTheme.foreground
                font.family: MobileTheme.fontFamily
                font.pixelSize: 22
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: osd.mode.label
                color: MobileTheme.foreground
                font.family: MobileTheme.fontFamily
                font.pixelSize: 16
            }
        }
    }
}
