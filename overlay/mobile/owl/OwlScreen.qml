import QtQuick
import ".."

// A widget's or face's screen { }: over the whole home screen, titled, with
// a way back. The home screen keeps a list of the open ones (screenShown),
// so the phone's Back closes the top one. Touches stay in it.
Rectangle {
    id: screenLayer
    // The OwlRuntime it shows, the home screen it opens over (else the item
    // holding it), and the widget's bridge and corner style.
    property var owl: null
    property var host: null
    property Item holder: null
    property var bridge: ({})
    property real corners: 1
    readonly property alias view: screenView

    parent: host || holder
    anchors.fill: parent
    z: 900
    visible: !!owl && owl.screenOpen && owl.screenTree !== null
    color: MobileTheme.background
    function close() { if (owl) owl.screenOpen = false; }
    onVisibleChanged: {
        if (host && host.screenShown) host.screenShown(screenLayer, visible);
        if (!visible) screenView.dropFocus();
    }
    Component.onDestruction: if (visible && host && host.screenShown) host.screenShown(screenLayer, false)

    MouseArea { anchors.fill: parent }
    Item {
        id: titleBar
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: 52
        Text {
            id: back
            // Clear of the left back strip (40 px), which takes touches there on home.
            anchors.left: parent.left
            anchors.leftMargin: 40
            anchors.verticalCenter: parent.verticalCenter
            width: 44
            height: 44
            text: "‹"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: backTap.pressed ? MobileTheme.foreground : MobileTheme.accent
            font.family: MobileTheme.fontFamily
            font.pixelSize: 30
            TapHandler { id: backTap; onTapped: screenLayer.close() }
        }
        Text {
            anchors.left: back.right
            anchors.right: parent.right
            anchors.rightMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            text: screenLayer.owl && screenLayer.owl.screenTree && screenLayer.owl.screenTree.props
                  ? screenLayer.owl.screenTree.props.title || "" : ""
            color: MobileTheme.foreground
            font.family: MobileTheme.fontFamily
            font.pixelSize: 18
            font.bold: true
            elide: Text.ElideRight
        }
    }
    OwlView {
        id: screenView
        anchors { left: parent.left; right: parent.right; top: titleBar.bottom; bottom: parent.bottom; leftMargin: 12; rightMargin: 12; bottomMargin: 12 }
        tree: screenLayer.visible ? screenLayer.owl.screenTree : null
        bridge: screenLayer.bridge
        host: screenLayer.host
        overlay: screenLayer
        longPresses: true
        inputFocus: true
        colors: screenLayer.owl ? screenLayer.owl.viewColors : ({})
        fontFamily: MobileTheme.fontFamily
        iconFamily: MobileTheme.fontFamily
        corners: screenLayer.corners
    }
}
