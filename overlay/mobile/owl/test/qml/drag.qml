// Touch drags on a scrolling OWL list under a parent that wants vertical drags too (the home screen's
// homeDrag: down the shade, up the drawer), through the real renderer, offscreen. The list keeps a drag
// it can follow, with momentum after a quick one; at its end, or when it fits, the parent gets the
// drag. Run by render.sh; exits 1 on a failure.
import QtQuick
import QtQuick.Window
import QtTest
import "../.."
import "render.mjs" as Harness

Window {
    id: root
    width: 440
    height: 800
    visible: true
    property var w: null
    property bool homeTook: false

    readonly property string source: 'widget "log" {
  meta { owl: 11 }
  state rows = []
  Column { lazy: true; reverse: true; fill: true; for l, i in rows key i { Text { text: l } } }
}'
    function rows(n) {
        const out = [];
        for (let i = 0; i < n; i++) out.push("line " + i);
        return out;
    }
    function fail(what) { console.log("FAIL drag: " + what); Qt.exit(1); }
    function list(node) {
        if (!node) return null;
        if (node.spec && node.spec.reverse) return node;
        for (let i = 0; i < node.kids.length; i++) {
            const found = list(node.kids[i]);
            if (found) return found;
        }
        return null;
    }

    Item {
        id: layer
        anchors.fill: parent
        OwlView {
            id: view
            x: 10
            y: 200
            width: 420
            height: 360
            bridge: ({ dispatch: () => {}, draw: () => [], image: () => "", action: () => {}, report: m => root.fail(m) })
        }
        // The home screen's y-only drag (shell.qml homeDrag).
        DragHandler {
            target: null
            xAxis.enabled: false
            onActiveChanged: if (active) root.homeTook = true
        }
    }
    TestEvent { id: ev }

    // A touch drag from (x, y0) to (x, y1) in `steps` moves `ms` apart, then the release.
    property var dragDone: null
    property var moves: []
    function drag(y0, y1, steps, ms, done) {
        homeTook = false;
        const s = ev.touchEvent(layer);
        s.press(0, layer, 220, y0);
        s.commit();
        moves = [];
        for (let i = 1; i <= steps; i++) moves.push(y0 + (y1 - y0) * i / steps);
        dragDone = done;
        mover.interval = ms;
        mover.seq = s;
        mover.start();
    }
    Timer {
        id: mover
        property var seq: null
        repeat: true
        onTriggered: {
            const s = ev.touchEvent(layer);
            if (root.moves.length > 0) {
                s.move(0, layer, 220, root.moves.shift());
                s.commit();
                return;
            }
            stop();
            s.release(0, layer, 220, 0);
            s.commit();
            const done = root.dragDone;
            root.dragDone = null;
            done();
        }
    }
    function after(ms, f) { later.f = f; later.interval = ms; later.start(); }
    Timer { id: later; property var f: null; onTriggered: f() }

    property var r: null
    function end() { return r.contentHeight - r.height; }
    Component.onCompleted: {
        Harness.configure();
        w = Harness.load(source, "log.owl");
        if (!w.ok) { fail(w.error); return; }
        w.inst.start();
        w.inst.setState("rows", rows(80));
        view.tree = w.inst.render("main");
        after(200, step1);
    }
    // 1. At the end, a finger dragged down 150 px reads back: the list moves, home never takes it.
    function step1() {
        view.layoutNow();
        r = list(view.root);
        if (!r) { fail("no list"); return; }
        if (Math.abs(r.scrollY - end()) > 1) { fail("list did not open at its end: " + r.scrollY + " of " + end()); return; }
        drag(300, 450, 15, 16, () => after(100, () => {
            if (homeTook) { fail("home took a drag the list could follow (down)"); return; }
            if (end() - r.scrollY < 100) { fail("down drag scrolled only " + (end() - r.scrollY)); return; }
            step2();
        }));
    }
    // 2. Back toward the end (finger up): still the list's.
    function step2() {
        const before = r.scrollY;
        drag(450, 380, 7, 40, () => after(100, () => {
            if (homeTook) { fail("home took a drag the list could follow (up)"); return; }
            if (r.scrollY <= before) { fail("up drag did not scroll toward the end"); return; }
            r.scrollTo(end());
            step3();
        }));
    }
    // 3. At the end, finger up: nothing left to scroll, so home gets it (the drawer).
    function step3() {
        drag(450, 300, 15, 16, () => after(100, () => {
            if (!homeTook) { fail("home did not get a drag past the list's end"); return; }
            if (Math.abs(r.scrollY - end()) > 1) { fail("list moved past its end"); return; }
            step4();
        }));
    }
    // 4. A quick drag down goes on after the release (momentum), and stays inside the list.
    function step4() {
        const start = r.scrollY;
        let atRelease = 0;
        drag(300, 420, 4, 16, () => {
            atRelease = r.scrollY;
            after(600, () => {
                if (homeTook) { fail("home took the quick drag"); return; }
                if (atRelease - r.scrollY < 20) { fail("no momentum: " + (start - atRelease) + " px dragged, then " + (atRelease - r.scrollY)); return; }
                if (r.scrollY < 0) { fail("momentum went past the start"); return; }
                step5();
            });
        });
    }
    // 5. A list that fits: every drag is home's.
    function step5() {
        w.inst.setState("rows", rows(3));
        view.tree = w.inst.render("main");
        after(200, () => {
            view.layoutNow();
            r = list(view.root);
            drag(300, 450, 15, 16, () => after(100, () => {
                if (!homeTook) { fail("home did not get a drag on a list that fits"); return; }
                console.log("PASS drag: the list keeps drags it can follow, with momentum; home gets the rest");
                Qt.quit();
            }));
        });
    }
}
