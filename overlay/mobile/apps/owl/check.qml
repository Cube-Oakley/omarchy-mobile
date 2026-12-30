import QtQuick
import Quickshell
import OmarchyMobile as Kit
import "owl"

// owl-check's pictures of one .owl file (owl/owl-check.sh starts this in an
// offscreen Quickshell): the home screen's own OWL runtime and renderer,
// with live data from the user's own commands and the phone's sources, as
// omalauncher's launcher draws a file for its owl-check. A widget's tile at
// its size (and its screen { }, opened, if it has one), an app's, a panel's
// or a face's view at the phone's size. It writes nothing of the widget's
// (no persisted values, no error log): a running copy on home keeps its own.
// Prints OWL_CHECK lines for the script and quits.
ShellRoot {
    id: root
    readonly property string file: Quickshell.env("OWL_CHECK_FILE") || ""
    readonly property string outDir: Quickshell.env("OWL_CHECK_OUT") || ""
    readonly property string fileName: file.slice(file.lastIndexOf("/") + 1)
    readonly property string homeDir: Quickshell.env("HOME")
    // The phone in portrait, in dp, and home's grid: 4 cells across, 6 down,
    // in a page inset as HomeScreen's (omalauncher's cells are 6 across).
    readonly property real screenW: 480
    readonly property real screenH: 1000
    readonly property int columns: 4
    readonly property int gridRows: 6
    readonly property real cellW: (screenW - 24) / columns
    readonly property real cellH: (screenH - 200) / gridRows
    readonly property var program: runtime.program
    readonly property string kind: program ? program.kind : ""
    readonly property bool whole: kind === "app" || kind === "panel" || kind === "face"
    // The tile: the size it asks for on home's grid, as the widget sheet
    // offers it first (OwlShared's mapSize), and that again in omalauncher's
    // cells for its cols and rows (owlCells).
    readonly property real owlCell: cellW * columns / 6
    readonly property var asked: program && program.size ? program.size : [3, 3]
    readonly property var span: [Math.max(1, Math.min(columns, Math.round(asked[0] * columns / 6))),
                                 Math.max(1, Math.min(gridRows, Math.round(asked[1] * owlCell / cellH)))]
    readonly property var cells: whole ? [6, Math.round(6 * screenH / screenW)]
                                       : [Math.max(1, Math.round(span[0] * 6 / columns)), Math.max(1, Math.round(span[1] * cellH / owlCell))]
    readonly property real viewW: whole ? screenW : span[0] * cellW - 12
    readonly property real viewH: whole ? screenH : span[1] * cellH - 12
    // tile, then screen (a widget's screen { }), then done.
    property string step: "tile"
    property double started: Date.now()
    property string lastTree: ""
    property int still: 0

    function say(line) { console.info("OWL_CHECK " + line); }
    function finish() { step = "done"; Qt.callLater(Qt.quit); }

    // What OwlRuntime asks of its host, where a check has it: the recent
    // apps (none), the next alarm (none), the keyboard (never).
    property var recent: []
    property var nextAlarm: null
    function refreshAlarm() {}
    function owlTyping(view, on) {}
    function owlKeyboard() {}

    OwlRuntime {
        id: runtime
        file: root.file
        home: root
        preview: true
        active: true
        fullView: root.whole
        cols: root.cells[0]
        rows: root.cells[1]
        tileWidth: view.width
        tileHeight: view.height
        screenWidth: root.screenW
        screenHeight: root.screenH
        corners: 1
        onFrame: view.frame()
    }

    FloatingWindow {
        id: win
        // The phone's size: the picture is of the page in it, at the tile's
        // size (an offscreen window keeps the size it was made with).
        implicitWidth: root.screenW
        implicitHeight: root.screenH
        color: MobileTheme.background
        // What the picture is of (the window's own content item can't be grabbed).
        Rectangle {
            id: page
            width: root.step === "screen" ? root.screenW : root.viewW
            height: root.step === "screen" ? root.screenH : root.viewH
            color: MobileTheme.background
            OwlView {
                id: view
                anchors.fill: parent
                anchors.margins: root.whole || root.step === "screen" ? 0 : (root.program && typeof root.program.padding === "number" ? Math.max(0, root.program.padding) : 12)
                tree: root.step === "screen" ? runtime.screenTree : runtime.tree
                bridge: ({
                    dispatch: (id, args) => {},
                    draw: (key, w, h) => runtime.draw(key, w, h),
                    image: src => runtime.image(src),
                    action: (name, args) => {},
                    report: message => runtime.report(message)
                })
                host: root
                overlay: view
                colors: runtime.viewColors
                fontFamily: MobileTheme.fontFamily
                iconFamily: MobileTheme.fontFamily
                corners: 1
            }
        }
    }

    // Live data takes a moment: the picture is taken once every source has
    // answered and the tree has held still for a second, or after twenty.
    Timer {
        interval: 500
        repeat: true
        running: root.step !== "done"
        onTriggered: {
            if (root.file === "") { root.say("result error no file"); root.finish(); return; }
            if (runtime.error !== "") {
                root.say("result error");
                for (const line of runtime.error.split("\n")) root.say("problem " + line);
                root.finish();
                return;
            }
            if (!runtime.program) return;
            const tree = JSON.stringify(root.step === "screen" ? runtime.screenTree : runtime.tree);
            root.still = tree === root.lastTree ? root.still + 1 : 0;
            root.lastTree = tree;
            const waited = Date.now() - root.started;
            if (waited < 1000 || ((root.still < 2 || runtime.sourcesPending() > 0) && waited < 20000)) return;
            root.take();
        }
    }
    property bool taking: false
    function take() {
        if (taking) return;
        taking = true;
        const name = step === "screen" ? fileName + ".screen.png" : fileName + ".png";
        page.grabToImage(result => {
            result.saveToFile(outDir + "/" + name);
            if (step === "screen") {
                say("screen " + Math.round(screenW) + "x" + Math.round(screenH));
                report();
                return;
            }
            say("result ok");
            if (whole) say("view " + Math.round(viewW) + "x" + Math.round(viewH));
            else say("preview " + cells[0] + "x" + cells[1] + " " + Math.round(viewW) + "x" + Math.round(viewH));
            if (program.hasScreen) {
                step = "screen";
                runtime.screenOpen = true;
                started = Date.now();
                lastTree = "";
                still = 0;
                taking = false;
                return;
            }
            report();
        });
    }
    // Problems while it ran: what failed to evaluate, commands that failed.
    function report() {
        for (const line of runtime.errorLines) say("problem " + line);
        finish();
    }
}
