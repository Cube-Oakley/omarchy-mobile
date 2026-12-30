import QtQuick
import QtQuick.Effects
import QtQuick.Window
import "OwlShared.js" as OwlShared
import "OwlLayout.js" as OwlLayout
import "OwlPaint.js" as OwlPaint

// One node of an OWL render tree (owl.mjs's render()), and its children.
// A new render updates the node in place: it rebinds only when what it
// shows changed (its signature), and keeps its children by key, so a
// clock ticking redraws one Text instead of rebuilding the tile. Its size
// and place are set by OwlLayout from the view; nothing here binds them.
Item {
    id: self
    property var view: null
    // The node this one sits in, and that node's kind (which decides how a
    // Text or a weight sizes).
    property var holder: null
    property string parentKind: ""
    property int depth: 0

    property var node: ({ type: "", key: "", props: ({}), handlers: ({}), children: [] })
    property string sig: ""
    property var spec: null
    readonly property string kind: node.type || ""
    readonly property var p: node.props || ({})
    readonly property var anims: node.animations || ({})
    readonly property string tapId: node.handlers && node.handlers.onTap ? node.handlers.onTap : ""
    readonly property string longId: node.handlers && node.handlers.onLongPress && view && view.longPresses ? node.handlers.onLongPress : ""
    readonly property string dragId: node.handlers && node.handlers.onDrag ? node.handlers.onDrag : ""

    // Set by OwlLayout.
    property real mw: 0
    property real mh: 0
    property real contentHeight: 0
    property var flowLines: null
    property real gridCell: 0
    property var gridHeights: null

    // Children by key; Popups are kept apart, in the view's popup layer.
    property var kids: []
    property var popups: []
    property var keyMap: ({})

    // A Canvas's drawing calls, and the size (dp) they were made for.
    property var ops: []
    property string opsJson: ""
    property var drawn: null
    property real scrollY: 0

    readonly property var textItem: visual.item && visual.item.textItem !== undefined ? visual.item.textItem : null
    readonly property var imageItem: visual.item && visual.item.imageItem !== undefined ? visual.item.imageItem : null
    readonly property var pad: spec ? spec.pad : [0, 0, 0, 0]

    readonly property bool isContainer: ["Column", "Row", "Flow", "Box", "Grid", "Popup"].indexOf(kind) >= 0
    readonly property bool hasBackground: p.background !== undefined && p.background !== null
    readonly property bool gradientBackground: hasBackground && typeof p.background === "object"
    readonly property real borderWidth: typeof p.border === "number" && p.border > 0 ? p.border : 0
    // A Popup is framed like a menu unless it has a frame of its own.
    readonly property bool popupFrame: kind === "Popup" && !hasBackground && p.border === undefined
    readonly property real cornerRadius: typeof p.radius === "number" ? Math.max(0, p.radius)
                                         : (p.border !== undefined || kind === "Popup") && view ? 8 * view.corners : 0

    function num(v, fallback) { return typeof v === "number" && isFinite(v) ? v : fallback; }
    function color(v, fallback) { return typeof v === "string" ? v : fallback; }

    opacity: Math.max(0, Math.min(1, num(p.opacity, 1)))
    rotation: num(p.rotation, 0)
    scale: num(p.scale, 1)
    clip: p.clip === true || (spec !== null && spec.scroll)
    Behavior on opacity { enabled: !!self.anims.opacity; NumberAnimation { duration: self.view.animDuration(self.anims.opacity); easing.type: self.view.animEasing(self.anims.opacity) } }
    Behavior on rotation { enabled: !!self.anims.rotation; NumberAnimation { duration: self.view.animDuration(self.anims.rotation); easing.type: self.view.animEasing(self.anims.rotation) } }
    Behavior on scale { enabled: !!self.anims.scale; NumberAnimation { duration: self.view.animDuration(self.anims.scale); easing.type: self.view.animEasing(self.anims.scale) } }

    // ---- updating from a render ----

    // n: this node in the new tree. Returns nothing; the view lays out once
    // after the whole tree is updated.
    function update(n) {
        const next = OwlShared.signature(n);
        if (next !== sig) {
            sig = next;
            node = n;
            respec();
            view.scheduleLayout();
        }
        if (isContainer) syncKids(n.children || []);
        if (kind === "Canvas") takeOps(n);
    }

    // How it sizes: from its props, its holder's kind and whether its holder
    // is a Column as wide as its content (owl 11); when its own say about
    // that changes, its children's sizing changes with it.
    function respec() {
        const wasHug = spec ? !!spec.hug : false;
        spec = OwlLayout.spec(node, parentKind, view.level, holder && holder.spec ? !!holder.spec.hug : false);
        if (!!spec.hug !== wasHug) {
            for (let i = 0; i < kids.length; i++) kids[i].respec();
        }
    }

    // A list from its end (lazy, reverse) shows its end when it first lays
    // out and whenever its items change, as new search results start at the
    // bar, where the best one is.
    property bool stickEnd: true

    function syncKids(children) {
        const next = {};
        const list = [];
        const pops = [];
        let changed = children.length !== kids.length + popups.length;
        for (let i = 0; i < children.length; i++) {
            const c = children[i];
            let item = keyMap[c.key];
            if (item && item.kind !== c.type) item = null;
            if (!item) {
                item = view.makeNode(c.type === "Popup" ? view.popupLayer : body, self, depth + 1, kind === "Flow" || (kind === "Row" && p.wrap === true) ? "Flow" : kind);
                if (!item) continue;
                changed = true;
            }
            item.update(c);
            item.z = i;
            next[c.key] = item;
            if (c.type === "Popup") pops.push(item);
            else {
                if (kids[list.length] !== item) changed = true;
                list.push(item);
            }
        }
        for (const key in keyMap) {
            if (next[key] !== keyMap[key]) keyMap[key].destroy();
        }
        keyMap = next;
        if (changed) {
            kids = list;
            popups = pops;
            if (spec && spec.reverse) stickEnd = true;
            view.scheduleLayout();
        }
    }

    // The view counts its nodes (for tests) and keeps a list of canvases
    // (for animation frames).
    Component.onCompleted: if (view) view.nodeCount++
    Component.onDestruction: {
        // Popups live in the view's popup layer, not in this node: they go
        // with it by hand.
        for (let i = 0; i < popups.length; i++) popups[i].destroy();
        if (!view) return;
        view.nodeCount--;
        view.forgetCanvas(self);
        if (popups.length) view.scheduleLayout();
    }

    // ---- Canvas ----

    function innerSize() { return [Math.max(0, width - pad[0] - pad[2]), Math.max(0, height - pad[1] - pad[3])]; }
    function takeOps(n) {
        view.rememberCanvas(self);
        const inner = innerSize();
        let next = n.draw || [];
        let size = n.drawSize || [0, 0];
        if (inner[0] > 0 && inner[1] > 0 && (Math.abs(size[0] - inner[0]) > 0.5 || Math.abs(size[1] - inner[1]) > 0.5)) {
            next = view.draw(n.canvas, inner[0], inner[1]);
            size = inner;
        }
        setOps(next, size, false);
    }
    function setOps(next, size, always) {
        const json = always ? "" : JSON.stringify(next);
        drawn = size;
        if (!always && json === opsJson) return;
        opsJson = json;
        ops = next;
        if (visual.item && visual.item.canvasItem) visual.item.canvasItem.requestPaint();
    }
    // A frame of an animated widget: its calls again at the current time.
    function frameDraw() {
        const inner = innerSize();
        if (inner[0] <= 0 || inner[1] <= 0) return;
        setOps(view.draw(node.canvas, inner[0], inner[1]), inner, true);
    }
    // After layout: drawn again when the canvas came out another size.
    // A list from its end keeps its place counted from the end, as
    // omalauncher's reversed lazy lists do: rows growing or changing at
    // the bottom (a log's newest lines) don't push the end out of view.
    function laidOut() {
        if (spec && spec.reverse) {
            if (stickEnd) {
                stickEnd = false;
                endGap = 0;
            }
            scrollTo(contentHeight - height - endGap);
        }
        if (kind !== "Canvas") return;
        const inner = innerSize();
        if (inner[0] <= 0 || inner[1] <= 0) return;
        if (!drawn || Math.abs(drawn[0] - inner[0]) > 0.5 || Math.abs(drawn[1] - inner[1]) > 0.5)
            setOps(view.draw(node.canvas, inner[0], inner[1]), inner, false);
    }

    // ---- text ----

    readonly property string textStyle: typeof p.style === "string" ? p.style : ""
    readonly property real fontPx: num(p.fontSize, textStyle === "huge" ? 44 : textStyle === "title" ? 20
                                                 : textStyle === "small" || textStyle === "label" ? 11 : 13)
    readonly property int fontWeight: typeof p.fontWeight === "number" ? Math.max(1, Math.min(1000, p.fontWeight))
                                      : p.bold === true ? Font.Bold : Font.Normal
    readonly property string fontFamily: view ? view.fontFor(p.font) : ""
    readonly property color textColor: color(p.color, textStyle === "muted" || textStyle === "label" ? view.colors.muted : view.colors.foreground)
    readonly property int maxLines: typeof p.maxLines === "number" ? Math.max(1, p.maxLines)
                                    : textStyle === "huge" || textStyle === "title" ? 1 : 100000
    readonly property bool spanned: Array.isArray(p.spans)
    readonly property string richText: spanned ? view.spansHtml(p.spans) : ""

    // ---- the node itself ----

    // Its background: a color (animatable), or since owl 10 a gradient.
    Rectangle {
        anchors.fill: parent
        visible: (self.hasBackground && !self.gradientBackground) || self.borderWidth > 0 || self.popupFrame
        color: self.popupFrame ? self.view.colors.background : self.gradientBackground ? "transparent" : self.color(self.p.background, "transparent")
        radius: self.cornerRadius
        border.width: self.popupFrame ? 2 : self.borderWidth
        border.color: self.popupFrame ? self.view.colors.accent : self.color(self.p.borderColor, self.view.colors.border)
        Behavior on color { enabled: !!self.anims.background; ColorAnimation { duration: self.view.animDuration(self.anims.background) } }
    }
    Loader {
        anchors.fill: parent
        active: self.gradientBackground
        sourceComponent: Canvas {
            onPaint: {
                const ctx = getContext("2d");
                const g = self.p.background;
                ctx.reset();
                ctx.clearRect(0, 0, width, height);
                if (!g || typeof g !== "object") return;
                // Its points are fractions of the node; a radius is one of its longer side.
                const scaled = g.type === "radial"
                    ? { type: "radial", cx: g.cx * width, cy: g.cy * height, r: g.r * Math.max(width, height), colors: g.colors }
                    : { type: "linear", x0: g.x0 * width, y0: g.y0 * height, x1: g.x1 * width, y1: g.y1 * height, colors: g.colors };
                ctx.beginPath();
                if (self.cornerRadius > 0) ctx.roundedRect(0, 0, width, height, self.cornerRadius, self.cornerRadius);
                else ctx.rect(0, 0, width, height);
                ctx.fillStyle = OwlPaint.style(ctx, scaled);
                ctx.fill();
            }
            onWidthChanged: requestPaint()
            onHeightChanged: requestPaint()
            Connections { target: self; function onSigChanged() { requestPaint(); } }
        }
    }

    // Taps, long presses and drags, on nodes that have them. A tap goes to
    // the deepest node under the finger, as in omalauncher (the view picks).
    Loader {
        anchors.fill: parent
        active: self.tapId !== "" || self.longId !== "" || self.dragId !== ""
        sourceComponent: Item {
            TapHandler {
                id: tapper
                enabled: self.tapId !== "" || self.longId !== ""
                gesturePolicy: TapHandler.DragThreshold
                longPressThreshold: self.longId !== "" ? 0.5 : 3600
                onTapped: point => { if (self.tapId) self.view.offerTap(self.depth, self.tapId, [point.position.x, point.position.y]); }
                onLongPressed: if (self.longId) {
                    self.view.longPressTaken();
                    self.view.offerTap(self.depth, self.longId, [tapper.point.position.x, tapper.point.position.y]);
                }
            }
            DragHandler {
                enabled: self.dragId !== ""
                target: null
                property point last: Qt.point(0, 0)
                onActiveChanged: if (active) last = activeTranslation
                onActiveTranslationChanged: {
                    if (!active) return;
                    const dx = activeTranslation.x - last.x, dy = activeTranslation.y - last.y;
                    last = activeTranslation;
                    self.view.dispatch(self.dragId, [dx, dy, centroid.position.x, centroid.position.y]);
                }
            }
        }
    }

    // A Column with scroll: true (or a lazy list) scrolls by dragging, with
    // momentum, and by the wheel. The home screen's own vertical drag (down
    // the shade, up the drawer) took every drag over from it (the herdr
    // widget's live view never scrolled, October 22), so a drag the list can
    // follow is the list's (TakeOverForbidden), and one it can't (at either
    // end, or in a list that fits) is left to home as before. The direction
    // is known on activation: the finger has moved past the threshold then.
    Loader {
        anchors.fill: parent
        active: self.spec !== null && self.spec.scroll
        sourceComponent: Item {
            id: scroller
            // Constant deceleration (an OutQuad curve), in px/s and px/s².
            readonly property real flingCap: 5000
            readonly property real flingSlow: 3000
            property real flingY: 0
            onFlingYChanged: if (fling.running) self.scrollTo(flingY)
            NumberAnimation { id: fling; target: scroller; property: "flingY"; easing.type: Easing.OutQuad }
            function flingFrom(v) {
                v = Math.max(-flingCap, Math.min(flingCap, v));
                if (Math.abs(v) < 100) return;
                fling.from = self.scrollY;
                fling.to = self.scrollY + Math.sign(v) * v * v / (2 * flingSlow);
                fling.duration = Math.abs(v) / flingSlow * 1000;
                fling.restart();
            }
            // A new touch stops a fling.
            PointHandler { onActiveChanged: if (active) fling.stop() }
            DragHandler {
                id: drag
                target: null
                xAxis.enabled: false
                property real from: 0
                property bool claimed: false
                property real speed: 0
                property int homeMay: PointerHandler.CanTakeOverFromAnything
                Component.onCompleted: homeMay = grabPermissions
                onActiveChanged: {
                    if (active) {
                        fling.stop();
                        from = self.scrollY;
                        speed = 0;
                        const down = centroid.position.y - centroid.pressPosition.y > 0;
                        claimed = down ? self.scrollY > 0.5 : self.scrollY < self.contentHeight - self.height - 0.5;
                        grabPermissions = claimed ? PointerHandler.TakeOverForbidden : homeMay;
                        return;
                    }
                    // Released (not taken over: home never could): momentum.
                    if (claimed) scroller.flingFrom(-speed);
                    claimed = false;
                    grabPermissions = homeMay;
                }
                onActiveTranslationChanged: if (active) {
                    self.scrollTo(from - activeTranslation.y);
                    speed = centroid.velocity.y;
                }
            }
            WheelHandler { onWheel: event => self.scrollTo(self.scrollY - event.angleDelta.y / 2) }
        }
    }
    function scrollTo(y) {
        scrollY = Math.max(0, Math.min(Math.max(0, contentHeight - height), y));
        endGap = Math.max(0, contentHeight - height - scrollY);
    }
    // How far the view is from the end (a reversed list keeps it).
    property real endGap: 0

    // Children (containers), moved by scrolling.
    Item {
        id: body
        y: -self.scrollY
        width: self.width
        height: Math.max(self.height, self.contentHeight)
    }

    // The area inside the padding.
    readonly property real innerWidth: Math.max(0, width - pad[0] - pad[2])
    readonly property real innerHeight: Math.max(0, height - pad[1] - pad[3])

    // What a leaf shows, inside its padding. The Loader leaves its item's
    // size alone: a Text's width is the layout's to set (a wrapped Text
    // resized from outside kept its old lines), the others follow the node.
    Loader {
        id: visual
        x: self.pad[0]
        y: self.pad[1]
        sourceComponent: self.kind === "Text" ? textVisual : self.kind === "Button" ? buttonVisual
                       : self.kind === "Progress" ? progressVisual : self.kind === "Ring" ? ringVisual
                       : self.kind === "Sparkline" ? sparklineVisual : self.kind === "Image" ? imageVisual
                       : self.kind === "Canvas" ? canvasVisual : self.kind === "Shader" ? shaderVisual
                       : self.kind === "Slider" ? sliderVisual : self.kind === "Input" ? inputVisual
                       : self.kind === "Terminal" ? terminalVisual : null
    }

    Component {
        id: textVisual
        Text {
            id: label
            readonly property Item textItem: label
            text: self.spanned ? self.richText : (typeof self.p.text === "string" ? self.p.text : "")
            textFormat: self.spanned ? Text.RichText : Text.PlainText
            color: self.textColor
            font.family: self.fontFamily
            font.pixelSize: Math.max(1, self.fontPx)
            font.weight: self.fontWeight
            font.italic: self.p.italic === true
            font.letterSpacing: self.num(self.p.letterSpacing, 0)
            wrapMode: Text.Wrap
            maximumLineCount: self.maxLines
            elide: Text.ElideRight
            horizontalAlignment: self.p.align === "center" ? Text.AlignHCenter : self.p.align === "end" ? Text.AlignRight : Text.AlignLeft
            onImplicitWidthChanged: self.view.scheduleLayout()
            Behavior on color { enabled: !!self.anims.color; ColorAnimation { duration: self.view.animDuration(self.anims.color) } }
        }
    }

    // A Button is its text in a thin frame of its color.
    Component {
        id: buttonVisual
        Rectangle {
            width: self.innerWidth
            height: self.innerHeight
            readonly property Item textItem: buttonLabel
            readonly property color tint: self.color(self.p.color, self.view.colors.accent)
            color: "transparent"
            radius: self.num(self.p.radius, 8 * self.view.corners)
            border.width: 1
            border.color: tint
            Text {
                id: buttonLabel
                anchors.centerIn: parent
                text: typeof self.p.text === "string" ? self.p.text : ""
                color: parent.tint
                font.family: self.view.fontFamily
                font.pixelSize: 13
                maximumLineCount: 1
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                onImplicitWidthChanged: self.view.scheduleLayout()
            }
        }
    }

    Component {
        id: progressVisual
        Rectangle {
            width: self.innerWidth
            height: self.innerHeight
            readonly property real fraction: Math.max(0, Math.min(1, self.num(self.p.value, 0) / Math.max(1e-6, self.num(self.p.max, 100))))
            property real shown: fraction
            Behavior on shown { enabled: !!self.anims.value; NumberAnimation { duration: self.view.animDuration(self.anims.value); easing.type: self.view.animEasing(self.anims.value) } }
            color: self.color(self.p.track, self.view.colors.surface)
            Rectangle {
                width: parent.width * parent.shown
                height: parent.height
                color: self.color(self.p.color, self.view.colors.accent)
            }
        }
    }

    // A circular gauge: `start` and `sweep` in degrees from 12 o'clock.
    Component {
        id: ringVisual
        Canvas {
            width: self.innerWidth
            height: self.innerHeight
            id: ring
            readonly property Item canvasItem: ring
            readonly property real fraction: Math.max(0, Math.min(1, self.num(self.p.value, 0) / Math.max(1e-6, self.num(self.p.max, 1))))
            property real shown: fraction
            Behavior on shown { enabled: !!self.anims.value; NumberAnimation { duration: self.view.animDuration(self.anims.value); easing.type: self.view.animEasing(self.anims.value) } }
            onShownChanged: requestPaint()
            onWidthChanged: requestPaint()
            onHeightChanged: requestPaint()
            Connections { target: self; function onSigChanged() { requestPaint(); } }
            onPaint: {
                const ctx = getContext("2d");
                ctx.reset();
                ctx.clearRect(0, 0, width, height);
                const t = self.num(self.p.thickness, 6);
                const r = (Math.min(width, height) - t) / 2;
                if (r <= 0) return;
                const start = (self.num(self.p.start, 0) - 90) * Math.PI / 180;
                const sweep = self.num(self.p.sweep, 360) * Math.PI / 180;
                ctx.lineWidth = t;
                ctx.lineCap = "round";
                ctx.beginPath();
                ctx.arc(width / 2, height / 2, r, start, start + sweep, sweep < 0);
                ctx.strokeStyle = OwlShared.css(String(self.color(self.p.track, self.view.colors.surface)));
                ctx.stroke();
                if (shown <= 0) return;
                ctx.beginPath();
                ctx.arc(width / 2, height / 2, r, start, start + sweep * shown, sweep < 0);
                ctx.strokeStyle = OwlShared.css(String(self.color(self.p.color, self.view.colors.accent)));
                ctx.stroke();
            }
        }
    }

    // A line of values, scaled to min..max (or to its peak, with headroom).
    Component {
        id: sparklineVisual
        Canvas {
            width: self.innerWidth
            height: self.innerHeight
            id: spark
            readonly property Item canvasItem: spark
            onWidthChanged: requestPaint()
            onHeightChanged: requestPaint()
            Connections { target: self; function onSigChanged() { requestPaint(); } }
            onPaint: {
                const ctx = getContext("2d");
                ctx.reset();
                ctx.clearRect(0, 0, width, height);
                const values = Array.isArray(self.p.values) ? self.p.values : [];
                if (values.length < 2 || width <= 0 || height <= 0) return;
                const lo = self.num(self.p.min, 0);
                let peak = values[0];
                for (let i = 1; i < values.length; i++) peak = Math.max(peak, values[i]);
                const hi = typeof self.p.max === "number" ? self.p.max : Math.max(lo + 1, lo + (peak - lo) * 1.15);
                const span = hi - lo || 1;
                ctx.beginPath();
                for (let i = 0; i < values.length; i++) {
                    const x = width * i / (values.length - 1);
                    const y = height * (1 - Math.max(0, Math.min(1, (values[i] - lo) / span)));
                    if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
                }
                const line = String(self.color(self.p.color, self.view.colors.accent));
                const area = self.p.area;
                if (area) {
                    ctx.save();
                    ctx.lineTo(width, height);
                    ctx.lineTo(0, height);
                    ctx.closePath();
                    if (typeof area === "string") ctx.fillStyle = OwlShared.css(area);
                    else { ctx.fillStyle = OwlShared.css(line); ctx.globalAlpha = 0.2; }
                    ctx.fill();
                    ctx.restore();
                    ctx.beginPath();
                    for (let i = 0; i < values.length; i++) {
                        const x = width * i / (values.length - 1);
                        const y = height * (1 - Math.max(0, Math.min(1, (values[i] - lo) / span)));
                        if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
                    }
                }
                ctx.lineWidth = self.num(self.p.thickness, 2);
                ctx.lineCap = "round";
                ctx.lineJoin = "round";
                ctx.strokeStyle = OwlShared.css(line);
                ctx.stroke();
            }
        }
    }

    // An image: an asset, a file, a web URL or an app's icon, resolved by
    // the host. `tint` paints it in one color.
    Component {
        id: imageVisual
        Item {
            width: self.innerWidth
            height: self.innerHeight
            readonly property Item imageItem: picture
            readonly property bool tinted: typeof self.p.tint === "string"
            // For screen readers (owl 11's label).
            Accessible.role: Accessible.Graphic
            Accessible.name: typeof self.p.label === "string" ? self.p.label : ""
            Image {
                id: picture
                anchors.fill: parent
                source: self.view.image(typeof self.p.src === "string" ? self.p.src : "")
                asynchronous: true
                smooth: true
                mipmap: true
                visible: !parent.tinted
                fillMode: self.p.fit === "cover" ? Image.PreserveAspectCrop : self.p.fit === "fill" ? Image.Stretch : Image.PreserveAspectFit
                clip: self.p.fit === "cover"
                onStatusChanged: self.view.scheduleLayout()
            }
            MultiEffect {
                anchors.fill: picture
                source: picture
                visible: parent.tinted
                colorization: 1
                colorizationColor: parent.tinted ? self.p.tint : "transparent"
                brightness: 1
            }
        }
    }

    Component {
        id: canvasVisual
        Canvas {
            width: self.innerWidth
            height: self.innerHeight
            id: drawing
            readonly property Item canvasItem: drawing
            onImageLoaded: requestPaint()
            onPaint: OwlPaint.paint(getContext("2d"), self.ops, {
                canvas: drawing, w: width, h: height, dpr: Screen.devicePixelRatio || 1,
                font: name => self.view.fontFor(name), image: src => self.view.image(src),
                error: message => self.view.report(message)
            })
        }
    }

    // AGSL shaders don't run here: a Shader shows its `fallback` color, or a
    // soft gradient of its first color uniform.
    Component {
        id: shaderVisual
        Rectangle {
            width: self.innerWidth
            height: self.innerHeight
            id: shader
            readonly property color tint: {
                const u = self.p.uniforms || {};
                for (const name in u) if (typeof u[name] === "string") return u[name];
                return self.view.colors.accent;
            }
            color: self.color(self.p.fallback, self.view.colors.surface)
            gradient: typeof self.p.fallback === "string" ? null : shade
            Gradient {
                id: shade
                GradientStop { position: 0; color: Qt.rgba(shader.tint.r, shader.tint.g, shader.tint.b, 0.45) }
                GradientStop { position: 1; color: self.view.colors.surface }
            }
        }
    }

    // A slider shows its value until a finger is on it; onChange gets the
    // chosen value when the finger lifts (every step with live: true), and
    // it holds that for a moment so a slow source doesn't jump it back.
    Component {
        id: sliderVisual
        Item {
            width: self.innerWidth
            height: self.innerHeight
            id: slider
            readonly property real low: self.num(self.p.min, 0)
            readonly property real high: self.num(self.p.max, 100) <= low ? low + 1 : self.num(self.p.max, 100)
            readonly property real step: self.num(self.p.step, 0)
            property var held: null
            property var sent: null
            readonly property real shownValue: held !== null ? held : self.num(self.p.value, low)
            readonly property real fraction: Math.max(0, Math.min(1, (shownValue - low) / (high - low)))
            readonly property color tint: self.color(self.p.color, self.view.colors.accent)
            function at(x) {
                const f = Math.max(0, Math.min(1, x / Math.max(1, width)));
                const v = low + f * (high - low);
                return step > 0 ? Math.max(low, Math.min(high, low + Math.round((v - low) / step) * step)) : v;
            }
            function send(v) {
                if (sent === v) return;
                sent = v;
                if (self.node.handlers && self.node.handlers.onChange) self.view.dispatch(self.node.handlers.onChange, [v]);
            }
            Timer { id: release; interval: 1500; onTriggered: slider.held = null }
            Rectangle { x: 0; y: parent.height / 2 - 2; width: parent.width; height: 4; color: self.color(self.p.track, self.view.colors.surface) }
            Rectangle { x: 0; y: parent.height / 2 - 2; width: parent.width * parent.fraction; height: 4; color: parent.tint }
            Rectangle {
                width: 10
                height: Math.min(parent.height, 20)
                x: (parent.width - width) * parent.fraction
                y: (parent.height - height) / 2
                radius: 3 * self.view.corners
                color: parent.tint
            }
            TapHandler {
                onTapped: point => { slider.sent = null; slider.held = slider.at(point.position.x); slider.send(slider.held); release.restart(); }
            }
            DragHandler {
                target: null
                yAxis.enabled: false
                onActiveChanged: {
                    if (active) { slider.sent = null; release.stop(); return; }
                    if (slider.held !== null) slider.send(slider.held);
                    release.restart();
                }
                onCentroidChanged: if (active) {
                    slider.held = slider.at(centroid.position.x);
                    if (self.p.live === true) slider.send(slider.held);
                }
            }
        }
    }

    // A one-line field. `text` replaces what's typed when it changes;
    // onChange gets the text as it's typed, onSubmit on Enter.
    Component {
        id: inputVisual
        Item {
            width: self.innerWidth
            height: self.innerHeight
            readonly property Item textItem: field
            TextInput {
                id: field
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                color: self.color(self.p.color, self.view.colors.foreground)
                font.family: self.view.fontFamily
                font.pixelSize: self.num(self.p.fontSize, 13)
                clip: true
                selectByMouse: true
                selectionColor: self.view.colors.accent
                readonly property var given: typeof self.p.text === "string" ? self.p.text : null
                onGivenChanged: if (given !== null && given !== text) text = given
                Component.onCompleted: {
                    if (given !== null) text = given;
                    if (self.p.focus === true && self.view.inputFocus) forceActiveFocus();
                }
                onTextEdited: if (self.node.handlers && self.node.handlers.onChange) self.view.dispatch(self.node.handlers.onChange, [text])
                // Its focus rather than active focus: a window that takes no
                // keys yet (the home screen's) has no active focus to give.
                onFocusChanged: if (self.view) self.view.fieldFocus(field, focus)
                // Beside TextInput's own press (the cursor), so a tap on a
                // field that has focus already brings the keyboard back.
                TapHandler {
                    onTapped: {
                        field.forceActiveFocus();
                        self.view.keyboardWanted();
                    }
                }
                onAccepted: {
                    if (self.node.handlers && self.node.handlers.onSubmit) self.view.dispatch(self.node.handlers.onSubmit, [text]);
                    if (self.p.clear === true) text = "";
                    focus = false;
                }
                Text {
                    anchors.fill: parent
                    visible: field.text === ""
                    text: typeof self.p.placeholder === "string" ? self.p.placeholder : ""
                    color: self.view.colors.muted
                    font: field.font
                    elide: Text.ElideRight
                }
            }
            Rectangle {
                visible: self.p.underline !== false
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: field.focus ? self.view.colors.accent : self.view.colors.border
            }
            Connections {
                target: self
                function onPChanged() { if (self.p.focus === true && self.view.inputFocus && !field.focus) field.forceActiveFocus(); }
            }
        }
    }

    // A live terminal (OwlTerminal.qml, on qmltermwidget). Without that
    // module, omalauncher's other way: a tap opens the command in a terminal.
    Component {
        id: terminalVisual
        Item {
            width: self.innerWidth
            height: self.innerHeight
            Loader {
                id: liveTerminal
                anchors.fill: parent
                source: "OwlTerminal.qml"
                onLoaded: {
                    item.view = Qt.binding(() => self.view);
                    item.command = Qt.binding(() => self.p.command);
                    item.fontSize = Qt.binding(() => self.num(self.p.fontSize, 8));
                }
            }
            Rectangle {
                anchors.fill: parent
                visible: liveTerminal.status === Loader.Error
                color: self.view.colors.background
                border.width: 1
                border.color: self.view.colors.border
                radius: 8 * self.view.corners
                Column {
                    anchors.centerIn: parent
                    width: parent.width - 16
                    spacing: 4
                    Text {
                        width: parent.width
                        text: "terminal"
                        color: self.view.colors.accent
                        font.family: self.view.fontFamily
                        font.pixelSize: 13
                        horizontalAlignment: Text.AlignHCenter
                    }
                    Text {
                        width: parent.width
                        visible: text !== ""
                        text: typeof self.p.command === "string" ? self.p.command : ""
                        color: self.view.colors.muted
                        font.family: self.view.fontFamily
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                    }
                }
                TapHandler {
                    enabled: liveTerminal.status === Loader.Error
                    // A command still loading (null) waits, as omalauncher's does.
                    onTapped: if (self.p.command !== null) self.view.action("terminal", [typeof self.p.command === "string" ? self.p.command : ""])
                }
            }
        }
    }
}
