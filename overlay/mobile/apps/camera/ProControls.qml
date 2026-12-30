import QtQuick
import OmarchyMobile
import OmarchyCamera

// Pro mode's controls for a camera that has them (its entry in
// CameraSession.cameras has "manual"): ISO, shutter, white balance, focus and
// exposure compensation, each automatic until set by hand. A chip per control
// (automatic: "A" and what the camera picks now; set by hand: in the accent
// colour) and the chosen one's scale, with Auto to give it back. While active
// the values set by hand go to the camera (CameraSession.manual), and photos
// are the camera's own. In video (stock's Movie mode) the shutter is at most
// a frame long, and the controls stay while recording.
Column {
    id: pro
    required property CameraSession camera
    property bool active: false
    property real scaleWidth: 420
    readonly property var caps: (camera.cameras[camera.cameraIndex] || {}).manual || null
    // Video's frame rate (stock's Movie mode: no slow motion)
    readonly property int videoFps: camera.videoQuality.endsWith("60") ? 60 : 30
    readonly property bool available: caps !== null
    property string control: "iso"
    // The controls set by hand: "iso", "exposureNs", "kelvin", "focus"
    // (diopters), "ev" (the camera's steps); "raw": a DNG beside each photo
    property var values: ({})

    readonly property var controls: [
        { key: "iso", name: "ISO", cap: "iso" }, { key: "exposureNs", name: "S", cap: "exposure" },
        { key: "kelvin", name: "WB", cap: "whiteBalance" }, { key: "focus", name: "MF", cap: "focus" },
        { key: "ev", name: "EV", cap: "ev" }].filter(c => caps && caps[c.cap])
    readonly property var isoStops: [50, 64, 80, 100, 125, 160, 200, 250, 320, 400, 500, 640, 800, 1000,
        1250, 1600, 2000, 2500, 3200, 4000, 5000, 6400, 8000, 10000, 12800, 16000]
        .filter(iso => caps && iso >= caps.isoMin && iso <= caps.isoMax)
    // 1/8000 s to 30 s (negative: whole seconds)
    readonly property var shutterStops: [8000, 4000, 2000, 1000, 500, 250, 125, 60, 30, 15, 8, 4, 2,
        -1, -2, -4, -8, -15, -30].map(s => s > 0 ? Math.round(1e9 / s) : -s * 1e9)
        .filter(ns => caps && ns >= caps.exposureMinNs && ns <= caps.exposureMaxNs
                && (!camera.video || ns <= 1e9 / videoFps))
    readonly property var kelvinStops: {
        const stops = [];
        if (caps) for (let k = caps.kelvinMin; k <= caps.kelvinMax; k += 100) stops.push(k);
        return stops;
    }
    // Diopters, far (0) to the nearest the lens focuses, finer far away
    readonly property var focusStops: {
        const stops = [];
        if (caps) for (let i = 0; i <= 50; i++) stops.push(caps.focusMax * i * i / 2500);
        return stops;
    }
    readonly property var evStops: {
        const stops = [];
        if (caps) for (let step = caps.evMin; step <= caps.evMax; step++) stops.push(step);
        return stops;
    }

    function stops(key) {
        return ({ iso: isoStops, exposureNs: shutterStops, kelvin: kelvinStops, focus: focusStops, ev: evStops })[key] || [];
    }
    function text(key, value) {
        if (key === "iso") return value ? String(Math.round(value)) : "";
        if (key === "exposureNs") {
            if (!value) return "";
            if (value >= 0.99e9) return (value / 1e9).toFixed(value < 1.95e9 ? 1 : 0).replace(/\.0$/, "") + "s";
            return "1/" + Math.round(1e9 / value);
        }
        if (key === "kelvin") return value ? Math.round(value / 100) * 100 + "K" : "";
        if (key === "focus") return value <= 0.02 ? "∞" : value >= 1 ? Math.round(100 / value) + "cm" : (1 / value).toFixed(1) + "m";
        if (key === "ev") {
            const ev = value * (caps ? caps.evStep : 0);
            return (ev > 0.04 ? "+" : ev < -0.04 ? "−" : "±") + Math.abs(ev).toFixed(1);
        }
        return "";
    }
    // A control's value: set by hand, else what the camera picks now.
    function value(key) {
        if (values[key] !== undefined) return values[key];
        return key === "ev" ? 0 : (camera.exposure[key] || 0);
    }
    function index(key) {
        const list = stops(key), now = value(key);
        const log = key === "iso" || key === "exposureNs";
        const distance = v => log ? Math.abs(Math.log(v / Math.max(now, 1))) : Math.abs(v - now);
        let best = 0;
        for (let i = 1; i < list.length; i++)
            if (distance(list[i]) < distance(list[best])) best = i;
        return best;
    }
    // undefined: back to automatic
    function set(key, v) {
        const next = Object.assign({}, values);
        if (v === undefined) delete next[key];
        else next[key] = v;
        values = next;
        if (active) camera.manual = Object.assign({ pro: true }, next);
    }

    // Pro photos are the camera's own, everything automatic or not
    onActiveChanged: camera.manual = active ? Object.assign({ pro: true }, values) : ({})
    visible: active && available && (camera.state === "preview" || camera.recording)
        && !(camera.video && (camera.videoQuality.startsWith("slow") || camera.timeLapse > 0))
    spacing: 10

    Row {
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: 8
        Repeater {
            model: pro.controls
            Rectangle {
                required property var modelData
                readonly property bool chosen: pro.control === modelData.key
                readonly property bool byHand: pro.values[modelData.key] !== undefined
                width: Math.max(56, chip.implicitWidth + 20)
                height: 50
                radius: 14
                color: Qt.rgba(0, 0, 0, 0.45)
                border.width: chosen ? 2 : 0
                border.color: MobileTheme.accent
                Column {
                    id: chip
                    anchors.centerIn: parent
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: parent.parent.modelData.name
                        color: parent.parent.byHand ? MobileTheme.accent : "white"
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 12
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: (parent.parent.byHand ? "" : "A ")
                            + pro.text(parent.parent.modelData.key, pro.value(parent.parent.modelData.key))
                        color: parent.parent.byHand ? MobileTheme.accent : "white"
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 15
                        font.bold: parent.parent.byHand
                    }
                }
                // Takes the press, so the tap does not also focus.
                MouseArea {
                    anchors.fill: parent
                    onClicked: pro.control = parent.modelData.key
                }
            }
        }
        // RAW: a DNG beside each photo, as stock's Pro mode keeps one.
        Rectangle {
            readonly property bool on: pro.values.raw === true
            visible: pro.caps !== null && pro.caps.raw === true && !pro.camera.video
            width: Math.max(56, rawLabel.implicitWidth + 20)
            height: 50
            radius: 14
            color: Qt.rgba(0, 0, 0, 0.45)
            border.width: on ? 2 : 0
            border.color: MobileTheme.accent
            Text {
                id: rawLabel
                anchors.centerIn: parent
                text: "RAW"
                color: parent.on ? MobileTheme.accent : "white"
                font.family: MobileTheme.fontFamily
                font.pixelSize: 15
                font.bold: parent.on
            }
            MouseArea {
                anchors.fill: parent
                onClicked: pro.set("raw", parent.on ? undefined : true)
            }
        }
    }

    Row {
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: 12
        Rectangle {
            readonly property bool automatic: pro.values[pro.control] === undefined
            width: 64
            height: 36
            radius: 18
            color: Qt.rgba(0, 0, 0, 0.45)
            border.width: automatic ? 2 : 0
            border.color: MobileTheme.accent
            Text {
                anchors.centerIn: parent
                text: "Auto"
                color: parent.automatic ? MobileTheme.accent : "white"
                font.family: MobileTheme.fontFamily
                font.pixelSize: 15
            }
            MouseArea {
                anchors.fill: parent
                onClicked: pro.set(pro.control, undefined)
            }
        }
        // Drag (or tap) along the scale to set the control.
        Item {
            id: scale
            readonly property var list: pro.stops(pro.control)
            readonly property real position: list.length > 1 ? pro.index(pro.control) / (list.length - 1) : 0
            width: pro.scaleWidth
            height: 36
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width
                height: 4
                radius: 2
                color: Qt.rgba(1, 1, 1, 0.45)
            }
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                x: scale.position * (scale.width - width)
                width: 24
                height: 24
                radius: 12
                color: pro.values[pro.control] !== undefined ? MobileTheme.accent : "white"
            }
            MouseArea {
                anchors.fill: parent
                function pick(x) {
                    const list = scale.list;
                    if (!list.length) return;
                    const i = Math.round(Math.max(0, Math.min(1, x / width)) * (list.length - 1));
                    if (pro.values[pro.control] !== list[i]) pro.set(pro.control, list[i]);
                }
                onPressed: mouse => pick(mouse.x)
                onPositionChanged: mouse => pick(mouse.x)
            }
        }
    }
}
