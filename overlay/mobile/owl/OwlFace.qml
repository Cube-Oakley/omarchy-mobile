import QtQuick
import ".."
import "OwlShared.js" as OwlShared

// An OWL face: an omalauncher `face "name" { }` file as a whole home page,
// left of the first page of tiles (owl/README.md, Faces). It draws straight
// on the wallpaper, or on its own background, and runs only while it's in
// view. Its `statusBar` and background reach the shell's status bar through
// statusBarShown and barColor. Long presses are its nodes'; one that no
// node takes edits the pages of tiles, as on empty space between tiles. Its
// screen { } opens over the home screen as a widget's does.
Item {
    id: face
    // The home screen, set by it like a widget's host.
    property var host: null
    property bool active: false
    property string file: ""
    // What the navigation bar (or, while one of its fields has the keys,
    // the keyboard) covers of its bottom, in dp.
    property real inset: 0

    readonly property var tree: runtime.tree
    readonly property bool statusBarShown: !tree || !tree.props || tree.props.statusBar !== false
    readonly property string barColor: tree && tree.props ? OwlShared.topColor(tree.props.background) : ""
    readonly property bool typing: view.typing
    readonly property string error: runtime.error
    readonly property alias owl: runtime
    readonly property alias view: view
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
        file: face.file
        home: face.host
        status: MobileStatus
        active: face.active || (runtime.screenOpen && !!face.host && face.host.active === true)
        fullView: face.active
        // The whole grid in omalauncher's cells (6 across), and the screen
        // in dp.
        readonly property var cells: face.host && face.host.columns
            ? OwlShared.owlCells(face.host.columns, face.host.rows, face.host.columns, face.host.cellW, face.host.cellH) : [6, 12]
        cols: cells[0]
        rows: cells[1]
        tileWidth: face.width
        tileHeight: face.height
        screenWidth: screen.view.width > 0 ? screen.view.width : face.width
        screenHeight: screen.view.height > 0 ? screen.view.height : face.height
        screenInset: face.inset
        corners: face.corners
        onScreenWanted: open => runtime.screenOpen = open
        onFrame: {
            view.frame();
            if (runtime.screenOpen) screen.view.frame();
        }
    }
    onActiveChanged: if (!active) view.dropFocus()
    Connections {
        target: face.host
        ignoreUnknownSignals: true
        function onShownChanged() { if (!face.host.shown) runtime.screenOpen = false; }
    }

    OwlView {
        id: view
        anchors.fill: parent
        visible: runtime.error === "" && runtime.missing.length === 0
        tree: runtime.tree
        bridge: face.bridge
        host: face.host
        overlay: face.host || face
        longPresses: true
        colors: runtime.viewColors
        fontFamily: MobileTheme.fontFamily
        iconFamily: MobileTheme.fontFamily
        corners: face.corners
    }
    // A long press no node took (they say so at once; this waits a moment
    // to hear it) edits home.
    property double takenAt: 0
    Connections { target: view; function onLongPressTaken() { face.takenAt = Date.now(); } }
    TapHandler {
        gesturePolicy: TapHandler.DragThreshold
        longPressThreshold: 0.5
        onLongPressed: holdCheck.restart()
    }
    Timer {
        id: holdCheck
        interval: 80
        onTriggered: if (Date.now() - face.takenAt > 300 && face.host && face.host.editFromFace) face.host.editFromFace()
    }

    // A file that doesn't compile shows why, on the page.
    Column {
        visible: runtime.error !== ""
        anchors.fill: parent
        anchors.margins: 24
        spacing: 6
        Text {
            width: parent.width
            text: runtime.fileName
            color: MobileTheme.danger
            font.family: MobileTheme.fontFamily
            font.pixelSize: 15
            elide: Text.ElideRight
        }
        Text {
            width: parent.width
            text: runtime.error
            color: MobileTheme.secondary
            font.family: MobileTheme.fontFamily
            font.pixelSize: 12
            wrapMode: Text.WrapAnywhere
        }
    }
    OwlNeeds {
        anchors.fill: parent
        owl: runtime
        colors: runtime.viewColors
        fontFamily: MobileTheme.fontFamily
        corners: face.corners
    }

    OwlScreen {
        id: screen
        owl: runtime
        host: face.host
        holder: face
        bridge: face.bridge
        corners: face.corners
    }
}
