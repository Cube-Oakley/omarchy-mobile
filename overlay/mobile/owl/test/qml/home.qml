// The home harness (home.sh): the real HomeScreen, with its OWL catalog, faces and widgets, in an offscreen
// Quickshell window over a stand-in wallpaper and status bar. It pages through every face (omalauncher's example
// faces get the shared fake data, as render.qml gives widgets), checks what each tells the status bar, saves a
// picture of each, and runs the probe face live against made-up notifications, an alarm and recent apps: its
// notification action, its screen and Back, a long press, edit mode from a face and a field with the keyboard.
// Exits 1 on a failure.
import QtQuick
import Quickshell
import "fake.mjs" as Fake

ShellRoot {
    id: root
    readonly property string shots: Quickshell.env("OWL_SHOTS") || ""
    // The face files in the order home should page to them, nearest page 1 first.
    readonly property var expected: (Quickshell.env("OWL_FACES") || "").split(" ").filter(s => s !== "")
    // What each example face says of the status bar.
    readonly property var statusBars: ({ "00-start.owl": true, "01-minimal.owl": false, "02-pixel.owl": false, "03-matrix.owl": true })
    property var log: []
    property int failed: 0
    property int passed: 0
    property var keyboard: []
    property var actions: []
    property bool live: false
    property bool keyboardUp: false
    // Made-up notifications as the notification server has them (oldest first); the empty one isn't listed.
    property var notes: [
        { id: 7, appName: "Signal", summary: "Ana", body: "lunch <b>today</b>?", desktopEntry: "org.signal", appIcon: "" },
        { id: 8, appName: "Mail", summary: "Build", body: "passing &amp; green", desktopEntry: "", appIcon: "mail-unread" },
        { id: 9, appName: "Empty", summary: "", body: "" }
    ]

    function fail(what) { failed++; log.push("FAIL " + what); }
    function check(condition, what) {
        if (condition) { passed++; log.push("ok " + what); }
        else fail(what);
    }

    FloatingWindow {
        id: win
        implicitWidth: 412
        implicitHeight: 892
        color: "#1a1b26"
        Item {
            id: screenItem
            anchors.fill: parent
            // A stand-in wallpaper: faces draw on it.
            Rectangle {
                anchors.fill: parent
                gradient: Gradient {
                    GradientStop { position: 0; color: "#3b4261" }
                    GradientStop { position: 0.6; color: "#24283b" }
                    GradientStop { position: 1; color: "#16161e" }
                }
            }
            // The status bar's strip, as shell.qml dresses it over a face.
            Rectangle {
                id: bar
                width: parent.width
                height: 36
                color: home.faceInView ? (home.faceInView.barColor || "transparent") : "#1a1b26"
                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 16
                    anchors.verticalCenter: parent.verticalCenter
                    visible: !home.faceInView || home.faceInView.statusBarShown
                    text: "omarchy"
                    color: "#7aa2f7"
                    font.pixelSize: 17
                    font.bold: true
                }
            }
            HomeScreen {
                id: home
                anchors { left: parent.left; right: parent.right; top: bar.bottom; bottom: parent.bottom }
                // The keyboard's reserved band, as the compositor takes it off home's surface.
                anchors.bottomMargin: root.keyboardUp ? 280 : 0
                apps: []
                shown: true
                active: root.live
                notifications: root.notes
                notificationTimes: ({ 7: Fake.NOW * 1000 - 300000, 8: Fake.NOW * 1000 - 7200000 })
                nextAlarm: Fake.NOW + 8 * 3600
                recent: ["owl-test-clock", "missing-app"]
                keyboardHeight: root.keyboardUp ? 280 : 0
                onKeyboardRequested: action => root.keyboard.push(action)
                onNotificationAction: (command, key) => root.actions.push(command + ":" + key)
            }
        }
    }

    // ---- steps, one after another ----

    property var steps: []
    property int waited: 0
    Timer { id: tick; interval: 100; onTriggered: root.step() }
    Timer { interval: 60000; running: true; onTriggered: { root.fail("timed out"); root.finish(); } }
    function then(delay, fn) { steps.push({ delay: delay, fn: fn }); }
    function step() {
        if (!steps.length) { finish(); return; }
        const s = steps.shift();
        const more = s.fn();
        // A step that returns true waits for itself: it runs again.
        if (more === true) { steps.unshift(s); tick.interval = 100; tick.restart(); return; }
        tick.interval = steps.length ? steps[0].delay : 10;
        tick.restart();
    }

    function shot(name, done) {
        if (!shots) { done(); return; }
        screenItem.grabToImage(result => { result.saveToFile(shots + "/" + name + ".png"); done(); });
    }
    function faceAt(position) {
        home.position = position;
        return home.faceInView;
    }
    // Every source of an example face gets the fake data (nothing runs: home isn't live for them).
    function feed(face) {
        const inst = face.owl.inst;
        inst.sources().forEach(s => {
            if (s.internal) return;
            if (s.status) inst.setSourceResult(s.name, { out: Fake.fakeFor(s), err: "", code: s.kind === "http" ? 200 : 0 });
            else inst.setSource(s.name, Fake.fakeFor(s));
        });
        inst.tick(Fake.NOW);
        face.owl.renderNow();
    }
    function nodes(item, pred, out) {
        if (!item) return out;
        if (pred(item)) out.push(item);
        const kids = item.kids || [];
        for (let i = 0; i < kids.length; i++) nodes(kids[i], pred, out);
        return out;
    }
    // A handler id in a render tree, by the node's text.
    function handler(tree, type, text, name) {
        let found = null;
        (function walk(n) {
            if (found || !n) return;
            if (n.type === type && n.props && n.props.text === text && n.handlers && n.handlers[name]) found = n.handlers[name];
            (n.children || []).forEach(walk);
        })(tree);
        return found;
    }
    // Items anywhere under an item (a tile's runtime, say).
    function find(item, pred) {
        if (!item) return null;
        if (pred(item)) return item;
        for (let i = 0; i < item.children.length; i++) {
            const hit = find(item.children[i], pred);
            if (hit) return hit;
        }
        return null;
    }

    Component.onCompleted: {
        then(100, () => {
            if (home.faces.length < expected.length && ++waited < 150) return true;
            check(home.faces.length === expected.length, "catalog found " + home.faces.length + " faces (" + expected.length + " expected)");
            check(JSON.stringify(home.faces.map(f => f.fileName)) === JSON.stringify(expected),
                  "faces in home's order: " + home.faces.map(f => f.fileName).join(", "));
            check(home.position === 0 && home.firstPage === -expected.length, "home opens on page 1, faces to its left");
            check(!!home.widgets["owl:widget-needs.owl"] && !home.widgets["owl:face-probe.owl"] && !home.widgets["owl:app-notes.owl"],
                  "the widget sheet lists widgets only");
        });
        // The first page of tiles: the needs widget says what it needs.
        then(1500, () => {
            const needs = find(home, item => item.fileName === "widget-needs.owl" && item.missing !== undefined);
            check(!!needs && needs.missing.join(" ") === "omarchy-owl-test-missing-package" && !needs.live,
                  "a missing package keeps the widget from running: " + (needs ? needs.missing.join(" ") : "no tile"));
            shot("home-page1", () => {});
        });
        // Each example face, fed.
        for (let i = 0; i < expected.length; i++) {
            const fileName = expected[i];
            if (fileName.indexOf("probe") >= 0) continue;
            then(300, () => {
                const face = faceAt(-(i + 1));
                if (!face) { fail(fileName + ": no face in view at " + home.position); return; }
                check(face.owl.fileName === fileName, fileName + ": in view at page " + (-(i + 1)));
                if (face.owl.inst) feed(face);
            });
            then(1200, () => {
                const face = home.faceInView;
                if (!face) return;
                check(face.error === "", fileName + ": compiles" + (face.error ? " (" + face.error.split("\n")[0] + ")" : ""));
                const count = face.view.nodeCount;
                check(count > 5, fileName + ": " + count + " items drawn");
                if (statusBars[fileName] !== undefined)
                    check(face.statusBarShown === statusBars[fileName], fileName + ": status bar " + (face.statusBarShown ? "shown" : "hidden"));
                check(!face.owl.live, fileName + ": not running while home isn't live");
                shot("face-" + fileName.replace(/\.owl$/, ""), () => {});
            });
        }
        // The probe face, live.
        then(300, () => {
            const at = expected.findIndex(f => f.indexOf("probe") >= 0);
            if (at < 0) { fail("no probe face"); return; }
            faceAt(-(at + 1));
            root.live = true;
        });
        then(800, () => {
            const face = home.faceInView;
            check(!!face && face.owl.live, "probe: runs while in view");
            if (!face) return;
            const n = face.owl.inst.value("n");
            check(n && n.available === true && n.count === 2, "probe: notifications available, empty ones left out: " + JSON.stringify(n && n.count));
            check(n && n.items[0].key === "7" && n.items[0].text === "lunch today?" && n.items[0].icon === "app:org.signal"
                  && n.items[0].package === "org.signal", "probe: newest first, markup dropped: " + JSON.stringify(n && n.items[0]));
            check(n && n.items[1].text === "passing & green" && n.items[1].icon === "icon:mail-unread" && n.items[1].time === Fake.NOW - 7200,
                  "probe: entities decoded, an icon by name, arrival time: " + JSON.stringify(n && n.items[1]));
            const alarm = face.owl.inst.value("alarm");
            check(alarm && alarm.set === true && alarm.time === Fake.NOW + 8 * 3600 && alarm.app === "clock",
                  "probe: the Clock's next alarm: " + JSON.stringify(alarm));
            const recent = face.owl.inst.value("r");
            check(recent && recent.length === 1 && recent[0].key === "owl-test-clock" && recent[0].kind === "owl" && recent[0].name === "Test Clock",
                  "probe: recent apps by desktop id: " + JSON.stringify(recent));
            check(face.barColor !== "" && face.statusBarShown, "probe: the bar takes its background " + face.barColor);
            const dismiss = handler(face.owl.tree, "Button", "x", "onTap");
            face.owl.dispatch(dismiss, [1, 1]);
            const held = handler(face.owl.tree, "Text", "held 0", "onLongPress");
            face.owl.dispatch(held, [1, 1]);
            face.owl.dispatch("main#onTap", [1, 1]);
        });
        then(400, () => {
            const face = home.faceInView;
            check(actions.join(",") === "dismiss:7", "probe: notification(\"dismiss\") reaches the shell: " + actions.join(","));
            check(face.owl.inst.value("held") === 1, "probe: a node's long press is its own");
            check(home.backWanted && home.openScreens.length === 1, "probe: its screen opens, and Back is wanted");
            shot("face-probe-screen", () => {});
        });
        then(300, () => {
            check(home.back() === true, "Back closes the screen");
        });
        then(300, () => {
            check(!home.backWanted && !home.faceInView.owl.screenOpen, "and nothing is left for Back");
            check(home.back() === false, "Back with nothing open does nothing");
            // A field: the keys, and the keyboard.
            const field = nodes(home.faceInView.view.root, n => n.kind === "Input", [])[0];
            check(!!field, "probe: has its field");
            if (field) field.textItem.forceActiveFocus();
        });
        then(300, () => {
            check(home.typing && keyboard[keyboard.length - 1] === "show-text", "a field on a face asks for the keyboard: " + keyboard.join(","));
            root.keyboardUp = true;
        });
        then(500, () => {
            const face = home.faceInView;
            check(face.inset === 280, "while typing, screenInset is what the keyboard covers: " + face.inset);
            check(face.height === home.restingHeight && face.height > home.height, "the face keeps its height under the keyboard");
            check(!face.statusBarShown, "statusBar follows its expression (!typing)");
            shot("face-probe-typing", () => {});
        });
        then(300, () => {
            home.faceInView.view.dropFocus();
            root.keyboardUp = false;
        });
        then(400, () => {
            check(!home.typing && keyboard[keyboard.length - 1] === "hide", "letting go of the field hides the keyboard");
            check(home.faceInView.inset === home.navigationInset, "then screenInset is the navigation strip's");
            // A long press no node takes: edit mode, on the pages of tiles.
            home.editFromFace();
        });
        then(700, () => {
            check(home.editing && home.position === 0 && home.firstPage === 0, "a face's long press edits the pages of tiles");
            home.goToPage(-2);
        });
        then(500, () => {
            check(home.position === 0, "editing stays on the pages of tiles");
            home.editing = false;
            root.live = false;
            home.position = 0;
        });
    }

    property bool finished: false
    function finish() {
        if (finished) return;
        finished = true;
        console.log(log.join("\n"));
        console.log("OWL home: " + passed + " passed, " + failed + " failed");
        Qt.exit(failed > 0 ? 1 : 0);
    }
    // Started once everything is made.
    Timer { interval: 200; running: true; onTriggered: root.step() }
}
