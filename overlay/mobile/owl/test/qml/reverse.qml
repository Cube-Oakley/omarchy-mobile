// A reversed lazy list (owl 11) through the real renderer, offscreen: it opens at its end, keeps the
// end in view when its rows change in place (a log whose newest line grows), and a reader who
// dragged up keeps their distance from the end. Run by render.sh; exits 1 on a failure.
import QtQuick
import "../.."
import "render.mjs" as Harness

Item {
    id: root
    width: 440
    height: 600
    property var w: null
    property int step: 0

    readonly property string source: 'widget "log" {
  meta { owl: 11 }
  state rows = []
  Column { lazy: true; reverse: true; fill: true; for l, i in rows key i { Text { text: l } } }
}'
    function rows(tail) {
        const out = [];
        for (let i = 0; i < 60; i++) out.push("line " + i + (i === 0 ? tail : ""));
        return out;
    }
    function fail(what) { console.log("FAIL reverse list: " + what); Qt.exit(1); }

    OwlView {
        id: view
        width: 420
        height: 360
        bridge: ({ dispatch: () => {}, draw: () => [], image: () => "", action: () => {}, report: m => root.fail(m) })
    }
    function list(node) {
        if (!node) return null;
        if (node.spec && node.spec.reverse) return node;
        for (let i = 0; i < node.kids.length; i++) {
            const found = list(node.kids[i]);
            if (found) return found;
        }
        return null;
    }
    Component.onCompleted: {
        Harness.configure();
        w = Harness.load(source, "log.owl");
        if (!w.ok) { fail(w.error); return; }
        w.inst.start();
        w.inst.setState("rows", rows(""));
        view.tree = w.inst.render("main");
        tick.start();
    }
    Timer {
        id: tick
        interval: 100
        repeat: true
        onTriggered: {
            view.layoutNow();
            const r = root.list(view.root);
            if (!r) { root.fail("no list"); return; }
            const gap = r.contentHeight - r.height - r.scrollY;
            if (root.step === 0) {
                if (Math.abs(gap) > 1) root.fail("doesn't open at its end (" + Math.round(gap) + " dp above it)");
                // The newest row (the first) wraps over more lines: the same rows by key, a taller list.
                root.w.inst.setState("rows", root.rows(" and a tail that wraps".repeat(10)));
            } else if (root.step === 1) {
                if (Math.abs(gap) > 1) root.fail("a growing row pushed the end " + Math.round(gap) + " dp out of view");
                r.scrollTo(r.scrollY - 150);
                root.w.inst.setState("rows", root.rows(" and a tail that wraps".repeat(14)));
            } else {
                if (Math.abs(gap - 150) > 1) root.fail("a reader 150 dp up the list is now " + Math.round(gap) + " dp from its end");
                console.log("ok reverse list keeps its end");
                Qt.exit(0);
                return;
            }
            view.tree = root.w.inst.render("main");
            root.step++;
        }
    }
}
