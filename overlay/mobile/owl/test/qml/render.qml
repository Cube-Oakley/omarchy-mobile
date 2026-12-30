// Draws OWL widgets through the real renderer (OwlView, OwlNode, OwlLayout, OwlPaint), offscreen,
// with fake source data, and checks each one lays out into items without errors:
//   overlay/mobile/owl/test/qml/render.sh [--shots DIR] FILE.owl ...
// (render.sh also fails on any QML warning the renderer prints). Exits 1 on a failure.
// Ported from omalauncher's OWL language (MIT, Copyright (c) 2026 Simon Schubert and contributors).
import QtQuick
import "../.."
import "render.mjs" as Harness

Rectangle {
    id: root
    width: 440
    height: 1300
    color: "#1a1b26"

    readonly property var args: Qt.application.arguments
    readonly property var files: args.filter(a => /\.owl$/.test(a))
    readonly property string shots: {
        const at = args.indexOf("--shots");
        return at >= 0 && at + 1 < args.length ? args[at + 1] : "";
    }
    // An omalauncher cell: a sixth of a 412 dp wide phone.
    readonly property real cell: 412 / 6
    property int index: -1
    property int failed: 0
    property int passed: 0
    property var current: null
    property var log: []

    property bool currentFailed: false
    function fail(what) { failed++; currentFailed = true; log.push("FAIL " + what); }

    function bridgeFor(getView, which) {
        return {
            dispatch: (id, args) => {
                if (!root.current) return;
                root.current.inst.dispatch(id, args);
                getView().tree = root.current.inst.render(which);
            },
            draw: (key, w, h) => root.current ? root.current.inst.draw(key, w, h) : [],
            image: src => root.current && src.indexOf("asset:") === 0 ? root.current.inst.assetUrl(src.slice(6)) || "" : "",
            action: (name, args) => { if (root.current) root.current.actions.push("tap:" + name); },
            report: message => { if (root.current) root.current.errors.push("render: " + message); }
        };
    }

    // A tile framed as the home screen frames one, and a widget's screen.
    Rectangle {
        id: tileFrame
        x: 12
        y: 12
        width: tile.width + 4
        height: tile.height + 4
        color: "#e01a1b26"
        border.width: 2
        border.color: "#47c0caf5"
        radius: 10
        OwlView {
            id: tile
            x: 2
            y: 2
            colors: Harness.THEME
            fontFamily: "JetBrainsMono Nerd Font"
            corners: 1
            radius: 8
            bridge: root.bridgeFor(() => tile, "main")
        }
    }
    Rectangle {
        id: screenFrame
        x: 12
        y: 440
        width: 412
        height: 860
        color: "#1a1b26"
        border.width: 1
        border.color: "#414868"
        OwlView {
            id: screen
            anchors.fill: parent
            colors: Harness.THEME
            fontFamily: "JetBrainsMono Nerd Font"
            longPresses: true
            inputFocus: false
            bridge: root.bridgeFor(() => screen, "screen")
        }
    }

    Timer { id: settle; interval: 250; onTriggered: root.check() }

    Component.onCompleted: {
        Harness.configure();
        next();
    }

    function next() {
        index++;
        if (index >= files.length) { finish(); return; }
        const file = files[index];
        const x = new XMLHttpRequest();
        x.onreadystatechange = () => {
            if (x.readyState !== XMLHttpRequest.DONE) return;
            show(file.substring(file.lastIndexOf("/") + 1), x.responseText);
        };
        x.open("GET", "file://" + file);
        x.send();
    }

    function show(name, text) {
        tile.tree = null;
        screen.tree = null;
        const w = Harness.load(text, name);
        if (!w.ok) { fail(name + ": " + w.error); next(); return; }
        w.name = name;
        current = w;
        // A face is a whole page; a widget its cells, less the frame.
        const size = w.program.isFace ? [6, 12.5] : w.program.size || [3, 3];
        tile.width = Math.round(size[0] * cell) - 8;
        tile.height = Math.round(size[1] * cell) - 8;
        Harness.feed(w, size[0], size[1], tile.width, tile.height);
        tile.tree = w.inst.render("main");
        if (w.program.hasScreen) screen.tree = w.inst.render("screen");
        settle.restart();
    }

    // Items that came out with a size: what a widget shows.
    function sized(item) {
        let n = 0;
        for (let i = 0; i < item.children.length; i++) {
            const c = item.children[i];
            if (c.visible && c.width > 0 && c.height > 0) n++;
            n += sized(c);
        }
        return n;
    }

    function check() {
        const w = current;
        const tree = tile.tree;
        if (tree && tree.children.length > 0 && tile.nodeCount < 2) fail(w.name + ": no items for " + tree.children.length + " nodes");
        if (tree && tree.children.length > 0 && sized(tile) === 0) fail(w.name + ": nothing came out with a size");
        // Press every handler once, then draw a few animation frames.
        Harness.handlers(tree).forEach(h => tile.bridge.dispatch(h.id, h.args));
        if (screen.tree) Harness.handlers(screen.tree).forEach(h => screen.bridge.dispatch(h.id, h.args));
        if (w.program.animated) {
            for (let f = 0; f < 3; f++) {
                w.inst.setEnv("time", 3 + f / 30);
                tile.frame();
            }
        }
        tile.layoutNow();
        screen.layoutNow();
        if (args.indexOf("--dump") >= 0) dump(tile.root, "");
        const bad = Harness.internalErrors(w);
        if (bad.length) fail(w.name + ": " + bad.join(" | "));
        const done = () => {
            if (currentFailed) { currentFailed = false; next(); return; }
            log.push("ok " + w.name + ": " + tile.nodeCount + " items" + (screen.tree ? ", screen " + screen.nodeCount : "")
                     + (w.errors.length ? " (reports: " + w.errors.slice(0, 3).join(" | ") + ")" : ""));
            passed++;
            next();
        };
        if (!shots) { done(); return; }
        const base = shots + "/" + w.name.replace(/\.owl$/, "");
        tileFrame.grabToImage(result => {
            result.saveToFile(base + ".png");
            if (!screen.tree) { done(); return; }
            screenFrame.grabToImage(more => { more.saveToFile(base + ".screen.png"); done(); });
        });
    }

    // --dump: every node's kind and geometry, for working on the layout.
    function dump(node, indent) {
        if (!node) return;
        const s = node.spec;
        console.log(indent + node.kind + " " + Math.round(node.x) + "," + Math.round(node.y) + " " + Math.round(node.width) + "x" + Math.round(node.height)
                    + (node.textItem ? " text " + Math.round(node.textItem.width) + "x" + Math.round(node.textItem.height) + " \"" + String(node.textItem.text).slice(0, 30) + "\" lc=" + node.textItem.lineCount + " max=" + node.textItem.maximumLineCount + " trunc=" + node.textItem.truncated + " cw=" + node.textItem.contentWidth + " el=" + node.textItem.elide + " wm=" + node.textItem.wrapMode : ""));
        for (let i = 0; i < node.kids.length; i++) dump(node.kids[i], indent + "  ");
    }

    function finish() {
        console.log(log.join("\n"));
        console.log("OWL render: " + passed + " drawn, " + failed + " failed");
        Qt.exit(failed > 0 ? 1 : 0);
    }
}
