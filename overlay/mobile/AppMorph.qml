import QtQuick

// An app growing out of its icon to fill the screen, or shrinking back into
// it, as Android opens and closes apps (shell.qml: launch, edgeReleased).
// A rounded shape moves between the icon's place and the window's; the
// app's picture covers it, cropped and never stretched, so the tall window
// turns into the icon's square. At the icon end the shape is the home
// screen's own icon underneath (the shape clear there), so the morph starts
// and lands on it without a seam. The picture is a snapshot (pictureTexture:
// the window's part of the screen copy, copied as the app was parked) or an
// item copied once as the morph starts (pictureItem: the switcher's screen
// copy); pictureRect is the window's part of either, in its coordinates.
Item {
    id: morph
    // 0 at the icon, 1 filling the window's place.
    property real t: 0
    property rect iconRect: Qt.rect(0, 0, 64, 64)
    property rect windowRect: Qt.rect(0, 0, width, height)
    property real windowRadius: MobileTheme.radius(8)
    property Item pictureTexture: null
    property Item pictureItem: null
    property rect pictureRect: Qt.rect(0, 0, 1, 1)
    property real fade: 1
    // Opening grows, then holds full until the window shows under it.
    property bool opening: true
    property bool holding: false
    readonly property bool hasPicture: pictureItem !== null || pictureTexture !== null
    // Shown at its start, the motion waiting for that frame to reach the
    // screen (armed): a first frame late (the panel waking from its idle
    // refresh, the shell busy closing its drawer or showing home) delayed
    // the motion instead of skipping its start (October 21: the first frame
    // shown was 73 % or all of the way).
    property bool armed: false
    readonly property bool active: armed || run.running || holding || fadeOut.running
    signal grown()
    signal shrunk()
    visible: active

    function ramp(a, b, x) {
        const k = Math.max(0, Math.min(1, (x - a) / (b - a)));
        return k * k * (3 - 2 * k);
    }
    // Open: from the icon to the window; close: from rect (the card's place
    // as the finger let go) into the icon.
    function open(duration) {
        opening = true;
        holding = false;
        fade = 1;
        fadeOut.stop();
        run.stop();
        t = 0;
        run.from = 0;
        run.to = 1;
        run.duration = duration;
        arm();
    }
    property rect startRect: Qt.rect(0, 0, 1, 1)
    function close(from, duration) {
        opening = false;
        holding = false;
        fade = 1;
        fadeOut.stop();
        run.stop();
        startRect = from;
        t = 1;
        run.from = 1;
        run.to = 0;
        run.duration = duration;
        arm();
    }
    function arm() {
        armed = true;
        armLimit.restart();
    }
    function go() {
        if (!armed) return;
        armed = false;
        armLimit.stop();
        run.start();
    }
    Connections {
        target: morph.Window.window
        enabled: morph.armed
        function onFrameSwapped() { morph.go(); }
    }
    Timer { id: armLimit; interval: 120; onTriggered: morph.go() }
    // The window is up under it: let it show.
    function reveal() {
        if (!holding) return;
        holding = false;
        fadeOut.start();
    }
    function stop() {
        armed = false;
        run.stop();
        holding = false;
        fadeOut.stop();
        t = 0;
    }
    NumberAnimation {
        id: run
        target: morph
        property: "t"
        // Android's emphasized curve (Material 3): a gentle start, quick
        // middle and long settle. The decelerating one put 70 % of the motion
        // in the first frames, where a late frame lost most of it.
        easing.type: Easing.BezierSpline
        easing.bezierCurve: [0.2, 0, 0, 1, 1, 1]
        onFinished: {
            if (morph.opening) {
                morph.holding = true;
                morph.grown();
            } else {
                morph.shrunk();
            }
        }
    }
    // A cross-fade long enough that the window's first frames back (a web
    // app redrawing, a frame older than the picture) blend in.
    NumberAnimation { id: fadeOut; target: morph; property: "fade"; to: 0; duration: 150; easing.type: Easing.InOutQuad }

    // The shape, between the icon (t 0) and the window or, closing, the
    // card's place (t 1).
    readonly property rect far: opening ? windowRect : startRect
    readonly property real gx: iconRect.x + (far.x - iconRect.x) * t
    readonly property real gy: iconRect.y + (far.y - iconRect.y) * t
    readonly property real gw: iconRect.width + (far.width - iconRect.width) * t
    readonly property real gh: iconRect.height + (far.height - iconRect.height) * t
    // The picture comes in over the first part of the way. No icon of its
    // own: the home screen's is all there is at the icon end, and one drawn
    // in the middle of a growing plain shape (no picture yet) looked off
    // (October 21).
    readonly property real pictureShown: hasPicture ? ramp(0.06, 0.32, t) : 0

    // The picture's part shown, as texture coordinates: the window's part
    // (pictureRect, the texture's all) covering the shape, cropped and never
    // stretched.
    readonly property vector4d crop: {
        const r = pictureRect;
        const k = Math.max(gw / Math.max(1, r.width), gh / Math.max(1, r.height), 1e-6);
        const w = gw / k / Math.max(1, r.width), h = gh / k / Math.max(1, r.height);
        return Qt.vector4d(0.5 - w / 2, 0.5 - h / 2, 0.5 + w / 2, 0.5 + h / 2);
    }
    readonly property real shapeRadius: {
        const iconRadius = MobileTheme.radius(iconRect.width * 0.16);
        return iconRadius + (windowRadius - iconRadius) * t;
    }
    // Clear at the icon, so it starts as the home icon itself.
    readonly property real surfaceAlpha: ramp(0, 0.25, t)

    // One copy of pictureItem, taken as it shows, sampled by the shape (not
    // drawn itself): the screen copy does not change while the app closes,
    // and a live one copied it every frame.
    ShaderEffectSource {
        id: still
        visible: false
        sourceItem: morph.pictureItem
        sourceRect: morph.pictureRect
        live: false
        smooth: true
        mipmap: true
        onSourceItemChanged: scheduleUpdate()
        onSourceRectChanged: scheduleUpdate()
    }
    // Without a picture, a plain rounded surface.
    Rectangle {
        visible: !morph.hasPicture
        x: morph.gx
        y: morph.gy
        width: Math.max(1, morph.gw)
        height: Math.max(1, morph.gh)
        radius: morph.shapeRadius
        color: Qt.rgba(MobileTheme.surface.r, MobileTheme.surface.g, MobileTheme.surface.b, morph.surfaceAlpha)
        opacity: morph.fade
    }
    // With one, the shape is a shader of its own (morph.frag): a layer
    // (ClippingRectangle's) was made again at every size it passed through.
    ShaderEffect {
        visible: morph.hasPicture
        x: morph.gx
        y: morph.gy
        width: Math.max(1, morph.gw)
        height: Math.max(1, morph.gh)
        opacity: morph.fade
        readonly property real dpr: Screen.devicePixelRatio > 0 ? Screen.devicePixelRatio : 1
        property size pixels: Qt.size(width * dpr, height * dpr)
        property real corner: morph.shapeRadius * dpr
        property real shown: morph.pictureShown
        property vector4d surface: {
            const a = morph.surfaceAlpha, c = MobileTheme.surface;
            return Qt.vector4d(c.r * a, c.g * a, c.b * a, a);
        }
        property vector4d crop: morph.crop
        property var source: morph.pictureTexture !== null ? morph.pictureTexture : still
        fragmentShader: Qt.resolvedUrl("morph.frag.qsb")
    }
    // Touches wait for it: the switcher an app closes from stays up, clear,
    // until the app lands, and a card there could still take a tap.
    MouseArea { anchors.fill: parent; enabled: morph.active }
}
