import QtQuick
import QtQuick.Effects
import Quickshell

// An app's icon at full size: the icon theme's own picture (Yaru's are
// shaped and coloured, 512 px), drawn from the large source so it stays sharp
// at the phone's 3x scale. An app without one gets its initial on a tile in
// the theme's accent. In the framed home style (after omalauncher) the icon
// sits inset on a glass tile with a thin outline, in colour or tinted with
// the accent.
Item {
    id: appIcon
    property string icon: ""
    property string name: ""
    property bool pressed: false
    // The home screen and the drawer set these; elsewhere icons stay plain.
    property bool framed: false
    property bool mono: false
    readonly property bool found: picture.status === Image.Ready
    readonly property string source: {
        if (!icon) return "";
        if (icon.startsWith("/")) return "file://" + icon;
        if (icon.indexOf("://") > 0) return icon;
        return Quickshell.iconPath(icon, true);
    }
    implicitWidth: 64
    implicitHeight: 64
    scale: pressed ? 0.9 : 1
    Behavior on scale { NumberAnimation { duration: 90; easing.type: Easing.OutQuad } }

    Rectangle {
        visible: appIcon.framed
        anchors.fill: parent
        radius: MobileTheme.radius(parent.width * 0.16)
        color: MobileTheme.glass
        border.width: Math.max(1, Math.round(parent.width / 36))
        border.color: appIcon.pressed ? MobileTheme.accent : MobileTheme.outline
    }
    Image {
        id: picture
        anchors.fill: parent
        anchors.margins: appIcon.framed ? parent.width * 0.2 : 0
        source: appIcon.source
        sourceSize: Qt.size(Math.ceil(appIcon.width * 3), Math.ceil(appIcon.height * 3))
        fillMode: Image.PreserveAspectFit
        smooth: true
        mipmap: true
        // In the background: the drawer's 512 px icons would stall the GUI
        // thread. (Notification icons load on the GUI thread; see
        // NotificationIcon.qml.)
        asynchronous: true
        // Tinted, the picture is only the effect's source. (As a layer.effect
        // on the picture itself, dozens of drawer icons crashed the shell at
        // start: a scale change recursed through them, October 15.)
        visible: !tint.visible
    }
    // Tinted: the icon's shading kept, its colour the accent's.
    MultiEffect {
        id: tint
        visible: appIcon.mono && appIcon.found
        anchors.fill: picture
        source: visible ? picture : null
        colorization: 1.0
        colorizationColor: MobileTheme.accent
    }
    Rectangle {
        visible: !appIcon.found
        anchors.fill: parent
        anchors.margins: appIcon.framed ? parent.width * 0.2 : parent.width * 0.04
        radius: MobileTheme.radius(width * 0.26)
        gradient: Gradient {
            GradientStop { position: 0; color: Qt.lighter(MobileTheme.accent, 1.15) }
            GradientStop { position: 1; color: Qt.darker(MobileTheme.accent, 1.45) }
        }
        Text {
            anchors.centerIn: parent
            text: (appIcon.name || "?").substring(0, 1).toUpperCase()
            color: MobileTheme.background
            font.family: MobileTheme.fontFamily
            font.pixelSize: parent.height * 0.5
            font.bold: true
        }
    }
}
