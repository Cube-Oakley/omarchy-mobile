import QtQuick

// What a widget, face or app shows instead of running while a package its
// `requires` names isn't installed, as omalauncher's tile does: "needs jq"
// and an install button (pacman in a terminal; nothing installs on its own).
Item {
    id: needs
    property var owl: null
    property var colors: ({ foreground: "#a9b1d6", muted: "#565f89", accent: "#7aa2f7" })
    property string fontFamily: "monospace"
    // omalauncher's corner style: 0 edge, 0.5 soft, 1 round.
    property real corners: 1
    visible: !!owl && owl.error === "" && owl.missing.length > 0

    Column {
        anchors.centerIn: parent
        width: Math.min(parent.width - 16, 280)
        spacing: 10
        Text {
            width: parent.width
            text: needs.owl ? "needs " + needs.owl.missing.join(", ") : ""
            color: needs.colors.foreground
            font.family: needs.fontFamily
            font.pixelSize: 13
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            maximumLineCount: 3
            elide: Text.ElideRight
        }
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: label.implicitWidth + 28
            height: 34
            radius: 8 * needs.corners
            color: "transparent"
            border.width: 1
            border.color: needs.colors.accent
            opacity: install.pressed ? 0.6 : 1
            Text {
                id: label
                anchors.centerIn: parent
                text: "install"
                color: needs.colors.accent
                font.family: needs.fontFamily
                font.pixelSize: 13
            }
            TapHandler { id: install; onTapped: needs.owl.installRequired() }
        }
    }
}
