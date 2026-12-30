import QtQuick
import ".."
import "OwlShared.js" as OwlShared

// An OWL widget on the home screen: one omalauncher .owl file, run by
// OwlRuntime and drawn by OwlView, in the glass frame of a home tile. Its
// screen { } opens over the whole home screen (OwlScreen). The home screen
// loads this for widgets whose id is "owl:<file name>" and sets `file`,
// beside the usual widget contract (widgets/README.md).
Item {
    id: widget
    property var host: null
    property bool active: false
    property int spanX: 3
    property int spanY: 2
    property string file: ""

    // The framed style's glass sits 6 px outside this tile (the home screen
    // draws it); the plain style gets the same panel from here, 2 px out.
    readonly property real frameOut: MobileTheme.framed ? 6 : 2
    readonly property real frameRadius: MobileTheme.radius(10)
    // omalauncher's corner style: 0 edge, 0.5 soft, 1 round.
    readonly property real corners: MobileTheme.square ? 0 : MobileTheme.cornerRadius > 0 && MobileTheme.cornerRadius < 8 ? 0.5 : 1

    readonly property var bridge: ({
        dispatch: (id, args) => runtime.dispatch(id, args),
        draw: (key, w, h) => runtime.draw(key, w, h),
        image: src => runtime.image(src),
        action: (name, args) => runtime.userAction(name, args),
        report: message => runtime.report(message)
    })

    OwlRuntime {
        id: runtime
        file: widget.file
        home: widget.host
        status: MobileStatus
        // The screen keeps it running whatever page the tile is on, while
        // the home screen shows.
        active: widget.active || (runtime.screenOpen && !!widget.host && widget.host.active === true)
        readonly property var cells: widget.host && widget.host.columns
            ? OwlShared.owlCells(widget.spanX, widget.spanY, widget.host.columns, widget.host.cellW, widget.host.cellH)
            : [widget.spanX, widget.spanY]
        cols: cells[0]
        rows: cells[1]
        tileWidth: content.width
        tileHeight: content.height
        screenWidth: screen.view.width > 0 ? screen.view.width : (widget.host ? widget.host.width - 24 : 0)
        screenHeight: screen.view.height > 0 ? screen.view.height : (widget.host ? widget.host.height - 72 : 0)
        corners: widget.corners
        onScreenWanted: open => runtime.screenOpen = open
        onFrame: {
            tileView.frame();
            if (runtime.screenOpen) screen.view.frame();
        }
    }
    // What screen() does, for whoever holds the tile (and tests).
    function openScreen() { if (runtime.program && runtime.program.hasScreen) runtime.screenOpen = true; }
    // Leaving home, or editing it, closes the screen.
    Connections {
        target: widget.host
        ignoreUnknownSignals: true
        function onShownChanged() { if (!widget.host.shown) { runtime.screenOpen = false; tileView.dropFocus(); } }
        function onEditingChanged() { if (widget.host.editing) runtime.screenOpen = false; }
    }

    // The tile's glass, where the home screen doesn't draw it.
    Rectangle {
        visible: !MobileTheme.framed
        anchors.fill: parent
        anchors.margins: -widget.frameOut
        radius: widget.frameRadius
        color: MobileTheme.glass
        border.width: 2
        border.color: MobileTheme.outline
    }
    // Inside the frame's border: the widget's background, padding and nodes.
    Item {
        id: content
        anchors.fill: parent
        anchors.margins: -widget.frameOut + 2
        clip: true
        OwlView {
            id: tileView
            anchors.fill: parent
            visible: runtime.error === "" && runtime.missing.length === 0
            tree: runtime.tree
            bridge: widget.bridge
            host: widget.host
            overlay: widget.host || widget
            colors: runtime.viewColors
            fontFamily: MobileTheme.fontFamily
            iconFamily: MobileTheme.fontFamily
            corners: widget.corners
            radius: Math.max(0, widget.frameRadius - 2)
        }
        // A file that doesn't compile shows why, as omalauncher's tile does.
        Column {
            visible: runtime.error !== ""
            anchors.fill: parent
            anchors.margins: 12
            spacing: 4
            Text {
                width: parent.width
                text: runtime.fileName
                color: MobileTheme.danger
                font.family: MobileTheme.fontFamily
                font.pixelSize: 13
                elide: Text.ElideRight
            }
            Text {
                width: parent.width
                height: parent.height - 20
                text: runtime.error
                color: runtime.viewColors.muted
                font.family: MobileTheme.fontFamily
                font.pixelSize: 11
                wrapMode: Text.WrapAnywhere
                elide: Text.ElideRight
                clip: true
            }
        }
        OwlNeeds {
            anchors.fill: parent
            owl: runtime
            colors: runtime.viewColors
            fontFamily: MobileTheme.fontFamily
            corners: widget.corners
        }
    }

    OwlScreen {
        id: screen
        owl: runtime
        host: widget.host
        holder: widget
        bridge: widget.bridge
        corners: widget.corners
    }
}
