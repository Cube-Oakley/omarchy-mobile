import QtQuick
import "OwlShared.js" as OwlShared
import "OwlLayout.js" as OwlLayout

// Shows one OWL render tree (owl.mjs's render("main") or ("screen")): a
// Column of its nodes inside the root's padding and background, as
// omalauncher's WidgetContent has it. The widget gives it a tree and a
// bridge back to the running widget; the view draws, lays out and passes
// taps on. It runs no widget code of its own.
Item {
    id: view
    property var tree: null
    // The running widget: dispatch(id, args), draw(canvas, w, h) -> ops,
    // image(src) -> url, action(name, args), report(message).
    property var bridge: ({})
    // Where Popups show: over everything, the home screen, when it's set.
    property Item overlay: view
    // The home screen (or an app's window), told when a field here takes or
    // lets go of the keys (owlTyping(view, on)) and when a tap on one wants
    // the keyboard (owlKeyboard()).
    property var host: null
    // Long presses are the home screen's on a tile; a screen's own.
    property bool longPresses: false
    // An Input's `focus` raises the keyboard only on a screen (or an app).
    property bool inputFocus: false
    // The Input that has the keys, if any: while there is one the host lets
    // its window take keys and shows the on-screen keyboard.
    property Item focusedInput: null
    readonly property bool typing: focusedInput !== null
    onTypingChanged: if (host && host.owlTyping) host.owlTyping(view, typing)
    onKeyboardWanted: if (host && host.owlKeyboard) host.owlKeyboard()
    Component.onDestruction: if (typing && host && host.owlTyping) host.owlTyping(view, false)
    // The theme, as omalauncher names it.
    property var colors: ({ foreground: "#a9b1d6", muted: "#565f89", accent: "#7aa2f7", surface: "#24283b",
                            border: "#414868", background: "#1a1b26" })
    property string fontFamily: "monospace"
    property string iconFamily: fontFamily
    // The corner style: 0 square, 0.5 soft, 1 round.
    property real corners: 1
    // The corner of the root's background (the tile's frame inside).
    property real radius: 0
    // The widget's OWL level, set by refresh() before any node reads it: as
    // a binding on tree it was still the old value while refresh() (also
    // run by tree's change) built the nodes, so every node of a widget
    // sized itself as level 1, and a Text in a Row took the whole row from
    // the ones after it (owl 10 sizes it to its text).
    property int level: 1

    property int nodeCount: 0
    property var root: null
    property var canvases: []
    property bool layoutPending: false
    property int fontGeneration: 0
    property var fontLoaders: ({})
    readonly property Component nodeComponent: Qt.createComponent(Qt.resolvedUrl("OwlNode.qml"))
    readonly property alias popupLayer: popupLayer
    signal laidOut()
    // A tap on an Input: the keyboard again, also when it still has focus
    // but the keyboard was put away.
    signal keyboardWanted()
    // A node ran its onLongPress, so the long press isn't the home screen's.
    signal longPressTaken()

    onTreeChanged: refresh()
    onRadiusChanged: refresh()
    onWidthChanged: scheduleLayout()
    onHeightChanged: scheduleLayout()

    // The tree as a Column (omalauncher's tile is one, with no gap), with
    // the root's padding, background and tap.
    function refresh() {
        if (!tree) {
            if (root) root.destroy();
            root = null;
            return;
        }
        level = tree.level ? tree.level : 1;
        const props = { gap: 0, radius: radius };
        const given = tree.props || {};
        if (given.padding !== undefined && given.padding !== null) props.padding = given.padding;
        if (given.background !== undefined && given.background !== null) props.background = given.background;
        const top = { type: "Column", key: tree.key || "main", props: props, handlers: tree.handlers || {},
                      children: tree.children || [] };
        if (!root) root = makeNode(view, null, 0, "");
        if (root) root.update(top);
        scheduleLayout();
    }

    function makeNode(parent, holder, depth, parentKind) {
        if (nodeComponent.status !== Component.Ready) {
            console.warn("OWL_RENDER " + nodeComponent.errorString());
            return null;
        }
        return nodeComponent.createObject(parent, { view: view, holder: holder, depth: depth, parentKind: parentKind });
    }

    // ---- layout: one pass over the whole tree, once per change ----

    property double windowStart: 0
    property int windowPasses: 0
    function scheduleLayout() {
        if (layoutPending) return;
        layoutPending = true;
        Qt.callLater(view.layoutNow);
    }
    function layoutNow() {
        layoutPending = false;
        if (!root || width <= 0 || height <= 0) return;
        // A layout that keeps changing what it measures (a size that feeds
        // back into itself) stops here rather than spinning.
        const now = Date.now();
        if (now - windowStart > 1000) { windowStart = now; windowPasses = 0; }
        if (++windowPasses > 40) {
            if (windowPasses === 41) report("layout: kept changing; stopped for a moment");
            return;
        }
        OwlLayout.layout(root, width, height);
        placePopups();
        laidOut();
    }

    // Popups are laid out on their own, at the start of the node that holds
    // them, below it (or above), on the other side when there's no room.
    function collectPopups(node, out) {
        if (!node) return;
        for (let i = 0; i < node.popups.length; i++) {
            out.push(node.popups[i]);
            collectPopups(node.popups[i], out);
        }
        for (let j = 0; j < node.kids.length; j++) collectPopups(node.kids[j], out);
    }
    property var openPopups: []
    function placePopups() {
        const list = [];
        collectPopups(root, list);
        openPopups = list;
        const W = popupLayer.width, H = popupLayer.height;
        for (let i = 0; i < list.length; i++) {
            const pop = list[i];
            OwlLayout.layoutPopup(pop, W, H);
            const anchor = pop.holder || root;
            const top = anchor.mapToItem(popupLayer, 0, 0);
            const bottom = anchor.mapToItem(popupLayer, 0, anchor.height);
            const up = top.y - pop.mh, down = bottom.y;
            const y = pop.p.position === "above" ? (up >= 0 || down + pop.mh > H ? up : down)
                                                 : (down + pop.mh <= H || up < 0 ? down : up);
            pop.x = Math.max(0, Math.min(W - pop.mw, top.x));
            pop.y = Math.max(0, Math.min(H - pop.mh, y));
        }
    }

    // ---- input ----

    // Every node under a finger hears the same tap; like Compose, only the
    // innermost one that takes taps runs its handler.
    property var pendingTap: null
    function offerTap(depth, id, args) {
        if (!pendingTap) Qt.callLater(view.flushTap);
        if (!pendingTap || depth > pendingTap.depth) pendingTap = { depth: depth, id: id, args: args };
    }
    function flushTap() {
        const tap = pendingTap;
        pendingTap = null;
        if (tap) dispatch(tap.id, tap.args);
    }
    function dispatch(id, args) { if (bridge.dispatch) bridge.dispatch(id, args); }
    function fieldFocus(field, on) {
        if (on) focusedInput = field;
        else if (focusedInput === field) focusedInput = null;
    }
    // The page went away (home left, a face out of view): its field lets go.
    function dropFocus() { if (focusedInput) focusedInput.focus = false; }
    function action(name, args) { if (bridge.action) bridge.action(name, args); }
    function report(message) { if (bridge.report) bridge.report(message); }
    function draw(key, w, h) { return bridge.draw ? bridge.draw(key, w, h) || [] : []; }
    function image(src) { return src && bridge.image ? bridge.image(src) || "" : ""; }

    // ---- animation ----

    function rememberCanvas(node) { if (canvases.indexOf(node) < 0) canvases.push(node); }
    function forgetCanvas(node) {
        const at = canvases.indexOf(node);
        if (at >= 0) canvases.splice(at, 1);
    }
    // One frame of an animated widget: every canvas draws again.
    function frame() {
        for (let i = 0; i < canvases.length; i++) canvases[i].frameDraw();
    }
    // A tween's duration, or about how long a spring takes to settle.
    function animDuration(spec) {
        if (!spec) return 0;
        if (spec.type === "tween") return Math.max(0, Math.min(10, typeof spec.duration === "number" ? spec.duration : 0.3)) * 1000;
        const damping = Math.max(0.05, typeof spec.damping === "number" ? spec.damping : 0.6);
        const stiffness = Math.max(1, typeof spec.stiffness === "number" ? spec.stiffness : 300);
        return Math.max(150, Math.min(1200, 4000 / (damping * Math.sqrt(stiffness))));
    }
    function animEasing(spec) {
        if (!spec) return Easing.Linear;
        if (spec.type === "spring") return (spec.damping === undefined ? 0.6 : spec.damping) < 1 ? Easing.OutBack : Easing.OutCubic;
        return spec.easing === "linear" ? Easing.Linear : spec.easing === "in" ? Easing.InCubic
             : spec.easing === "out" ? Easing.OutCubic : Easing.InOutCubic;
    }

    // ---- text ----

    // A Text's `font`: a word, or since owl 10 a font of the widget's own
    // (an asset, a file or a URL), the default font until it has loaded.
    function fontFor(name) {
        fontGeneration;
        if (!name || name === "mono") return fontFamily;
        if (name === "sans") return "sans-serif";
        if (name === "serif") return "serif";
        if (name === "icon") return iconFamily;
        if (level < 10) return fontFamily;
        let loader = fontLoaders[name];
        if (!loader) {
            const url = image(name);
            if (!url) return fontFamily;
            loader = fontLoader.createObject(view, { source: url });
            fontLoaders[name] = loader;
        }
        return loader.status === FontLoader.Ready ? loader.name : fontFamily;
    }
    Component {
        id: fontLoader
        FontLoader {
            onStatusChanged: if (status === FontLoader.Ready) { view.fontGeneration++; view.scheduleLayout(); }
        }
    }
    function escapeHtml(s) {
        return String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/\n/g, "<br>");
    }
    // A Text's spans as rich text: each piece styled on its own.
    function spansHtml(spans) {
        let html = "<span style=\"white-space:pre-wrap\">";
        for (let i = 0; i < spans.length; i++) {
            const s = spans[i] || {};
            const style = [];
            if (s.color) style.push("color:" + OwlShared.css(s.color));
            if (typeof s.fontSize === "number") style.push("font-size:" + Math.max(1, s.fontSize) + "px");
            if (typeof s.fontWeight === "number") style.push("font-weight:" + Math.round(Math.max(100, Math.min(900, s.fontWeight)) / 100) * 100);
            else if (s.bold === true) style.push("font-weight:bold");
            else if (s.bold === false) style.push("font-weight:normal");
            if (s.italic === true) style.push("font-style:italic");
            if (typeof s.letterSpacing === "number") style.push("letter-spacing:" + s.letterSpacing + "px");
            if (s.font) style.push("font-family:'" + fontFor(s.font) + "'");
            html += "<span style=\"" + style.join(";") + "\">" + escapeHtml(s.text === undefined || s.text === null ? "" : s.text) + "</span>";
        }
        return html + "</span>";
    }

    // Popups, over the overlay; a tap beside them dismisses them.
    Item {
        id: popupLayer
        parent: view.overlay
        anchors.fill: parent
        z: 1000
        visible: view.openPopups.length > 0
        onWidthChanged: if (visible) view.scheduleLayout()
        MouseArea {
            anchors.fill: parent
            z: -1
            onClicked: {
                const list = view.openPopups;
                for (let i = 0; i < list.length; i++) {
                    const id = list[i].node.handlers ? list[i].node.handlers.onDismiss : null;
                    if (id) view.dispatch(id, []);
                }
            }
        }
    }
}
