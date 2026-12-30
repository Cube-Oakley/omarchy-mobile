import QtQuick
import Quickshell
import Quickshell.Io
import Quickshell.Hyprland
import OmarchyMobile as Kit
import "owl"

// An omalauncher app (`app "name" { }`, owl/README.md): one .owl file as a
// window of its own, run and drawn by the same OwlRuntime and OwlView as the
// home screen's widgets. Each open OWL app is its own process of this
// window, started by `omarchy-mobile-app launch owl FILE` (the drawer's
// owl-*.desktop entries). Its title runs above the app, which fills the rest
// from edge to edge, above the navigation strip or (edge: true) under it.
// Back goes up a level while the app's `back` holds and closes it
// otherwise; close() closes it too. It runs only while it's in front.
ShellRoot {
    id: root
    readonly property string file: Quickshell.env("OMARCHY_MOBILE_APP_ARG") || ""
    readonly property string fileName: file.slice(file.lastIndexOf("/") + 1)
    readonly property string homeDir: Quickshell.env("HOME")
    // The phone's navigation strip (shell.qml's), along the bottom over
    // every app: an app ends above it, one with edge: true runs under it.
    readonly property real navigationInset: 24
    readonly property var tree: runtime.tree
    readonly property bool edge: !!runtime.program && runtime.program.edge === true
    readonly property bool canGoBack: !!tree && !!tree.props && tree.props.back === true
    // The window's title stays the app's name (the back gesture finds the
    // window by it); the header shows the app's own title.
    readonly property string name: runtime.program ? runtime.program.name : fileName.replace(/\.owl$/, "")
    readonly property real corners: MobileTheme.square ? 0 : MobileTheme.cornerRadius > 0 && MobileTheme.cornerRadius < 8 ? 0.5 : 1
    // The window, for the app harness (owl/test/qml/app.sh), which draws it.
    readonly property alias window: win

    // owl 11's statusBar: false hides the shell's bar contents while this
    // window is in front (the shell's owlStatusBar, by process id); the
    // strip stays, so the app starts below it and screenTop is 0.
    readonly property bool statusBarShown: !tree || !tree.props || tree.props.statusBar !== false
    property bool toldHidden: false
    onStatusBarShownChanged: tellStatusBar()
    function tellStatusBar() {
        if (statusBarShown === !toldHidden) return;
        toldHidden = !statusBarShown;
        const config = (Quickshell.env("XDG_CONFIG_HOME") || homeDir + "/.config") + "/quickshell/omarchy-mobile/shell.qml";
        Quickshell.execDetached(["quickshell", "ipc", "-p", config, "call", "mobile", "owlStatusBar", ownPid, statusBarShown ? "true" : "false"]);
    }

    function goBack() {
        if (runtime.goBack()) return;
        Kit.AppExit.quit();
    }

    // ---- what OwlRuntime asks of its host ----

    // The apps opened last (the shell's recent.json, newest first).
    property var recent: []
    FileView {
        path: (Quickshell.env("XDG_STATE_HOME") || root.homeDir + "/.local/state") + "/omarchy-mobile/recent.json"
        watchChanges: true
        printErrors: false
        onFileChanged: reload()
        onLoaded: {
            try {
                const ids = JSON.parse(text());
                root.recent = Array.isArray(ids) ? ids.filter(id => typeof id === "string") : [];
            } catch (e) { root.recent = []; }
        }
    }
    // The Clock's next alarm, read when a source of the app wants it.
    property var nextAlarm: null
    function refreshAlarm() { if (!alarmProbe.running) alarmProbe.running = true; }
    Process {
        id: alarmProbe
        command: [root.homeDir + "/.local/bin/omarchy-mobile-clock", "status"]
        stdout: StdioCollector {}
        onExited: {
            let next = null;
            try { next = JSON.parse(stdout.text).next_alarm; } catch (e) {}
            if (typeof next !== "number") next = null;
            if (next !== root.nextAlarm) root.nextAlarm = next;
        }
    }
    // A field with the keys shows the on-screen keyboard; the window gets
    // shorter above it, so the app's bottom is clear of the strip then.
    property bool typing: false
    function owlTyping(view, on) {
        typing = on;
        keyboard(on ? "show" : "hide");
    }
    function owlKeyboard() { keyboard("show"); }
    function keyboard(action) { Quickshell.execDetached([homeDir + "/.local/bin/omarchy-mobile-keyboard", action]); }

    // In front: not parked on a workspace of its own behind home or another
    // app (found by its process, or by its title until Hyprland says).
    readonly property string ownPid: String(Quickshell.processId)
    readonly property bool parked: Hyprland.toplevels.values.some(w => {
        const info = w.lastIpcObject || {};
        const mine = info.pid ? String(info.pid) === root.ownPid : (w.title || info.title || "") === win.title;
        return mine && !!w.workspace && w.workspace.id !== 1;
    })

    OwlRuntime {
        id: runtime
        file: root.file
        home: root
        active: !root.parked && win.visible
        fullView: true
        cols: 6
        rows: Math.max(1, Math.round(6 * view.height / Math.max(1, view.width)))
        tileWidth: view.width
        tileHeight: view.height
        screenWidth: view.width
        screenHeight: view.height
        screenInset: root.edge && !root.typing ? root.navigationInset : 0
        corners: root.corners
        // close(): the app closes.
        onScreenWanted: open => { if (!open) Kit.AppExit.quit(); }
        onFrame: view.frame()
    }

    FloatingWindow {
        id: win
        title: root.name
        implicitWidth: 480
        implicitHeight: 840
        color: MobileTheme.background
        onClosed: Kit.AppExit.quit()
        onBackingWindowVisibleChanged: if (!backingWindowVisible) Kit.AppExit.quit()

        // The page: the title, then the app, on the theme's background.
        Rectangle {
            id: page
            anchors.fill: parent
            color: MobileTheme.background
            // The title, and before it a chevron while Back goes up a level;
            // both run onBack then. An app with title: "" has no title row
            // (owl 11); Back still goes up a level.
            Item {
                id: titleBar
                anchors { left: parent.left; right: parent.right; top: parent.top }
                visible: !(root.tree && root.tree.props && root.tree.props.title === "")
                height: visible ? 56 : 0
                Text {
                    id: chevron
                    visible: root.canGoBack
                    anchors.left: parent.left
                    anchors.leftMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    width: visible ? 44 : 0
                    height: 44
                    text: "‹"
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    color: titleTap.pressed ? MobileTheme.foreground : MobileTheme.accent
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 30
                }
                Text {
                    id: titleText
                    anchors.left: chevron.right
                    anchors.leftMargin: root.canGoBack ? 0 : 12
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.tree && root.tree.props && root.tree.props.title ? root.tree.props.title : root.name
                    color: MobileTheme.foreground
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 20
                    font.bold: true
                    elide: Text.ElideRight
                }
                TapHandler {
                    id: titleTap
                    enabled: root.canGoBack
                    onTapped: root.goBack()
                }
            }
            Item {
                id: body
                anchors { left: parent.left; right: parent.right; top: titleBar.bottom; bottom: parent.bottom }
                anchors.bottomMargin: root.edge || root.typing ? 0 : root.navigationInset
                OwlView {
                    id: view
                    anchors.fill: parent
                    visible: runtime.error === "" && runtime.missing.length === 0
                    tree: runtime.tree
                    bridge: ({
                        dispatch: (id, args) => runtime.dispatch(id, args),
                        draw: (key, w, h) => runtime.draw(key, w, h),
                        image: src => runtime.image(src),
                        action: (name, args) => runtime.userAction(name, args),
                        report: message => runtime.report(message)
                    })
                    host: root
                    overlay: body
                    longPresses: true
                    inputFocus: true
                    colors: runtime.viewColors
                    fontFamily: MobileTheme.fontFamily
                    iconFamily: MobileTheme.fontFamily
                    corners: root.corners
                }
                // A file that doesn't compile shows why.
                Column {
                    visible: runtime.error !== "" || root.file === ""
                    anchors.fill: parent
                    anchors.margins: 16
                    spacing: 6
                    Text {
                        width: parent.width
                        text: root.fileName || "No app file"
                        color: MobileTheme.danger
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 15
                        elide: Text.ElideRight
                    }
                    Text {
                        width: parent.width
                        text: runtime.error || (root.file === "" ? "Open an OWL app from the app drawer." : "")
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
                    corners: root.corners
                }
            }
        }
        Kit.AppBack {
            width: 0
            height: 0
            windowTitle: win.title
            onBack: root.goBack()
        }
    }
}
