import QtQuick
import QtQuick.Effects
import Qt.labs.folderlistmodel
import Quickshell
import Quickshell.Io
import Quickshell.Wayland
import OmarchyMobile
import OmarchyCamera

// Omarchy Camera. The engine (OmarchyCamera) uses libcamera's public API
// only, so this app carries to any phone libcamera supports.
ShellRoot {
    id: root
    property bool ready: false
    property bool allowed: false
    property var requests: []
    // Index in photos of the photo shown full screen, or -1.
    property int viewing: -1
    // Capture for another app (OMARCHY_MOBILE_APP_ARG "capture:PATH", as
    // the browser's file picker asks): photos only; each shot is shown with
    // Retake and Use photo, and Use copies it to PATH and closes the camera.
    // The photo also stays in the camera roll. Back without one cancels.
    readonly property string captureFor: {
        const arg = Quickshell.env("OMARCHY_MOBILE_APP_ARG") || "";
        return arg.startsWith("capture:") ? arg.slice(8) : "";
    }
    property string reviewing: ""
    // Opened by two presses of the power key on a locked phone
    // (OMARCHY_MOBILE_APP_ARG "secure", the shell's powerCamera), as
    // Android's secure camera: a layer above the lock screen (secureWin),
    // which stays in place below it. Only the photos and videos taken now
    // show, nothing is shared or opened, and the close button or a dark
    // screen ends it at the lock. The marker file holds this process's ID,
    // so the shell opens the camera as it is if the phone is unlocked meanwhile.
    readonly property bool secure: (Quickshell.env("OMARCHY_MOBILE_APP_ARG") || "") === "secure"
    property var sessionNames: []
    function keepSession(path) {
        const name = path ? String(path).slice(String(path).lastIndexOf("/") + 1) : "";
        if (secure && name && sessionNames.indexOf(name) < 0) sessionNames = sessionNames.concat([name]);
    }
    readonly property string secureMarker: Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile/secure-camera"
    function secureQuit() {
        Quickshell.execDetached(["rm", "-f", secureMarker]);
        AppExit.quit();
    }
    Connections {
        target: camera
        function onLastPhotoChanged() { root.keepSession(camera.lastPhoto); }
        function onLastVideoChanged() { root.keepSession(camera.lastVideo); }
    }
    // The newest photo or video: the folder's, or one just saved that the
    // folder has not listed yet; never one just put in the trash.
    property var trashed: []
    readonly property string latest: {
        const listed = photos.count > 0 ? String(photos.get(0, "filePath")) : "";
        const stamp = path => path.slice(path.lastIndexOf("/") + 5);
        let newest = listed;
        for (const path of [camera.lastPhoto, camera.lastVideo])
            if (path && !trashed.includes(path) && (!newest || stamp(path) > stamp(newest))) newest = path;
        return newest;
    }
    function isVideo(path) { return /\.(mp4|ogv)$/i.test(path); }
    // Live photos: a moving moment with each photo (motion photos, *.MP.jpg)
    function isMotion(path) { return /\.MP\.jpe?g$/i.test(path); }
    property bool wantedLive: false
    // 50 MP photos (stock's Hi-Res): Photo at 1x on the back camera, with
    // stock processing; no Live photos with them, as on stock
    property bool wantedHiRes: false
    onWantedHiResChanged: {
        if (wantedHiRes) {
            wantedLive = false;
            if (Math.abs(zoom - 1) > 0.01) setZoom(1, true);
        }
        saveSettings();
    }
    // The watermark under photos (the phone's name, how each was taken)
    property bool wantedWatermark: false
    readonly property bool liveShown: !camera.video && camera.photoMode === "common" && !proMode && !docMode && !textMode
        && !portraitMode && !xpanMode && !tiltMode && !idMode
    readonly property bool hiResShown: liveShown && !mirrored && camera.processing !== ""
    readonly property bool hiResActive: wantedHiRes && hiResShown && Math.abs(zoom - 1) < 0.01
    // Zoom stays at 1x while 50 MP is on (the lens row hidden, pinches held):
    // stock's Hi-Res is a camera of its own (the main lens alone)
    readonly property bool hiResPinned: wantedHiRes && hiResShown
    // A video's picture for the thumbnail and the roll: the viewfinder as
    // the recording stopped, kept in the cache.
    readonly property string posterDir: (Quickshell.env("XDG_CACHE_HOME") || Quickshell.env("HOME") + "/.cache")
                                        + "/omarchy-mobile/camera-posters"
    function poster(path) { return "file://" + posterDir + "/" + path.slice(path.lastIndexOf("/") + 1) + ".jpg"; }
    property int posterVersion: 0
    function savePoster(path) {
        lensView.grabToImage(result => {
            if (result.saveToFile(root.posterDir + "/" + path.slice(path.lastIndexOf("/") + 1) + ".jpg"))
                root.posterVersion++;
        }, Qt.size(360, 640));
    }
    Process {
        command: ["mkdir", "-p", root.posterDir]
        running: true
    }
    // Into the desktop's trash (gio), from where Files can bring it back.
    function trash(path) {
        trashed = trashed.concat([path]);
        Quickshell.execDetached(["gio", "trash", "--", path]);
    }
    // How far each known sensor zooms against the phone's main camera, for
    // the lens buttons; other sensors show their model instead.
    readonly property var zooms: ({
        "imx586": 1, "s5k3m5": 3, "imx481": 0.6,  // OnePlus 6
        "s5kgn1": 1, "s5kgm5": 5, "imx386": 0.5,    // Pixel 7 Pro
        "lyt808": 1, "lyt600": 3, "s5kjn5": 0.6     // OnePlus 13
    })
    // The cameras on the side in use, as lens buttons, widest first. A
    // camera that zooms itself (a phone's own camera stack, switching lenses
    // as it zooms) gets zoom stops instead: its widest, 1×, 3×, 10×.
    readonly property var lenses: {
        if (camera.hardwareZoom) {
            const stops = [camera.minZoom, 1, 3, 10].filter(z => z >= camera.minZoom - 0.001 && z <= camera.maxZoom + 0.001);
            return [...new Set(stops)].map(z => ({ index: camera.cameraIndex, zoom: z, label: (Math.round(z * 10) / 10) + "×" }));
        }
        const all = camera.cameras;
        const current = all[camera.cameraIndex];
        if (!current) return [];
        const list = [];
        for (let i = 0; i < all.length; i++) {
            if (all[i].location !== current.location) continue;
            const zoom = zooms[all[i].model];
            list.push({ index: i, zoom: zoom === undefined ? 1000 + i : zoom,
                        label: zoom === undefined ? all[i].model : zoom + "×" });
        }
        return list.length > 1 ? list.sort((a, b) => a.zoom - b.zoom) : [];
    }

    // One zoom across the lenses on this side: below 1× the ultrawide, 1-5×
    // the main camera, 5× up the telephoto. Between lenses the one in use
    // zooms digitally (the preview scaled, the photo cropped). A pinch that
    // stays past a lens's edge for a moment changes lens while it goes on;
    // a camera takes a moment to start, so the last picture stays, following
    // the pinch, until the new lens's frames come, then fades into them.
    // Video keeps whole lenses only.
    property real zoom: 1
    // The bottom zoom bar in place of the lens buttons: photos with the
    // camera's own zoom (stock's); video keeps whole lenses.
    readonly property bool zoomBarMode: camera.hardwareZoom && !camera.video
    readonly property var zoomLenses: lenses.filter(lens => lens.zoom < 1000)
    readonly property real lensZoom: {
        const lens = zoomLenses.find(item => item.index === camera.cameraIndex);
        return lens ? lens.zoom : 1;
    }
    readonly property real minZoom: camera.hardwareZoom ? camera.minZoom : zoomLenses.length ? zoomLenses[0].zoom : 1
    readonly property real maxZoom: camera.hardwareZoom ? camera.maxZoom
        : (zoomLenses.length ? zoomLenses[zoomLenses.length - 1].zoom : 1) * 4
    readonly property real digital: camera.video || camera.hardwareZoom ? 1 : Math.max(1, zoom / lensZoom)
    // A front camera's preview is mirrored, as a mirror shows a face; photos
    // and videos are saved as the camera sees.
    readonly property bool mirrored: (camera.cameras[camera.cameraIndex] || {}).location === "front"
    // The flash, on a camera that has one: off, auto or on for photos; for
    // video a steady light, on or off.
    readonly property bool hasFlash: camera.photoMode !== "night"
        && (camera.cameras[camera.cameraIndex] || {}).flash === true
    // A front camera's flash, as stock's: the screen, white at full
    // brightness while the photo is taken (not remembered as the screen's
    // level), then back as it was.
    readonly property bool canScreenFlash: mirrored && !camera.video && !hasFlash
    property bool wantedScreenFlash: false
    property bool screenFlashing: false
    property int savedBrightness: -1
    property double flashStarted: 0
    Process {
        id: brightness
        command: [root.bin("omarchy-mobile-controls"), "serve"]
        stdinEnabled: true
        running: root.canScreenFlash && root.wantedScreenFlash && camera.active
    }
    Process {
        id: brightnessNow
        command: [root.bin("omarchy-mobile-controls"), "status"]
        running: root.canScreenFlash && root.wantedScreenFlash && camera.active
        stdout: StdioCollector {
            onStreamFinished: {
                try { root.savedBrightness = JSON.parse(text).backlight.percent; } catch (e) {}
            }
        }
    }
    function screenFlash() {
        screenFlashing = true;
        flashStarted = Date.now();
        brightness.write("brightness 100\n");
        screenFlashShot.restart();
    }
    function endScreenFlash() {
        if (!screenFlashing) return;
        screenFlashing = false;
        if (savedBrightness > 0) brightness.write("brightness " + savedBrightness + "\n");
    }
    // The face lit for the meter first, then the shot; the light stays until
    // the camera is back in preview (2.5 s at most).
    Timer {
        id: screenFlashShot
        interval: 700
        onTriggered: {
            root.sound("shutter");
            camera.capture();
            screenFlashEnd.restart();
        }
    }
    Timer {
        id: screenFlashEnd
        interval: 100
        repeat: true
        onTriggered: {
            const elapsed = Date.now() - root.flashStarted;
            if ((camera.state === "preview" && elapsed > 1300) || elapsed > 2500) {
                stop();
                root.endScreenFlash();
            }
        }
    }
    // Video formats and stabilisation, where the camera lists them.
    readonly property var videoFormats: (camera.cameras[camera.cameraIndex] || {}).videoFormats || ["1080p30"]
    readonly property bool canStabilize: (camera.cameras[camera.cameraIndex] || {}).stabilization === true
    // Stock's ultra steady (super stabilisation): 1080p30 only.
    readonly property bool canUltraSteady: (camera.cameras[camera.cameraIndex] || {}).ultraSteady === true
                                           && camera.videoQuality === "1080p30"
    // Stock's night video: 30 fps (1080p or 4K).
    readonly property bool canNightVideo: (camera.cameras[camera.cameraIndex] || {}).nightVideo === true
                                          && (camera.videoQuality === "1080p30" || camera.videoQuality === "4k30")
                                          && !timeLapseMode
    // Time-lapse mode: video at 30 fps, a frame kept every speed / 30 s;
    // stock's speeds, and its formats (1080p or 4K).
    property bool timeLapseMode: false
    // Pro mode (see ProControls.qml)
    property bool proMode: false
    readonly property var lapseSpeeds: [15, 30, 60, 120, 240, 480, 960, 1920]
    readonly property var lapseFormats: videoFormats.filter(format => format === "1080p30" || format === "4k30")
    // Slow motion is a mode of its own, as in stock (its frame rates only);
    // Video and Movie (video with Pro's controls) have the others.
    property bool slowMode: false
    // Long exposure, as stock's mode: seconds of 4K video blended into one
    // photo, averaged (silky water) or the brightest kept (light trails).
    property bool longMode: false
    // Panorama, as stock's mode: the 4K video stitched as the phone pans.
    property bool panoMode: false
    // Dual view, as stock's: the front camera at once with the back, in a
    // corner ("pip") or the other half ("split") of the video and photos.
    property bool dualMode: false
    property string wantedDualLayout: "pip"
    readonly property int backIndex: camera.cameras.findIndex(c => c.location === "back")
    // The other side's camera (the front from the back, and back), -1 if none.
    readonly property int otherSide: {
        const here = (camera.cameras[camera.cameraIndex] || {}).location;
        return camera.cameras.findIndex(c => c.location !== here && (c.location === "front" || c.location === "back"));
    }
    readonly property bool canDual: backIndex >= 0 && camera.cameras[backIndex].dual === true
    // Document scan, as stock's: after the photo, the page's corners (found,
    // then adjustable) and the page cut out square-on.
    property bool docMode: false
    // Portrait, as stock's: the background blurred around the person (a
    // matte from MODNet on ONNX Runtime, see portrait-matte.py), where a
    // Python with ONNX Runtime and the model are installed.
    property bool portraitMode: false
    property string portraitPython: ""
    readonly property string portraitModel: Quickshell.env("HOME") + "/.local/share/omarchy-mobile/camera/modnet.onnx"
    readonly property var apertures: [{ label: "f/4", strength: 0.2 }, { label: "f/2.8", strength: 0.5 },
                                      { label: "f/1.4", strength: 0.9 }]
    property int wantedAperture: 1
    Process {
        command: ["sh", "-c", "[ -f \"$2\" ] || exit 1; for p in \"$1/camera/venv/bin/python3\" \"$1/assistant/kokoro/venv/bin/python3\"; do [ -x \"$p\" ] && \"$p\" -c 'import onnxruntime, numpy' 2>/dev/null && { echo \"$p\"; exit 0; }; done; exit 1",
                  "omarchy-portrait", Quickshell.env("HOME") + "/.local/share/omarchy-mobile", root.portraitModel]
        running: true
        stdout: SplitParser { onRead: data => root.portraitPython = data.trim() }
    }
    property string scanPath: ""
    property var scanCorners: [0, 0, 1, 0, 1, 1, 0, 1]
    property string scanStyle: "enhanced"
    DocumentScanner {
        id: scanner
        onDetected: (path, corners, found) => {
            if (path === root.scanPath) root.scanCorners = corners;
        }
        onScanned: (path, error) => {
            if (error) {
                status.show(error);
                return;
            }
            // Only the scan stays, as in stock.
            root.trash(root.scanPath);
            root.scanPath = "";
            status.show("Scan saved");
        }
    }
    function cancelScan() {
        if (scanPath) trash(scanPath);
        scanPath = "";
    }
    // Text, as stock's: the words in the viewfinder read on the phone
    // (tesseract, offline, where it is installed) to copy; no photo is kept.
    property bool textMode: false
    onTextModeChanged: if (!textMode) textShown = false
    property bool canReadText: false
    property bool textShown: false
    property string textResult: ""
    readonly property string textImage: (Quickshell.env("XDG_RUNTIME_DIR") || "/tmp") + "/omarchy-camera-text.png"
    Process {
        command: ["sh", "-c", "command -v tesseract"]
        running: true
        onExited: code => root.canReadText = code === 0
    }
    Process {
        id: textReader
        command: ["tesseract", root.textImage, "stdout", "-l", "eng", "--psm", "3"]
        stdout: StdioCollector {}
        onExited: code => {
            root.textResult = code === 0 ? stdout.text.trim() : "";
            Quickshell.execDetached(["rm", "-f", root.textImage]);
        }
    }
    // The viewfinder as it is (the back camera's, not mirrored), at about
    // the preview's own resolution, read.
    function readText() {
        if (textReader.running) return;
        if (mirrored) {
            status.show("Text reads with the back camera");
            return;
        }
        textResult = "";
        textShown = true;
        const scale = 1440 / Math.max(lensView.width, lensView.height);
        lensView.grabToImage(result => {
            if (result.saveToFile(root.textImage)) textReader.running = true;
            else { root.textShown = false; status.show("The viewfinder could not be read"); }
        }, Qt.size(Math.round(lensView.width * scale), Math.round(lensView.height * scale)));
    }
    readonly property var longSeconds: [2, 4, 8, 15]
    property int wantedLongSeconds: 4
    property string wantedLongBlend: "average"
    readonly property var slowFormats: videoFormats.filter(format => format.startsWith("slow"))
    readonly property var normalFormats: videoFormats.filter(format => !format.startsWith("slow"))
    readonly property var shownFormats: timeLapseMode ? lapseFormats : slowMode ? slowFormats : normalFormats
    // The video format, stabilisation and codec asked for, kept between
    // runs (~/.local/state/omarchy-mobile/camera.json); a camera without
    // the format records 1080p30 and keeps the wish for the others.
    property string wantedQuality: "1080p30"
    property bool wantedStabilization: true
    property bool wantedUltraSteady: false
    property bool wantedNightVideo: false
    property int wantedLapseSpeed: 15
    // Time-lapse stabilised (the video mode's EIS), off as stock's hyperlapse is.
    property bool wantedLapseSteady: false
    property string wantedLapseQuality: "1080p30"
    property string wantedSlowQuality: "slow240"
    property string wantedCodec: "h264"
    // Self-timer (seconds, stock's steps) and the rule-of-thirds grid.
    readonly property var timerSteps: [0, 3, 5, 10]
    property int wantedTimer: 0
    property bool wantedGrid: false
    // The photos' shape, as stock offers: the sensor's 4:3, or cut from its
    // centre to 16:9 or 1:1; the viewfinder takes the same shape.
    readonly property var aspects: ({ "4:3": 0, "16:9": 16 / 9, "1:1": 1 })
    property string wantedAspect: "4:3"
    // Colour filters, as stock's: gains, saturation (around Rec. 709 luma),
    // contrast (around mid grey) and a lift, as one affine matrix the photo
    // and the viewfinder both go through.
    readonly property var filters: [
        { name: "Original" },
        { name: "Vivid", saturation: 1.35, contrast: 1.08 },
        { name: "Soft", saturation: 0.85, contrast: 0.88, lift: 0.03 },
        { name: "Warm", gains: [1.08, 1.0, 0.9], saturation: 1.05 },
        { name: "Cool", gains: [0.93, 1.0, 1.08] },
        { name: "Mono", saturation: 0, contrast: 1.05 },
        { name: "Noir", saturation: 0, contrast: 1.35, lift: -0.03 }]
    property string wantedFilter: "Original"
    // ID photo, as stock's: the person over a plain background, cut to an ID
    // photo's size around head and shoulders (Portrait's matte).
    property bool idMode: false
    property int wantedIdSize: 2
    property int wantedIdBackground: 0
    readonly property var idSizes: [{ label: "1 inch", mm: [25, 35] }, { label: "2 inch", mm: [35, 49] },
                                    { label: "Passport", mm: [35, 45] }]
    readonly property var idBackgrounds: [{ label: "White", color: "#ffffff" }, { label: "Blue", color: "#438edb" },
                                          { label: "Red", color: "#d0202a" }, { label: "Grey", color: "#e4e4e4" }]
    // Tilt-shift, as stock's: the miniature look, sharp across a band of the
    // picture (drag it up and down), blurred beyond it.
    property bool tiltMode: false
    property real wantedTiltCenter: 0.5
    property int wantedTiltWidth: 1
    readonly property var tiltWidths: [{ label: "Narrow band", half: 0.06 }, { label: "Band", half: 0.1 },
                                       { label: "Wide band", half: 0.16 }]
    // XPan, as stock's: Hasselblad's 65:24 panoramic frame, in its colour or
    // black-and-white film look.
    property bool xpanMode: false
    property bool wantedXpanMono: false
    readonly property var xpanColor: ({ saturation: 0.9, contrast: 1.1, gains: [1.03, 1.0, 0.95] })
    readonly property var xpanMono: ({ saturation: 0, contrast: 1.22, lift: -0.02 })
    // 3x4 row by row: contrast * saturation * gains, then the offset.
    function filterMatrix(name) {
        const f = filters.find(item => item.name === name);
        return f && name !== "Original" ? lookMatrix(f) : [];
    }
    function lookMatrix(f) {
        const s = f.saturation === undefined ? 1 : f.saturation, c = f.contrast === undefined ? 1 : f.contrast;
        const gains = f.gains || [1, 1, 1], luma = [0.2126, 0.7152, 0.0722];
        const m = [];
        for (let row = 0; row < 3; row++) {
            for (let col = 0; col < 3; col++)
                m.push(c * ((1 - s) * luma[col] + (row === col ? s : 0)) * gains[col]);
            m.push(0.5 * (1 - c) + (f.lift || 0));
        }
        return m;
    }
    readonly property var activeFilter: camera.video || docMode || textMode || tiltMode || idMode ? []
        : xpanMode ? lookMatrix(wantedXpanMono ? xpanMono : xpanColor) : filterMatrix(wantedFilter)
    // Selfies saved as the preview shows them (mirrored), as stock offers.
    property bool wantedMirror: false
    // Exposure compensation from the slider beside the focus ring (stock's
    // sun), in the camera's steps; pro mode has its own.
    property int evSteps: 0
    readonly property var evCaps: (camera.cameras[camera.cameraIndex] || {}).manual || null
    readonly property bool canEv: evCaps !== null && evCaps.ev === true && !proMode
    function evText(steps) {
        const ev = steps * (evCaps ? evCaps.evStep : 0);
        return (ev > 0.04 ? "+" : ev < -0.04 ? "\u2212" : "\u00b1") + Math.abs(ev).toFixed(1);
    }
    property bool settingsLoaded: false
    // Pro mode's values set by hand, kept between sessions as stock's
    // "retain settings" does (ProControls.values)
    property var savedPro: ({})
    readonly property string stateFile: (Quickshell.env("XDG_STATE_HOME") || Quickshell.env("HOME") + "/.local/state")
                                        + "/omarchy-mobile/camera.json"
    function saveSettings() {
        if (settingsLoaded)
            saved.setText(JSON.stringify({ videoQuality: wantedQuality, stabilization: wantedStabilization,
                                           ultraSteady: wantedUltraSteady, nightVideo: wantedNightVideo,
                                           lapseSpeed: wantedLapseSpeed, lapseQuality: wantedLapseQuality,
                                           slowQuality: wantedSlowQuality,
                                           longSeconds: wantedLongSeconds, longBlend: wantedLongBlend,
                                           lapseSteady: wantedLapseSteady,
                                           videoCodec: wantedCodec, timer: wantedTimer,
                                           grid: wantedGrid, aspect: wantedAspect,
                                           mirror: wantedMirror, filter: wantedFilter,
                                           dualLayout: wantedDualLayout, xpanMono: wantedXpanMono,
                                           tiltWidth: wantedTiltWidth, idSize: wantedIdSize,
                                           idBackground: wantedIdBackground, live: wantedLive,
                                           watermark: wantedWatermark, hiRes: wantedHiRes,
                                           pro: pro.values }) + "\n");
    }
    onWantedQualityChanged: saveSettings()
    onWantedStabilizationChanged: saveSettings()
    onWantedUltraSteadyChanged: saveSettings()
    onWantedNightVideoChanged: saveSettings()
    onWantedLapseSpeedChanged: saveSettings()
    onWantedLapseQualityChanged: saveSettings()
    onWantedSlowQualityChanged: saveSettings()
    onWantedLongSecondsChanged: saveSettings()
    onWantedLongBlendChanged: saveSettings()
    onWantedLapseSteadyChanged: saveSettings()
    onWantedCodecChanged: saveSettings()
    onWantedTimerChanged: saveSettings()
    onWantedGridChanged: saveSettings()
    onWantedAspectChanged: saveSettings()
    onWantedMirrorChanged: saveSettings()
    onWantedFilterChanged: saveSettings()
    onWantedDualLayoutChanged: saveSettings()
    onWantedXpanMonoChanged: saveSettings()
    onWantedTiltWidthChanged: saveSettings()
    onWantedIdSizeChanged: saveSettings()
    onWantedIdBackgroundChanged: saveSettings()
    onWantedLiveChanged: {
        if (wantedLive)
            wantedHiRes = false;
        saveSettings();
    }
    onWantedWatermarkChanged: saveSettings()
    FileView {
        id: saved
        path: root.stateFile
        blockLoading: true
        printErrors: false
        onLoaded: {
            try {
                const data = JSON.parse(text());
                if (typeof data.videoQuality === "string") root.wantedQuality = data.videoQuality;
                if (typeof data.stabilization === "boolean") root.wantedStabilization = data.stabilization;
                if (typeof data.ultraSteady === "boolean") root.wantedUltraSteady = data.ultraSteady;
                if (typeof data.nightVideo === "boolean") root.wantedNightVideo = data.nightVideo;
                if (root.lapseSpeeds.includes(data.lapseSpeed)) root.wantedLapseSpeed = data.lapseSpeed;
                if (typeof data.lapseQuality === "string") root.wantedLapseQuality = data.lapseQuality;
                if (typeof data.slowQuality === "string") root.wantedSlowQuality = data.slowQuality;
                if (root.longSeconds.includes(data.longSeconds)) root.wantedLongSeconds = data.longSeconds;
                if (data.longBlend === "average" || data.longBlend === "lighten") root.wantedLongBlend = data.longBlend;
                if (typeof data.lapseSteady === "boolean") root.wantedLapseSteady = data.lapseSteady;
                if (typeof data.videoCodec === "string") root.wantedCodec = data.videoCodec;
                if (root.timerSteps.includes(data.timer)) root.wantedTimer = data.timer;
                if (typeof data.grid === "boolean") root.wantedGrid = data.grid;
                if (root.aspects[data.aspect] !== undefined) root.wantedAspect = data.aspect;
                if (typeof data.mirror === "boolean") root.wantedMirror = data.mirror;
                if (root.filters.some(f => f.name === data.filter)) root.wantedFilter = data.filter;
                if (data.dualLayout === "pip" || data.dualLayout === "split") root.wantedDualLayout = data.dualLayout;
                if (typeof data.xpanMono === "boolean") root.wantedXpanMono = data.xpanMono;
                if (data.tiltWidth >= 0 && data.tiltWidth < root.tiltWidths.length) root.wantedTiltWidth = data.tiltWidth;
                if (data.idSize >= 0 && data.idSize < root.idSizes.length) root.wantedIdSize = data.idSize;
                if (data.idBackground >= 0 && data.idBackground < root.idBackgrounds.length) root.wantedIdBackground = data.idBackground;
                if (typeof data.live === "boolean") root.wantedLive = data.live;
                if (typeof data.watermark === "boolean") root.wantedWatermark = data.watermark;
                if (typeof data.hiRes === "boolean") root.wantedHiRes = data.hiRes;
                if (data.pro && typeof data.pro === "object") {
                    const kept = {};
                    for (const key of ["iso", "exposureNs", "kelvin", "focus", "ev"])
                        if (typeof data.pro[key] === "number" && isFinite(data.pro[key])) kept[key] = data.pro[key];
                    if (typeof data.pro.raw === "boolean") kept.raw = data.pro.raw;
                    root.savedPro = kept;
                }
            } catch (e) {}
            root.settingsLoaded = true;
        }
        onLoadFailed: root.settingsLoaded = true
    }
    function formatLabel(quality) {
        if (quality.startsWith("slow"))
            return "Slow-mo · " + quality.slice(4);
        return (quality.startsWith("8k") ? "8K" : quality.startsWith("4k") ? "4K" : "1080p") + " · " + (quality.endsWith("60") ? "60" : "30");
    }
    property string photoFlash: "off"
    property bool videoLight: false
    // The zoom stop a hardware-zoom camera is at (its button lights up).
    function stopFor(value) {
        let pick = null;
        for (const lens of zoomLenses) if (value >= lens.zoom - 0.001) pick = lens.zoom;
        return pick;
    }
    function lensFor(value) {
        let pick = null;
        for (const lens of zoomLenses) if (value >= lens.zoom - 0.001) pick = lens;
        return pick || zoomLenses[0] || null;
    }
    function setZoom(value, switchLens) {
        if (hiResPinned) value = 1;
        zoom = Math.max(minZoom, Math.min(maxZoom, value));
        if (camera.hardwareZoom) {
            camera.zoom = zoom;
            return;
        }
        const lens = lensFor(zoom);
        if (switchLens && lens && lens.index !== camera.cameraIndex && !camera.recording) changeLens(lens.index);
    }

    // A lens change behind a still of the last picture.
    property bool frozen: false
    property real frozenZoom: 1
    property int pendingLens: -1
    property bool restarted: false
    property int newFrames: 0
    property double frozeAt: 0
    function changeLens(index) {
        if (!frozen) {
            still.scheduleUpdate();
            frozenZoom = zoom;
            frozeAt = Date.now();
            frozen = true;
            stillFade.stop();
            still.opacity = 1;
        }
        restarted = false;
        newFrames = 0;
        pendingLens = index;
        // After the still has been taken (a frame or two).
        lensDelay.restart();
    }
    // Front and back: as stock's, the last picture blurred and turned while
    // the other camera starts (a few seconds with stock processing)
    property bool flipping: false
    property real flipAngle: 0
    function flipCamera(index) {
        flipping = true;
        flipTurn.restart();
        changeLens(index);
    }
    // A mode that restarts the camera (Photo and Night, photos and video):
    // the last picture blurred until the new frames come
    function blurSwitch() {
        if (frozen) return;
        still.scheduleUpdate();
        frozenZoom = zoom;
        frozeAt = Date.now();
        flipAngle = 0;
        flipping = true;
        frozen = true;
        stillFade.stop();
        still.opacity = 1;
        restarted = false;
        newFrames = 0;
    }
    SequentialAnimation {
        id: flipTurn
        NumberAnimation { target: root; property: "flipAngle"; from: 0; to: 90; duration: 170; easing.type: Easing.InQuad }
        NumberAnimation { target: root; property: "flipAngle"; from: -90; to: 0; duration: 230; easing.type: Easing.OutQuad }
    }
    function thaw() {
        if (!frozen || stillFade.running) return;
        console.log("CAMERA_LENS " + camera.cameraIndex + " in " + (Date.now() - frozeAt) + " ms" + (newFrames >= 2 ? "" : " (timed out)"));
        stillFade.start();
    }
    Timer { id: lensDelay; interval: 40; onTriggered: camera.cameraIndex = root.pendingLens }
    // Never held longer than this, whatever the camera does.
    Timer { interval: root.flipping ? 6000 : 2500; running: root.frozen; onTriggered: root.thaw() }
    Connections {
        target: camera
        enabled: root.frozen
        function onStateChanged() { if (camera.state !== "preview") root.restarted = true; }
        // The second frame of the new lens: its exposure has settled a little.
        function onFrameReady() { if (root.restarted && camera.state === "preview" && ++root.newFrames >= 2) root.thaw(); }
    }
    // While pinching, a lens past the edge takes over after a moment there.
    Timer {
        id: liveLens
        interval: 160
        onTriggered: {
            const lens = root.lensFor(root.zoom);
            if (lens && lens.index !== camera.cameraIndex && !camera.video && !camera.recording) root.changeLens(lens.index);
        }
    }
    function zoomLabel(value) { return (value < 10 ? value.toFixed(1) : Math.round(value)) + "×"; }

    function bin(name) { return Quickshell.env("HOME") + "/.local/bin/" + name; }
    function run(kind, args) {
        tool.kind = kind;
        tool.command = args;
        tool.running = true;
    }
    function grantNext() {
        const next = root.requests.find(item => !item.granted);
        if (next) run("grant", [bin("omarchy-mobile-app"), "grant", "camera", next.id]);
        else root.allowed = true;
    }
    Component.onCompleted: {
        run("status", [bin("omarchy-mobile-app"), "status", "camera"]);
        if (!secure) return;
        ui.parent = secureWin.contentItem;
        Quickshell.execDetached(["sh", "-c", "mkdir -p \"${1%/*}\" && echo \"$2\" > \"$1\"", "secure-camera",
                                 secureMarker, String(Quickshell.processId)]);
    }

    Process {
        id: tool
        property string kind: ""
        stdout: StdioCollector {}
        onExited: {
            let result = {};
            try { result = JSON.parse(stdout.text); } catch (e) { return; }
            if (tool.kind === "status") {
                const items = result.permissions || [];
                let granted = items.length > 0;
                for (let i = 0; i < items.length; i++) if (!items[i].granted) granted = false;
                root.requests = items;
                root.allowed = granted;
                root.ready = true;
                // Nothing is granted on a locked phone.
                if (root.secure && !granted) root.secureQuit();
            } else if (tool.kind === "grant") {
                // One permission per call: grant the next until none is left.
                root.requests = result.permissions || [];
                root.grantNext();
            }
        }
    }

    // The screen's state (on, off or ambient; omarchy-mobile-display writes
    // it). Hyprland keeps the window focused with the display dark, so the
    // camera ran on under the always-on clock and into suspend (October 18:
    // after such a sleep the stock session hung at "starting the camera").
    // As Android pauses a camera app when the screen goes off, the camera
    // stops while it is dark, once the photos taken are saved; the phone
    // stays awake for those (a sleep inhibit file, the shell's sleep policy).
    // OMARCHY_CAMERA_IGNORE_SCREEN=1: tests over IPC with the screen dark.
    property bool screenLit: Quickshell.env("OMARCHY_CAMERA_IGNORE_SCREEN") === "1"
    onScreenLitChanged: {
        if (!screenLit && camera.recording) camera.stopRecording();
        if (!screenLit && secure && !saving) secureQuit();
    }
    FileView {
        path: Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile/screen"
        watchChanges: true
        printErrors: false
        onFileChanged: reload()
        onLoaded: root.screenLit = Quickshell.env("OMARCHY_CAMERA_IGNORE_SCREEN") === "1"
            || (text().trim() !== "off" && text().trim() !== "ambient")
        onLoadFailed: root.screenLit = true
    }
    readonly property bool saving: camera.pending > 0
    readonly property string savingHold: Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile-sleep-inhibit"
    // The file holds this app's process ID: the hold ends with it if it dies
    // mid-save.
    onSavingChanged: {
        Quickshell.execDetached(["sh", "-c", saving
            ? "mkdir -p \"$1\" && echo " + Quickshell.processId + " > \"$1/camera-saving\""
            : "rm -f \"$1/camera-saving\"", "sh", savingHold]);
        if (!saving && secure && !screenLit) secureQuit();
    }
    // The screen stays on in the viewfinder, as stock's camera keeps it:
    // while recording, and for two minutes after the last touch or shutter;
    // then the screen timeout counts again (stock pauses its viewfinder after
    // a few idle minutes).
    property bool recentlyUsed: true
    Timer { id: useHold; interval: 120000; running: true; onTriggered: root.recentlyUsed = false }
    function used() { recentlyUsed = true; useHold.restart(); }

    CameraSession {
        id: camera
        // Only while this app is in front: in the background the sensor, the
        // image processor and the GPU would keep working for nothing. Not
        // with the screen dark either (above), unless a photo is still saving
        // or a recording finishing (stopped below, as Android stops one when
        // the screen goes off: the session's teardown alone would leave the
        // file unfinished).
        active: root.allowed && (root.secure || back.focused()) && (root.screenLit || camera.pending > 0 || camera.recording)
        digitalZoom: root.digital
        flash: !root.hasFlash ? "off" : video ? (root.videoLight ? "torch" : "off") : root.photoFlash
        videoQuality: root.dualMode ? "1080p30"
            : root.longMode || root.panoMode ? (root.videoFormats.includes("4k30") ? "4k30" : "1080p30")
            : root.timeLapseMode
            ? (root.lapseFormats.indexOf(root.wantedLapseQuality) >= 0 ? root.wantedLapseQuality : "1080p30")
            : root.slowMode
            ? (root.slowFormats.indexOf(root.wantedSlowQuality) >= 0 ? root.wantedSlowQuality : root.slowFormats[0] || "1080p30")
            : root.normalFormats.indexOf(root.wantedQuality) >= 0 ? root.wantedQuality : "1080p30"
        stabilization: root.longMode || root.panoMode || (root.timeLapseMode ? root.wantedLapseSteady : root.wantedStabilization)
        ultraSteady: root.wantedUltraSteady && !root.longMode && !root.panoMode && !root.dualMode
        nightVideo: root.wantedNightVideo && !root.longMode && !root.panoMode && !root.dualMode
        panorama: video && root.panoMode
        dualView: video && root.dualMode ? root.wantedDualLayout : "off"
        longExposure: video && root.longMode ? root.wantedLongSeconds * 1000 : 0
        longExposureBlend: root.wantedLongBlend
        timeLapse: video && root.timeLapseMode ? root.wantedLapseSpeed : 0
        videoCodec: root.wantedCodec
        photoAspect: root.idMode ? 0 : root.xpanMode && !video ? 65 / 24 : root.aspects[root.wantedAspect]
        colorFilter: root.activeFilter
        portrait: root.portraitMode && !video
        tiltShift: root.tiltMode && !video
        idPhoto: root.idMode && !video
        livePhoto: root.wantedLive && root.liveShown
        hiRes: root.hiResActive
        watermark: root.wantedWatermark && !video && !root.docMode
        idPhotoBackground: root.idBackgrounds[root.wantedIdBackground].color
        idPhotoSize: Qt.size(root.idSizes[root.wantedIdSize].mm[0], root.idSizes[root.wantedIdSize].mm[1])
        tiltShiftCenter: root.wantedTiltCenter
        tiltShiftWidth: root.tiltWidths[root.wantedTiltWidth].half
        // QR codes, as stock's camera finds them, in the photo modes
        scanCodes: !video && !root.proMode && root.viewing < 0 && root.scanPath === "" && root.reviewing === ""
        portraitHelper: root.portraitPython ? [root.portraitPython, String(Qt.resolvedUrl("portrait-matte.py")).replace(/^file:\/\//, ""),
                                               root.portraitModel] : []
        portraitStrength: root.apertures[root.wantedAperture].strength
        exposureCompensation: root.canEv ? root.evSteps : 0
        mirrorFront: root.wantedMirror
        // Another side (front, back) starts at its own 1×.
        onCameraChanged: if (camera.hardwareZoom || root.zoomLenses.length && !root.zoomLenses.some(lens => lens.index === camera.cameraIndex)) root.zoom = 1
        onZoomRangeChanged: if (hardwareZoom) root.setZoom(1, false)
        onPhotoSaved: path => {
            if (root.captureFor) {
                root.reviewing = path;
            } else if (root.docMode && !root.scanPath) {
                root.scanCorners = [0, 0, 1, 0, 1, 1, 0, 1];
                root.scanPath = path;
                scanner.detect(path);
            }
        }
        onPhotoFailed: reason => status.show(reason)
        onRawSaved: status.show("RAW saved")
        onVideoFailed: reason => status.show(reason)
        onVideoSaved: path => { status.show("Video saved"); root.savePoster(path); }
        onRecordingChanged: if (recording) recordStart = Date.now()
        property real recordStart: 0
    }

    // How the phone is held (the edge that points up, from the shell's
    // orientation watcher), so photos and videos show upright; lying flat,
    // the last way it was held stands.
    Process {
        command: ["setpriv", "--pdeathsig", "TERM", root.bin("omarchy-mobile-rotation"), "watch"]
        running: camera.active
        stdout: SplitParser {
            onRead: data => {
                let held = "";
                try { held = JSON.parse(data).orientation; } catch (e) { return; }
                const degrees = { "normal": 0, "left-up": 90, "bottom-up": 180, "right-up": 270 }[held];
                if (degrees !== undefined) camera.deviceRotation = degrees;
            }
        }
    }

    // Stock's sounds: a shutter's click for a photo, a tone as recording
    // starts and stops (camera-sounds.py makes them); quiet with the alert
    // slider at vibrate or silent.
    property string slider: ""
    readonly property string soundDir: (Quickshell.env("XDG_CACHE_HOME") || Quickshell.env("HOME") + "/.cache")
                                       + "/omarchy-mobile"
    function sound(name) {
        if (slider === "" || slider === "ring")
            Quickshell.execDetached(["pw-play", "--media-role", "Notification", soundDir + "/camera-" + name + ".wav"]);
    }
    Process {
        command: ["python3", String(Qt.resolvedUrl("camera-sounds.py")).replace(/^file:\/\//, ""), root.soundDir]
        running: true
    }
    Process {
        command: ["setpriv", "--pdeathsig", "TERM", root.bin("omarchy-mobile-controls"), "watch"]
        running: camera.active
        stdout: SplitParser {
            onRead: data => {
                try { root.slider = JSON.parse(data).slider || ""; } catch (e) {}
            }
        }
    }

    // The shutter: a photo, or recording started; after the self-timer's
    // count where one is set (the shutter again cancels it).
    property int countdown: 0
    function shoot() {
        used();
        if (!camera.video && textMode) {
            readText();
        } else if (camera.video && (longMode || panoMode)) {
            sound("shutter");
            camera.startRecording();
        } else if (camera.video) {
            sound("record");
            camera.startRecording();
        } else if (canScreenFlash && wantedScreenFlash) {
            screenFlash();
        } else {
            sound("shutter");
            flashAnim.restart();
            camera.capture();
        }
    }
    function pressShutter() {
        if (countdown > 0) {
            countdown = 0;
        } else if (camera.recording) {
            camera.stopRecording();
            if (!longMode && !panoMode) sound("record");
        } else if (wantedTimer > 0) {
            countdown = wantedTimer;
        } else {
            shoot();
        }
    }
    Timer {
        interval: 1000
        repeat: true
        running: root.countdown > 0
        onTriggered: {
            // The camera gone meanwhile (the app sent away): no shot.
            if (camera.state !== "preview") root.countdown = 0;
            else if (--root.countdown === 0) root.shoot();
        }
    }

    // Seconds recorded, for the counter.
    property int recorded: 0
    function clock(seconds) {
        return Math.floor(seconds / 60) + ":" + String(seconds % 60).padStart(2, "0");
    }
    Timer {
        interval: 250
        repeat: true
        running: camera.recording
        triggeredOnStart: true
        onTriggered: root.recorded = Math.floor((Date.now() - camera.recordStart) / 1000)
    }

    // qs ipc call camera capture, or focus 0.5 0.3: for tests and scripts.
    IpcHandler {
        target: "camera"
        function capture(): void { camera.capture(); }
        // The shutter button, self-timer included.
        function shutter(): string { root.pressShutter(); return "" + root.countdown; }
        function timer(seconds: int): string { if (root.timerSteps.includes(seconds)) root.wantedTimer = seconds; return "" + root.wantedTimer; }
        function grid(on: bool): string { root.wantedGrid = on; return "" + root.wantedGrid; }
        function mirror(on: bool): string { root.wantedMirror = on; return "" + camera.mirrorFront; }
        function code(): string { return camera.scanCodes + " " + camera.code; }
        function filter(name: string): string { if (root.filters.some(f => f.name === name)) root.wantedFilter = name; return JSON.stringify(camera.colorFilter); }
        function screenFlash(on: bool): string { root.wantedScreenFlash = on; return root.canScreenFlash + " " + root.wantedScreenFlash; }
        function ev(steps: int): string { root.evSteps = steps; return "" + camera.exposureCompensation; }
        // Pro mode with these values set by hand (JSON: "iso", "exposureNs",
        // "kelvin", "focus", "ev"; {} for all automatic), for tests.
        function manual(values: string): string {
            root.proMode = true;
            camera.manual = Object.assign({ pro: true }, JSON.parse(values));
            return JSON.stringify(camera.manual);
        }
        function aspect(name: string): string { if (root.aspects[name] !== undefined) root.wantedAspect = name; return root.wantedAspect + " " + camera.photoAspect; }
        function focus(x: real, y: real): void { camera.focusAt(x, y); }
        function state(): string { return camera.state + " " + camera.focusState; }
        // Stock processing for the next photo (stock, starting, basic), mode, photos in flight.
        function processing(): string { return camera.processing + " " + camera.photoMode + " " + camera.pending; }
        function mode(name: string): string { camera.photoMode = name; return camera.photoMode; }
        function lens(index: int): void { camera.cameraIndex = index; }
        // A mode switch's blur, as the mode strip starts it
        function blurSwitch(): void { root.blurSwitch(); }
        // Front and back, as the button does it (the blurred turn)
        function flip(index: int): void { root.flipCamera(index); }
        function zoom(value: real): string { root.setZoom(value, true); return root.zoom + " " + root.digital + " " + camera.cameraIndex; }
        function cameras(): string { return camera.cameraIndex + " " + JSON.stringify(camera.cameras); }
        // Slow motion's frame rates switch to Slo-mo mode, the others to Video.
        function videoQuality(quality: string): string {
            root.slowMode = quality.startsWith("slow");
            root.longMode = root.panoMode = false;
            if (root.slowMode) root.wantedSlowQuality = quality;
            else root.wantedQuality = quality;
            return camera.videoQuality;
        }
        function stabilize(on: bool): string { root.wantedStabilization = on; return "" + camera.stabilization; }
        function ultraSteady(on: bool): string { root.wantedUltraSteady = on; return "" + camera.ultraSteady; }
        function nightVideo(on: bool): string { root.wantedNightVideo = on; return "" + camera.nightVideo; }
        // Time-lapse mode at this speed (15 to 1920), or 0 for video mode.
        function timeLapse(speed: int): string {
            if (speed > 0) {
                root.wantedLapseSpeed = speed;
                camera.video = true;
            }
            root.timeLapseMode = speed > 0;
            if (speed > 0) root.slowMode = root.longMode = root.panoMode = false;
            return "" + camera.timeLapse;
        }
        // Portrait mode (false: photo mode); "" if it is not available.
        function portrait(on: bool): string {
            if (!root.portraitPython) return "";
            root.portraitMode = on;
            if (on) {
                root.proMode = root.docMode = root.xpanMode = root.tiltMode = root.idMode = false;
                root.textMode = false;
                camera.video = false;
                camera.photoMode = "common";
            }
            return root.portraitPython;
        }
        // Scan mode (false: photo mode); the scan in review, and saving it.
        function scanMode(on: bool): string {
            root.docMode = on;
            if (on) {
                root.proMode = root.portraitMode = root.xpanMode = root.tiltMode = root.idMode = false;
                root.textMode = false;
                camera.video = false;
                camera.photoMode = "common";
            }
            return "" + root.docMode;
        }
        function scan(): string { return JSON.stringify({ path: root.scanPath, corners: root.scanCorners, busy: scanner.busy }); }
        // Text mode (false: photo mode), and what it read last.
        function textMode(on: bool): string {
            if (on && !root.canReadText) return "false";
            root.textMode = on;
            if (on) {
                root.proMode = root.docMode = root.portraitMode = root.xpanMode = root.tiltMode = root.idMode = false;
                camera.video = false;
                camera.photoMode = "common";
            }
            return "" + root.textMode;
        }
        function text(): string { return JSON.stringify({ shown: root.textShown, reading: textReader.running, text: root.textResult }); }
        function scanSave(style: string): void {
            if (style) root.scanStyle = style;
            scanner.scan(root.scanPath, root.scanCorners, root.scanStyle);
        }
        // Panorama mode (false: video mode).
        function panorama(on: bool): string {
            root.panoMode = on;
            root.dualMode = false;
            if (on) {
                root.timeLapseMode = root.slowMode = root.proMode = root.longMode = false;
                camera.video = true;
            }
            return "" + camera.panorama;
        }
        // The thumbnail shown while photos are processed, and how many are.
        function quick(): string { return camera.quickThumbnail + " " + camera.pending; }
        // The watermark on or off.
        function watermark(on: bool): string { root.wantedWatermark = on; return "" + camera.watermark; }
        // Live photos on or off.
        function live(on: bool): string { root.wantedLive = on; return "" + camera.livePhoto; }
        // 50 MP photos on or off.
        function hires(on: bool): string { root.wantedHiRes = on; return "" + camera.hiRes; }
        // ID photo mode (false: photo mode), its size and background (indexes).
        function idPhoto(on: bool, size: int, background: int): string {
            if (!root.portraitPython) return "";
            root.idMode = on;
            if (size >= 0 && size < root.idSizes.length) root.wantedIdSize = size;
            if (background >= 0 && background < root.idBackgrounds.length) root.wantedIdBackground = background;
            if (on) {
                root.proMode = root.docMode = root.portraitMode = root.xpanMode = root.tiltMode = false;
                root.textMode = false;
                camera.video = false;
                camera.photoMode = "common";
            }
            return camera.idPhoto + " " + camera.idPhotoSize + " " + camera.idPhotoBackground;
        }
        // Tilt-shift mode (false: photo mode), its band's centre (0..1 down)
        // and width (0 narrow, 1, 2 wide).
        function tiltShift(on: bool, center: real, width: int): string {
            root.tiltMode = on;
            root.wantedTiltCenter = Math.max(0.1, Math.min(0.9, center));
            if (width >= 0 && width < root.tiltWidths.length) root.wantedTiltWidth = width;
            if (on) {
                root.proMode = root.docMode = root.portraitMode = root.xpanMode = root.idMode = false;
                root.textMode = false;
                camera.video = false;
                camera.photoMode = "common";
            }
            return camera.tiltShift + " " + camera.tiltShiftCenter + " " + camera.tiltShiftWidth;
        }
        // XPan mode (false: photo mode), in black and white with mono.
        function xpan(on: bool, mono: bool): string {
            root.xpanMode = on;
            root.wantedXpanMono = mono;
            if (on) {
                root.proMode = root.docMode = root.portraitMode = root.tiltMode = root.idMode = false;
                root.textMode = false;
                camera.video = false;
                camera.photoMode = "common";
            }
            return camera.photoAspect + " " + JSON.stringify(camera.colorFilter);
        }
        // Dual view in a layout ("pip", "split"; "off": video mode).
        function dual(layout: string): string {
            root.dualMode = layout === "pip" || layout === "split";
            if (root.dualMode) {
                root.wantedDualLayout = layout;
                root.timeLapseMode = root.slowMode = root.proMode = root.longMode = root.panoMode = false;
                camera.cameraIndex = root.backIndex;
                camera.video = true;
            }
            return JSON.stringify({ view: camera.dualView, running: camera.dualRunning, rotation: camera.dualRotation });
        }
        // Long exposure mode for seconds (0: video mode), "average" or "lighten".
        function longExposure(seconds: int, blend: string): string {
            root.panoMode = root.dualMode = false;
            root.longMode = seconds > 0;
            if (seconds > 0) {
                root.timeLapseMode = root.slowMode = root.proMode = false;
                if (root.longSeconds.includes(seconds)) root.wantedLongSeconds = seconds;
                if (blend === "average" || blend === "lighten") root.wantedLongBlend = blend;
                camera.video = true;
            }
            return camera.longExposure + " " + camera.longExposureBlend;
        }
        function codec(name: string): string { root.wantedCodec = name; return camera.videoCodec; }
        function flash(mode: string): string {
            if (mode === "light") root.videoLight = true;
            else if (mode === "dark") root.videoLight = false;
            else root.photoFlash = mode;
            return camera.flash;
        }
        function video(on: bool): void { camera.video = on; }
        // The roll: open it at index (-1 closes), play or pause a video
        // there, and what the page shows.
        function view(index: int): void { root.viewing = index; }
        function toggle(): void { if (gallery.currentItem) gallery.currentItem.toggle(); }
        function page(): string {
            const page = gallery.currentItem;
            const clip = page && (page.video || page.motion) ? page.children.find(child => child.item && child.item.player) : null;
            const player = clip ? clip.item.player : null;
            return JSON.stringify({ index: gallery.currentIndex, path: page ? page.filePath : "", video: page ? page.video : false,
                                    motion: page ? page.motion : false,
                                    shown: clip ? clip.item.shown : false, playing: player ? player.playing : false,
                                    position: player ? player.position : 0, duration: player ? player.duration : 0,
                                    error: player ? player.error : "" });
        }
        function record(): void { camera.startRecording(); }
        function stop(): string { camera.stopRecording(); return camera.lastVideo; }
        function recording(): string {
            return camera.canRecord + " " + camera.video + " " + camera.recording + " " + camera.lastVideo;
        }
    }

    FolderListModel {
        id: photos
        folder: "file://" + camera.photoFolder
        // Secure: this session's files only (a name nothing has before one).
        nameFilters: !root.secure ? ["*.jpg", "*.jpeg", "*.JPG", "*.JPEG", "*.mp4", "*.MP4", "*.ogv"]
            : root.sessionNames.length ? root.sessionNames : ["omarchy-secure-none"]
        sortField: FolderListModel.Time
        showDirs: false
    }

    // Secure: above the lock screen (the layer rule in hypr-mobile.lua);
    // the app's items (ui) move here as it starts.
    PanelWindow {
        id: secureWin
        visible: root.secure
        color: MobileTheme.background
        anchors { top: true; bottom: true; left: true; right: true }
        exclusionMode: ExclusionMode.Ignore
        WlrLayershell.layer: WlrLayer.Overlay
        WlrLayershell.namespace: "omarchy-mobile-secure-camera"
        WlrLayershell.keyboardFocus: WlrKeyboardFocus.None
    }

    FloatingWindow {
        id: win
        visible: !root.secure
        title: "Camera"
        implicitWidth: 480
        implicitHeight: 1040
        color: MobileTheme.background
        onClosed: AppExit.quit()
        onBackingWindowVisibleChanged: if (!backingWindowVisible) AppExit.quit()

        // All of the app's items, here or in secureWin. They keep the
        // window's indentation (their history reads better that way).
        Item {
        id: ui
        anchors.fill: parent

        AppBack {
            id: back
            width: 0
            height: 0
            windowTitle: "Camera"
            onBack: {
                if (root.scanPath) root.cancelScan();
                else if (root.reviewing) root.reviewing = "";
                else if (root.viewing >= 0) root.viewing = -1;
                else AppExit.quit();
            }
        }

        // The volume keys are a shutter while the camera is in front, as on
        // Android (not over a photo, nor in the shell's drawers).
        AppVolumeKeys {
            width: 0
            height: 0
            active: camera.active && root.viewing < 0 && root.reviewing === "" && root.scanPath === ""
            onPressed: if (shutter.ready) root.pressShutter()
        }

        // The screen flash's light, over everything.
        Rectangle {
            anchors.fill: parent
            z: 100
            visible: root.screenFlashing
            color: "#fff6e8"
        }
        // Every touch counts as use (a passive grab on top: the controls
        // below still get it).
        Item {
            anchors.fill: parent
            z: 101
            PointHandler { onActiveChanged: if (active) root.used() }
        }
        IdleInhibitor {
            window: root.secure ? secureWin : win
            enabled: camera.active && root.screenLit && (camera.recording || root.recentlyUsed)
        }

        GrantPage {
            anchors.fill: parent
            anchors.margins: 24
            visible: root.ready && !root.allowed
            requests: root.requests
            onAllowed: root.grantNext()
            onDenied: AppExit.quit()
        }

        Item {
            id: stage
            anchors.fill: parent
            visible: root.allowed

            // The sensor is 4:3, and video 16:9; upright on a portrait
            // screen that is 3:4 or 9:16. Photos cut to 16:9 or 1:1 show
            // the picture scaled to fill that shape (cover), as they will be.
            Rectangle {
                id: frame
                readonly property real shape: camera.video ? 16 / 9 : root.idMode ? 4 / 3 : root.xpanMode ? 65 / 24
                                            : root.wantedAspect === "16:9" ? 16 / 9
                                            : root.wantedAspect === "1:1" ? 1 : 4 / 3
                // The preview upright (width over height), and the scale that
                // makes it fill the frame; the part of it in sight, across
                // and down, for taps and the focus ring.
                readonly property real pictureAspect: camera.previewSize.width > 0
                    ? (camera.rotation % 180 ? camera.previewSize.height / camera.previewSize.width
                                             : camera.previewSize.width / camera.previewSize.height) : 3 / 4
                readonly property real frameAspect: width / Math.max(1, height)
                readonly property real cover: Math.max(frameAspect / pictureAspect, pictureAspect / frameAspect)
                readonly property real seenX: Math.min(1, frameAspect / pictureAspect)
                readonly property real seenY: Math.min(1, pictureAspect / frameAspect)
                // (XPan's strip is narrower than the screen)
                width: Math.min(parent.width, Math.round((parent.height - controls.height) / shape))
                height: Math.min(Math.round(width * shape), parent.height - controls.height)
                x: Math.round((parent.width - width) / 2)
                y: Math.max(0, Math.round((parent.height - height - controls.height) / 2))
                clip: true
                color: "black"

                Item {
                    id: lensView
                    anchors.fill: parent
                    // Hidden behind the still while the lens changes.
                    opacity: root.frozen && !stillFade.running ? 0 : 1
                    // Dual view split: the picture's middle in the upper half
                    // (the front camera has the lower), as recorded
                    transform: Translate { y: dualOverlay.split ? -frame.height / 4 : 0 }
                    // The photo's colour filter, shown as it will come out.
                    // Tilt-shift's band and blur likewise.
                    readonly property bool tilted: root.tiltMode && !camera.video
                    layer.enabled: root.activeFilter.length === 12 || tilted
                    layer.effect: tilted ? tiltEffect : filterEffect
                    Component {
                        id: filterEffect
                        ShaderEffect {
                            readonly property var m: root.activeFilter
                            property matrix4x4 colorMatrix: m.length === 12
                                ? Qt.matrix4x4(m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], 0, 0, 0, 1)
                                : Qt.matrix4x4()
                            fragmentShader: Qt.resolvedUrl("preview-filter.frag.qsb")
                        }
                    }
                    Component {
                        id: tiltEffect
                        ShaderEffect {
                            property real center: root.wantedTiltCenter
                            property real halfWidth: root.tiltWidths[root.wantedTiltWidth].half
                            property point texel: Qt.point(1 / Math.max(1, width), 1 / Math.max(1, height))
                            fragmentShader: Qt.resolvedUrl("preview-tiltshift.frag.qsb")
                        }
                    }
                    // Inside the lens view, so the still of a lens change is
                    // mirrored the same.
                    Item {
                        id: mirror
                        anchors.fill: parent
                        transform: Scale { origin.x: mirror.width / 2; xScale: root.mirrored ? -1 : 1 }
                        Viewfinder {
                            id: viewfinder
                            session: camera
                            anchors.centerIn: parent
                            width: camera.rotation % 180 ? parent.height : parent.width
                            height: camera.rotation % 180 ? parent.width : parent.height
                            rotation: camera.rotation
                            scale: root.digital * frame.cover
                            // The lens's dark, tinted corners corrected in the
                            // preview as in photos, from the gain map installed
                            // for this camera's sensor
                            // (/etc/omarchy-mobile/camera/shading/MODEL.png).
                            // The frame keeps its aspect ratio in the item, which
                            // is in the sensor's orientation (the rotation is the
                            // item's).
                            readonly property real frameAspect: camera.previewSize.width > 0
                                ? camera.previewSize.width / camera.previewSize.height : 4 / 3
                            readonly property vector4d frameRect: {
                                const aspect = width / Math.max(1, height);
                                if (aspect > frameAspect) {
                                    const w = frameAspect / aspect;
                                    return Qt.vector4d((1 - w) / 2, 0, w, 1);
                                }
                                const h = aspect / frameAspect;
                                return Qt.vector4d(0, (1 - h) / 2, 1, h);
                            }
                            layer.enabled: shadingMap.status === Image.Ready
                            layer.effect: ShaderEffect {
                                property var gainMap: shadingMap
                                property vector4d frameRect: viewfinder.frameRect
                                property real strength: 0.85
                                fragmentShader: Qt.resolvedUrl("preview-shading.frag.qsb")
                            }
                        }
                    }
                    Image {
                        id: shadingMap
                        visible: false
                        readonly property var entry: camera.cameras[camera.cameraIndex]
                        // Only a sensor's model has a map (imx615, lyt808): the stock
                        // stack's cameras ("back (all lenses) 6.1 mm") shade their own.
                        source: entry && /^[a-z0-9_-]+$/.test(entry.model || "")
                            ? "file:///etc/omarchy-mobile/camera/shading/" + entry.model + ".png" : ""
                        smooth: true
                    }
                }
                // Dual view: the front camera where the recording has it
                // (DualCompose's placement), mirrored as the front camera's
                // preview always is.
                Item {
                    id: dualOverlay
                    readonly property bool shown: camera.dualRunning && camera.video && root.dualMode
                    readonly property bool split: shown && root.wantedDualLayout === "split"
                    // The front's frames upright: 1080 x 1440
                    readonly property var place: shown ? camera.dualPlacement(frame.width, frame.height, 1080, 1440) : null
                    readonly property rect source: place ? place.secondSource : Qt.rect(0, 0, 1, 1)
                    visible: shown
                    x: place ? place.second.x * frame.width : 0
                    y: place ? place.second.y * frame.height : 0
                    width: place ? place.second.width * frame.width : 0
                    height: place ? place.second.height * frame.height : 0
                    clip: true
                    Rectangle {
                        anchors.fill: parent
                        color: "black"
                    }
                    Item {
                        id: dualPicture
                        // All of the upright front picture; the overlay shows
                        // the part of it the recording does
                        width: parent.width / dualOverlay.source.width
                        height: parent.height / dualOverlay.source.height
                        x: -dualOverlay.source.x * width
                        y: -dualOverlay.source.y * height
                        transform: Scale { origin.x: dualPicture.width / 2; xScale: -1 }
                        Viewfinder {
                            session: camera
                            secondary: true
                            anchors.centerIn: parent
                            width: camera.dualRotation % 180 ? parent.height : parent.width
                            height: camera.dualRotation % 180 ? parent.width : parent.height
                            rotation: camera.dualRotation
                        }
                    }
                    Rectangle {
                        anchors.fill: parent
                        color: "transparent"
                        border.color: "white"
                        border.width: 2
                        visible: !dualOverlay.split
                    }
                }

                // ID photo: where the head goes.
                Item {
                    anchors.fill: parent
                    visible: root.idMode && !camera.video
                    Rectangle {
                        width: parent.width * 0.42
                        height: width * 1.3
                        x: (parent.width - width) / 2
                        y: parent.height * 0.36 - height / 2
                        radius: width / 2
                        color: "transparent"
                        border.color: Qt.rgba(1, 1, 1, 0.7)
                        border.width: 2
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: parent.height * 0.75
                        text: "Head in the oval, shoulders in the picture"
                        color: "white"
                        style: Text.Outline
                        styleColor: Qt.rgba(0, 0, 0, 0.6)
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 15
                    }
                }
                // Tilt-shift: the band's edges; drag to move it.
                Item {
                    anchors.fill: parent
                    visible: root.tiltMode && !camera.video
                    readonly property real half: root.tiltWidths[root.wantedTiltWidth].half
                    Repeater {
                        model: [-1, 1]
                        Rectangle {
                            required property int modelData
                            width: parent.width
                            height: 2
                            y: Math.round((root.wantedTiltCenter + modelData * parent.half) * frame.height) - 1
                            color: Qt.rgba(1, 1, 1, 0.6)
                        }
                    }
                    DragHandler {
                        target: null
                        xAxis.enabled: false
                        maximumPointCount: 1
                        property real startCenter: 0.5
                        onActiveChanged: if (active) startCenter = root.wantedTiltCenter
                        onTranslationChanged: if (active) root.wantedTiltCenter = Math.max(0.1, Math.min(0.9,
                            startCenter + translation.y / Math.max(1, frame.height)))
                    }
                }

                // The last picture before a lens change, zoomed with the pinch.
                ShaderEffectSource {
                    id: still
                    anchors.fill: parent
                    sourceItem: lensView
                    live: false
                    visible: root.frozen
                    scale: root.flipping ? 1 : root.zoom / root.frozenZoom
                    layer.enabled: root.flipping
                    layer.effect: MultiEffect { blurEnabled: true; blur: 1.0; blurMax: 40 }
                    transform: Rotation {
                        origin.x: still.width / 2
                        origin.y: still.height / 2
                        axis { x: 0; y: 1; z: 0 }
                        angle: root.flipping ? root.flipAngle : 0
                    }
                    NumberAnimation {
                        id: stillFade
                        target: still; property: "opacity"; from: 1; to: 0
                        duration: 180; easing.type: Easing.OutQuad
                        onFinished: { root.frozen = false; root.flipping = false; still.opacity = 1; }
                    }
                }

                PinchHandler {
                    id: pinch
                    target: null
                    enabled: camera.state === "preview" && !camera.recording
                    property real startZoom: 1
                    onActiveChanged: {
                        if (active) { startZoom = root.zoom; return; }
                        liveLens.stop();
                        root.setZoom(root.zoom, true);
                    }
                    onActiveScaleChanged: {
                        if (!active) return;
                        root.setZoom(startZoom * activeScale, false);
                        const lens = camera.hardwareZoom ? null : root.lensFor(root.zoom);
                        if (lens && lens.index !== (root.frozen ? root.pendingLens : camera.cameraIndex) && !camera.video) {
                            if (!liveLens.running) liveLens.start();
                        } else {
                            liveLens.stop();
                        }
                    }
                }

                Rectangle {
                    id: flash
                    anchors.fill: parent
                    color: "white"
                    opacity: 0
                    NumberAnimation on opacity { id: flashAnim; from: 0.7; to: 0; duration: 220; running: false }
                }

                // Rule-of-thirds grid.
                Repeater {
                    model: root.wantedGrid ? 4 : 0
                    Rectangle {
                        required property int index
                        readonly property bool across: index >= 2
                        x: across ? 0 : Math.round(frame.width * (index + 1) / 3)
                        y: across ? Math.round(frame.height * (index - 1) / 3) : 0
                        width: across ? frame.width : 1
                        height: across ? 1 : frame.height
                        color: Qt.rgba(1, 1, 1, 0.45)
                    }
                }

                // The self-timer's count.
                Text {
                    anchors.centerIn: parent
                    visible: root.countdown > 0
                    text: root.countdown
                    color: "white"
                    style: Text.Outline
                    styleColor: Qt.rgba(0, 0, 0, 0.45)
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 140
                    font.bold: true
                }

                // Hold still while a shot's frames are taken, as stock's
                // Night asks: shown once a capture has lasted 0.4 s (Night
                // takes seconds), gone the moment the camera has them (its
                // preview back), with the seconds so far. Moving earlier took
                // another subject (October 19).
                Item {
                    id: holdStill
                    property bool shown: false
                    property double since: 0
                    property real seconds: 0
                    anchors.centerIn: parent
                    width: 140
                    height: 140
                    visible: shown && camera.state === "capturing"
                    Timer {
                        interval: 400
                        running: camera.state === "capturing" && !camera.video
                        onTriggered: {
                            holdStill.since = Date.now() - interval;
                            holdStill.shown = true;
                        }
                    }
                    Connections {
                        target: camera
                        function onStateChanged() { if (camera.state !== "capturing") holdStill.shown = false; }
                    }
                    Timer {
                        interval: 100
                        repeat: true
                        running: holdStill.visible
                        onTriggered: holdStill.seconds = (Date.now() - holdStill.since) / 1000
                    }
                    Rectangle {
                        anchors.fill: parent
                        radius: width / 2
                        color: Qt.rgba(0, 0, 0, 0.5)
                    }
                    Canvas {
                        id: holdArc
                        anchors.fill: parent
                        onPaint: {
                            const ctx = getContext("2d");
                            ctx.reset();
                            ctx.lineWidth = 5;
                            ctx.lineCap = "round";
                            ctx.strokeStyle = Qt.rgba(1, 1, 1, 0.25);
                            ctx.beginPath();
                            ctx.arc(width / 2, height / 2, width / 2 - 6, 0, 2 * Math.PI);
                            ctx.stroke();
                            ctx.strokeStyle = MobileTheme.accent;
                            ctx.beginPath();
                            ctx.arc(width / 2, height / 2, width / 2 - 6, -Math.PI / 2, Math.PI / 6);
                            ctx.stroke();
                        }
                        RotationAnimator on rotation {
                            from: 0
                            to: 360
                            duration: 1200
                            loops: Animation.Infinite
                            running: holdStill.visible
                        }
                    }
                    Column {
                        anchors.centerIn: parent
                        spacing: 2
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: "Hold still"
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 17
                            font.bold: true
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: holdStill.seconds.toFixed(1) + " s"
                            color: MobileTheme.secondary
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 14
                        }
                    }
                }

                // Theme accent once focused; dimmed if focus failed.
                Rectangle {
                    id: ring
                    readonly property color tint: camera.focusState === "focused" ? MobileTheme.accent
                        : camera.focusState === "failed" ? MobileTheme.muted : "white"
                    width: 76
                    height: 76
                    radius: 38
                    color: "transparent"
                    border.width: 2
                    border.color: tint
                    visible: camera.focusPoint.x >= 0
                    // From the picture to the frame, through the zoom and the cover.
                    readonly property real frameX: 0.5 + (camera.focusPoint.x - 0.5) * root.digital / frame.seenX
                    readonly property real frameY: 0.5 + (camera.focusPoint.y - 0.5) * root.digital / frame.seenY
                    x: (root.mirrored ? 1 - frameX : frameX) * frame.width - width / 2
                    y: frameY * frame.height - height / 2
                    scale: 1
                    NumberAnimation on scale { id: ringAnim; from: 1.35; to: 1; duration: 180; running: false }
                }

                TapHandler {
                    enabled: camera.state === "preview" && camera.canFocus
                    onTapped: point => {
                        // Through the mirror, the digital zoom and the cover,
                        // to where that is on the sensor.
                        const x = point.position.x / frame.width;
                        camera.focusAt(0.5 + ((root.mirrored ? 1 - x : x) - 0.5) * frame.seenX / root.digital,
                                       0.5 + (point.position.y / frame.height - 0.5) * frame.seenY / root.digital);
                        ringAnim.restart();
                    }
                    onLongPressed: {
                        camera.resetFocus();
                        root.evSteps = 0;
                    }
                }

                // Exposure compensation (stock's sun), kept clear of the
                // picture: a pinch or a focus tap never reaches it (by the
                // focus ring, a finger of a pinch kept changing it). Its chip
                // sits at the left end of the lens buttons (above the zoom
                // bar) and shows the value; a tap opens a slider above it
                // (drag along it), a long press puts it back to zero.
                Rectangle {
                    id: evChip
                    x: 12
                    y: !lensRow.visible ? parent.height - height - 16
                       : root.zoomBarMode ? lensRow.y - height - 10 : lensRow.y + (lensRow.height - height) / 2
                    width: evLabel.implicitWidth + 24
                    height: 36
                    radius: 18
                    color: Qt.rgba(0, 0, 0, 0.45)
                    border.width: evBar.open ? 2 : 0
                    border.color: MobileTheme.accent
                    visible: root.canEv && camera.state !== "error" && evBar.span > 0
                    Text {
                        id: evLabel
                        anchors.centerIn: parent
                        text: "\u2600 " + root.evText(root.evSteps)
                        color: root.evSteps !== 0 ? MobileTheme.accent : "white"
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 14
                    }
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -6
                        onClicked: evBar.open = !evBar.open
                        onPressAndHold: {
                            root.evSteps = 0;
                            evBar.open = false;
                        }
                    }
                }
                Item {
                    id: evBar
                    property bool open: false
                    readonly property int span: root.evCaps ? root.evCaps.evMax - root.evCaps.evMin : 0
                    readonly property real position: span > 0 ? (root.evSteps - root.evCaps.evMin) / span : 0.5
                    readonly property real zero: span > 0 ? -root.evCaps.evMin / span : 0.5
                    readonly property real track: width - 48
                    visible: open && evChip.visible && !zoomDrag.active
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    y: evChip.y - height - 12
                    height: 48
                    // Closes by itself a while after the last touch.
                    onVisibleChanged: if (visible) evClose.restart()
                    Timer { id: evClose; interval: 4000; onTriggered: evBar.open = false }
                    Rectangle {
                        anchors.fill: parent
                        radius: 24
                        color: Qt.rgba(0, 0, 0, 0.45)
                    }
                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        x: 24
                        width: evBar.track
                        height: 2
                        color: Qt.rgba(1, 1, 1, 0.5)
                    }
                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        x: 24 + evBar.track * evBar.zero - width / 2
                        width: 2
                        height: 14
                        color: "white"
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        x: 24 + evBar.track * evBar.position - width / 2
                        text: "\u2600"
                        color: root.evSteps !== 0 ? MobileTheme.accent : "white"
                        style: Text.Outline
                        styleColor: Qt.rgba(0, 0, 0, 0.5)
                        font.pixelSize: 26
                    }
                    // Dragged along from where the finger lands (fine steps).
                    MouseArea {
                        anchors.fill: parent
                        preventStealing: true
                        property real startX: 0
                        property int startSteps: 0
                        onPressed: mouse => {
                            startX = mouse.x;
                            startSteps = root.evSteps;
                            evClose.stop();
                        }
                        onPositionChanged: mouse => {
                            const steps = startSteps + Math.round((mouse.x - startX) / evBar.track * evBar.span);
                            root.evSteps = Math.max(root.evCaps.evMin, Math.min(root.evCaps.evMax, steps));
                        }
                        onReleased: evClose.restart()
                        onCanceled: evClose.restart()
                    }
                }

                // A QR code in sight: a link opens, other text is copied.
                Rectangle {
                    id: codeChip
                    readonly property bool link: /^https?:\/\//i.test(camera.code)
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: lensRow.visible ? lensRow.top : parent.bottom
                    anchors.bottomMargin: 16
                    width: Math.min(frame.width - 48, codeLabel.implicitWidth + 32)
                    height: 44
                    radius: 22
                    color: Qt.rgba(0, 0, 0, 0.6)
                    border.width: 2
                    border.color: MobileTheme.accent
                    visible: camera.code !== "" && camera.state === "preview" && !pro.visible && !root.secure
                    Text {
                        id: codeLabel
                        anchors.centerIn: parent
                        width: Math.min(implicitWidth, parent.width - 32)
                        elide: Text.ElideRight
                        text: (codeChip.link ? "\u{F0337}  Open " : "\u{F018F}  Copy ")
                            + camera.code.replace(/^https?:\/\//i, "").replace(/\s+/g, " ")
                        color: "white"
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 15
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (codeChip.link) {
                                Quickshell.execDetached(["xdg-open", camera.code]);
                            } else {
                                Quickshell.execDetached(["wl-copy", "--", camera.code]);
                                status.show("Copied");
                            }
                        }
                    }
                }

                // Pro mode's controls, above the lens buttons.
                ProControls {
                    id: pro
                    camera: camera
                    active: root.proMode
                    values: root.savedPro
                    onValuesChanged: root.saveSettings()
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: lensRow.visible ? lensRow.top : parent.bottom
                    anchors.bottomMargin: 14
                    scaleWidth: Math.min(420, frame.width - 140)
                }

                // Stock's zoom ruler: dragging sideways along the lens buttons
                // zooms smoothly (a doubling every 120 px), the stops marked
                // around the zoom in use.
                Item {
                    id: zoomRuler
                    property bool shown: false
                    readonly property real pixelsPerDoubling: 120
                    readonly property var stops: [0.6, 1, 2, 3, 5, 10, 20, 30, 60, 120]
                        .filter(z => z >= root.minZoom - 0.001 && z <= root.maxZoom + 0.001)
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: lensRow.top
                    anchors.bottomMargin: 10
                    height: 56
                    clip: true
                    visible: shown || zoomDrag.active
                    Timer { id: rulerHide; interval: 1200; onTriggered: zoomRuler.shown = false }
                    Rectangle {
                        anchors.fill: parent
                        color: Qt.rgba(0, 0, 0, 0.35)
                    }
                    Repeater {
                        model: zoomRuler.stops
                        Item {
                            required property var modelData
                            x: zoomRuler.width / 2 + Math.log2(modelData / root.zoom) * zoomRuler.pixelsPerDoubling - width / 2
                            y: 6
                            width: 48
                            height: 44
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 2
                                height: 12
                                color: "white"
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: 16
                                text: parent.modelData + "×"
                                color: "white"
                                font.family: MobileTheme.fontFamily
                                font.pixelSize: 13
                            }
                        }
                    }
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: 2
                        width: 3
                        height: 22
                        radius: 1
                        color: MobileTheme.accent
                    }
                }

                // The zoom control at the bottom. With the camera's own zoom
                // (stock's, the back camera's photos), stock's zoom bar: drag
                // it sideways for 0.1x steps (a doubling every 150 px), held
                // a moment at the marked stops; a tap on a stop goes there,
                // and pinching still zooms. Otherwise one button per camera
                // on this side (1x, 3x), dragged along for the ruler above.
                Item {
                    id: lensRow
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 12
                    height: root.zoomBarMode ? zoomBar.height : lensButtons.height
                    visible: root.lenses.length > 0 && !camera.recording && !root.hiResPinned
                    Row {
                        id: lensButtons
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 4
                        spacing: 12
                        visible: !root.zoomBarMode
                        DragHandler {
                            id: zoomDrag
                            target: null
                            yAxis.enabled: false
                            enabled: camera.state === "preview"
                            property real startZoom: 1
                            onActiveChanged: {
                                if (active) {
                                    startZoom = root.zoom;
                                    zoomRuler.shown = true;
                                    rulerHide.stop();
                                } else {
                                    root.setZoom(root.zoom, true);
                                    rulerHide.restart();
                                }
                            }
                            onTranslationChanged: {
                                if (active)
                                    root.setZoom(startZoom * Math.pow(2, -translation.x / zoomRuler.pixelsPerDoubling), false);
                            }
                        }
                        Repeater {
                            model: root.lenses
                            Rectangle {
                                required property var modelData
                                readonly property bool current: camera.hardwareZoom ? root.stopFor(root.zoom) === modelData.zoom
                                                                                    : modelData.index === camera.cameraIndex
                                width: Math.max(44, label.implicitWidth + 20)
                                height: 44
                                radius: 22
                                color: Qt.rgba(0, 0, 0, 0.45)
                                border.width: current ? 2 : 0
                                border.color: MobileTheme.accent
                                Text {
                                    id: label
                                    anchors.centerIn: parent
                                    // The lens in use shows the zoom while it differs from the lens's own.
                                    text: parent.current && parent.modelData.zoom < 1000 && Math.abs(root.zoom - parent.modelData.zoom) > 0.05
                                          ? root.zoomLabel(root.zoom) : parent.modelData.label
                                    color: parent.current ? MobileTheme.accent : "white"
                                    font.family: MobileTheme.fontFamily
                                    font.pixelSize: 15
                                    font.bold: parent.current
                                }
                                // Takes the press, so the tap does not also focus.
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: {
                                        if (parent.modelData.zoom < 1000) root.setZoom(parent.modelData.zoom, true);
                                        else root.flipCamera(parent.modelData.index);
                                    }
                                }
                            }
                        }
                    }
                    Item {
                        id: zoomBar
                        readonly property real pixelsPerDoubling: 150
                        readonly property var stops: [0.6, 1, 2, 3, 5, 10, 20, 30, 60, 120]
                            .filter(z => z >= root.minZoom - 0.001 && z <= root.maxZoom + 0.001)
                        // Minor ticks, finer where the zoom is low.
                        readonly property var ticks: {
                            const list = [];
                            for (let z = Math.ceil(root.minZoom * 10 - 0.01) / 10; z <= root.maxZoom + 0.001;) {
                                list.push(Math.round(z * 10) / 10);
                                z += z < 2 - 0.001 ? 0.1 : z < 5 - 0.001 ? 0.5 : z < 20 - 0.001 ? 1 : z < 60 - 0.001 ? 5 : 10;
                            }
                            return list;
                        }
                        function at(zoom) { return width / 2 + Math.log2(zoom / root.zoom) * pixelsPerDoubling; }
                        // A zoom in 0.1x steps, a stop when within 12 px of one.
                        function settle(zoom) {
                            const clamped = Math.max(root.minZoom, Math.min(root.maxZoom, zoom));
                            for (const stop of stops)
                                if (Math.abs(Math.log2(clamped / stop)) * pixelsPerDoubling < 12) return stop;
                            return Math.max(root.minZoom, Math.min(root.maxZoom, Math.round(clamped * 10) / 10));
                        }
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 70
                        visible: root.zoomBarMode
                        clip: true
                        Rectangle {
                            anchors.fill: parent
                            anchors.topMargin: 22
                            color: Qt.rgba(0, 0, 0, 0.4)
                        }
                        // Takes the press, so the tap does not also focus; a
                        // tap near a stop's label goes to that stop.
                        MouseArea {
                            anchors.fill: parent
                            anchors.topMargin: 22
                            onClicked: mouse => {
                                let best = null;
                                for (const stop of zoomBar.stops)
                                    if (Math.abs(zoomBar.at(stop) - mouse.x) < 36 &&
                                        (best === null || Math.abs(zoomBar.at(stop) - mouse.x) < Math.abs(zoomBar.at(best) - mouse.x)))
                                        best = stop;
                                if (best !== null) root.setZoom(best, true);
                            }
                        }
                        Repeater {
                            model: zoomBar.ticks
                            Rectangle {
                                required property var modelData
                                readonly property bool major: zoomBar.stops.indexOf(modelData) >= 0
                                x: zoomBar.at(modelData) - width / 2
                                y: 24
                                width: major ? 2 : 1
                                height: major ? 14 : 8
                                color: major ? "white" : Qt.rgba(1, 1, 1, 0.55)
                                visible: x > -4 && x < zoomBar.width + 4
                            }
                        }
                        Repeater {
                            model: zoomBar.stops
                            Text {
                                required property var modelData
                                x: zoomBar.at(modelData) - width / 2
                                y: 42
                                text: modelData + "×"
                                color: Math.abs(root.zoom - modelData) < 0.05 ? MobileTheme.accent : "white"
                                font.family: MobileTheme.fontFamily
                                font.pixelSize: 13
                                font.bold: Math.abs(root.zoom - modelData) < 0.05
                                visible: x > -width && x < zoomBar.width
                            }
                        }
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            y: 22
                            width: 3
                            height: 18
                            radius: 1
                            color: MobileTheme.accent
                        }
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            y: 0
                            width: zoomValue.implicitWidth + 18
                            height: 20
                            radius: 10
                            color: Qt.rgba(0, 0, 0, 0.55)
                            Text {
                                id: zoomValue
                                anchors.centerIn: parent
                                text: root.zoomLabel(root.zoom)
                                color: MobileTheme.accent
                                font.family: MobileTheme.fontFamily
                                font.pixelSize: 13
                                font.bold: true
                            }
                        }
                        DragHandler {
                            id: barDrag
                            target: null
                            yAxis.enabled: false
                            enabled: camera.state === "preview"
                            property real startZoom: 1
                            onActiveChanged: {
                                if (active) startZoom = root.zoom;
                                else root.setZoom(root.zoom, true);
                            }
                            onTranslationChanged: {
                                if (active)
                                    root.setZoom(zoomBar.settle(startZoom * Math.pow(2, -translation.x / zoomBar.pixelsPerDoubling)), false);
                            }
                        }
                    }
                }

                // The flash: tap for the next mode.
                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.margins: 16
                    width: flashLabel.implicitWidth + 28
                    height: 36
                    radius: 18
                    color: Qt.rgba(0, 0, 0, 0.45)
                    visible: (root.hasFlash || root.canScreenFlash) && camera.state === "preview"
                    readonly property bool lit: root.canScreenFlash ? root.wantedScreenFlash : camera.flash !== "off"
                    border.width: lit ? 2 : 0
                    border.color: MobileTheme.accent
                    Text {
                        id: flashLabel
                        anchors.centerIn: parent
                        text: root.canScreenFlash ? (root.wantedScreenFlash ? "Screen flash on" : "Screen flash off")
                            : camera.video ? (root.videoLight ? "Light on" : "Light off")
                            : "Flash " + root.photoFlash
                        color: parent.lit ? MobileTheme.accent : "white"
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 15
                    }
                    // Takes the press, so the tap does not also focus.
                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (root.canScreenFlash) root.wantedScreenFlash = !root.wantedScreenFlash;
                            else if (camera.video) root.videoLight = !root.videoLight;
                            else root.photoFlash = { "off": "auto", "auto": "on", "on": "off" }[root.photoFlash];
                        }
                    }
                }

                // Which processing the next photo gets, where the camera has
                // a choice (the OnePlus 13's stock pipeline): never a quiet
                // fallback to the camera driver's basic photo.
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: parent.top
                    anchors.topMargin: 16
                    width: processingLabel.implicitWidth + 28
                    height: 36
                    radius: 18
                    color: Qt.rgba(0, 0, 0, 0.45)
                    visible: camera.processing !== "" && !camera.video && !camera.recording
                    border.width: camera.processing === "basic" && !root.proMode ? 2 : 0
                    border.color: "#f0a020"
                    Text {
                        id: processingLabel
                        anchors.centerIn: parent
                        // Pro photos are the camera's own by design.
                        text: root.proMode ? "Pro"
                            : camera.processing === "stock" ? (camera.photoMode === "night" ? "Night" : "HDR")
                            : camera.processing === "starting" ? "HDR starting"
                            : "Basic photo"
                        color: camera.processing === "stock" || root.proMode ? MobileTheme.accent
                            : camera.processing === "basic" ? "#f0a020" : "white"
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 15
                    }
                }

                // Video format and stabilisation (video mode), the self-timer
                // and the grid, while not recording: tap for the next one.
                Column {
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 16
                    spacing: 8
                    visible: camera.state === "preview" && !camera.recording && root.countdown === 0
                    Rectangle {
                        anchors.right: parent.right
                        width: formatLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: camera.video && !root.longMode && !root.panoMode && !root.dualMode && root.shownFormats.length > 1
                        Text {
                            id: formatLabel
                            anchors.centerIn: parent
                            text: root.timeLapseMode ? (camera.videoQuality.startsWith("4k") ? "4K" : "1080p")
                                : root.slowMode ? camera.videoQuality.slice(4) + " fps"
                                : root.formatLabel(camera.videoQuality)
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                const formats = root.shownFormats;
                                const next = formats[(formats.indexOf(camera.videoQuality) + 1) % formats.length];
                                if (root.timeLapseMode) root.wantedLapseQuality = next;
                                else if (root.slowMode) root.wantedSlowQuality = next;
                                else root.wantedQuality = next;
                            }
                        }
                    }
                    Rectangle {
                        anchors.right: parent.right
                        width: stabilizeLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        // slow motion runs unstabilised; time-lapse on or off
                        visible: camera.video && !root.longMode && !root.panoMode && root.canStabilize && !camera.videoQuality.startsWith("slow")
                        border.width: camera.stabilization ? 2 : 0
                        border.color: MobileTheme.accent
                        Text {
                            id: stabilizeLabel
                            anchors.centerIn: parent
                            text: root.timeLapseMode ? (camera.stabilization ? "Hyperlapse on" : "Hyperlapse off")
                                : !camera.stabilization ? "Stabilize off"
                                : camera.ultraSteady && root.canUltraSteady && !root.timeLapseMode ? "Ultra steady"
                                : "Stabilize on"
                            color: camera.stabilization ? MobileTheme.accent : "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            // off, on, then ultra steady where it is offered
                            onClicked: {
                                if (root.timeLapseMode) {
                                    root.wantedLapseSteady = !root.wantedLapseSteady;
                                } else if (!root.wantedStabilization) {
                                    root.wantedStabilization = true;
                                    root.wantedUltraSteady = false;
                                } else if (!root.wantedUltraSteady && root.canUltraSteady) {
                                    root.wantedUltraSteady = true;
                                } else {
                                    root.wantedStabilization = false;
                                    root.wantedUltraSteady = false;
                                }
                            }
                        }
                    }
                    // Time-lapse speed: tap for the next one.
                    Rectangle {
                        anchors.right: parent.right
                        width: speedLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: camera.video && root.timeLapseMode
                        Text {
                            id: speedLabel
                            anchors.centerIn: parent
                            text: camera.timeLapse + "×"
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                const speeds = root.lapseSpeeds;
                                root.wantedLapseSpeed = speeds[(speeds.indexOf(root.wantedLapseSpeed) + 1) % speeds.length];
                            }
                        }
                    }
                    // Night video: brighter, cleaner video in low light (30 fps).
                    Rectangle {
                        anchors.right: parent.right
                        width: nightLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: camera.video && !root.longMode && !root.panoMode && !root.dualMode && root.canNightVideo
                        border.width: camera.nightVideo ? 2 : 0
                        border.color: MobileTheme.accent
                        Text {
                            id: nightLabel
                            anchors.centerIn: parent
                            text: camera.nightVideo ? "Night on" : "Night off"
                            color: camera.nightVideo ? MobileTheme.accent : "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedNightVideo = !root.wantedNightVideo
                        }
                    }
                    // H.264 plays everywhere; HEVC takes about 60% of the space.
                    Rectangle {
                        anchors.right: parent.right
                        width: codecLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: camera.video && !root.longMode && !root.panoMode && camera.hevcAvailable
                        Text {
                            id: codecLabel
                            anchors.centerIn: parent
                            text: camera.videoCodec === "hevc" ? "HEVC" : "H.264"
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedCodec = camera.videoCodec === "hevc" ? "h264" : "hevc"
                        }
                    }
                    // Portrait: how wide the blur is, as an aperture.
                    Rectangle {
                        anchors.right: parent.right
                        width: apertureLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: !camera.video && root.portraitMode
                        border.width: 2
                        border.color: MobileTheme.accent
                        Text {
                            id: apertureLabel
                            anchors.centerIn: parent
                            text: root.apertures[root.wantedAperture].label
                            color: MobileTheme.accent
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedAperture = (root.wantedAperture + 1) % root.apertures.length
                        }
                    }
                    // ID photo: its size and background.
                    Rectangle {
                        anchors.right: parent.right
                        width: idSizeLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: !camera.video && root.idMode
                        Text {
                            id: idSizeLabel
                            anchors.centerIn: parent
                            text: root.idSizes[root.wantedIdSize].label
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedIdSize = (root.wantedIdSize + 1) % root.idSizes.length
                        }
                    }
                    Rectangle {
                        anchors.right: parent.right
                        width: idBackgroundLabel.implicitWidth + 50
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: !camera.video && root.idMode
                        Rectangle {
                            anchors.left: parent.left
                            anchors.leftMargin: 12
                            anchors.verticalCenter: parent.verticalCenter
                            width: 16
                            height: 16
                            radius: 8
                            color: root.idBackgrounds[root.wantedIdBackground].color
                            border.color: "white"
                            border.width: 1
                        }
                        Text {
                            id: idBackgroundLabel
                            anchors.right: parent.right
                            anchors.rightMargin: 14
                            anchors.verticalCenter: parent.verticalCenter
                            text: root.idBackgrounds[root.wantedIdBackground].label
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedIdBackground = (root.wantedIdBackground + 1) % root.idBackgrounds.length
                        }
                    }
                    // Tilt-shift: how wide the sharp band is.
                    Rectangle {
                        anchors.right: parent.right
                        width: tiltLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: !camera.video && root.tiltMode
                        Text {
                            id: tiltLabel
                            anchors.centerIn: parent
                            text: root.tiltWidths[root.wantedTiltWidth].label
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedTiltWidth = (root.wantedTiltWidth + 1) % root.tiltWidths.length
                        }
                    }
                    // XPan: its film, in colour or black and white.
                    Rectangle {
                        anchors.right: parent.right
                        width: xpanLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: !camera.video && root.xpanMode
                        Text {
                            id: xpanLabel
                            anchors.centerIn: parent
                            text: root.wantedXpanMono ? "Mono film" : "Colour film"
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedXpanMono = !root.wantedXpanMono
                        }
                    }
                    // Dual view: where the front camera goes.
                    Rectangle {
                        anchors.right: parent.right
                        width: dualLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: camera.video && root.dualMode
                        Text {
                            id: dualLabel
                            anchors.centerIn: parent
                            text: root.wantedDualLayout === "split" ? "Split" : "Picture in picture"
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedDualLayout = root.wantedDualLayout === "split" ? "pip" : "split"
                        }
                    }
                    // Long exposure: what to keep, and for how long.
                    Rectangle {
                        anchors.right: parent.right
                        width: blendLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: camera.video && root.longMode
                        Text {
                            id: blendLabel
                            anchors.centerIn: parent
                            text: root.wantedLongBlend === "lighten" ? "Light trails" : "Silky water"
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedLongBlend = root.wantedLongBlend === "lighten" ? "average" : "lighten"
                        }
                    }
                    Rectangle {
                        anchors.right: parent.right
                        width: secondsLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: camera.video && root.longMode
                        Text {
                            id: secondsLabel
                            anchors.centerIn: parent
                            text: root.wantedLongSeconds + " s"
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                const steps = root.longSeconds;
                                root.wantedLongSeconds = steps[(steps.indexOf(root.wantedLongSeconds) + 1) % steps.length];
                            }
                        }
                    }
                    Rectangle {
                        anchors.right: parent.right
                        width: filterLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: !camera.video && !root.docMode && !root.xpanMode && !root.tiltMode && !root.idMode
                        border.width: root.wantedFilter !== "Original" ? 2 : 0
                        border.color: MobileTheme.accent
                        Text {
                            id: filterLabel
                            anchors.centerIn: parent
                            text: root.wantedFilter === "Original" ? "Filter" : root.wantedFilter
                            color: root.wantedFilter !== "Original" ? MobileTheme.accent : "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                const i = root.filters.findIndex(f => f.name === root.wantedFilter);
                                root.wantedFilter = root.filters[(i + 1) % root.filters.length].name;
                            }
                        }
                    }
                    Rectangle {
                        anchors.right: parent.right
                        width: aspectLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: !camera.video && !root.xpanMode && !root.idMode
                        Text {
                            id: aspectLabel
                            anchors.centerIn: parent
                            text: root.wantedAspect
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                const names = Object.keys(root.aspects);
                                root.wantedAspect = names[(names.indexOf(root.wantedAspect) + 1) % names.length];
                            }
                        }
                    }
                    Rectangle {
                        anchors.right: parent.right
                        width: mirrorLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: (!camera.video && root.mirrored) || (camera.video && root.dualMode)
                        border.width: root.wantedMirror ? 2 : 0
                        border.color: MobileTheme.accent
                        Text {
                            id: mirrorLabel
                            anchors.centerIn: parent
                            text: root.wantedMirror ? "Mirror on" : "Mirror off"
                            color: root.wantedMirror ? MobileTheme.accent : "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedMirror = !root.wantedMirror
                        }
                    }
                    // The watermark under photos.
                    Rectangle {
                        anchors.right: parent.right
                        width: markLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: !camera.video && !root.docMode && !root.idMode
                        border.width: root.wantedWatermark ? 2 : 0
                        border.color: MobileTheme.accent
                        Text {
                            id: markLabel
                            anchors.centerIn: parent
                            text: root.wantedWatermark ? "Watermark on" : "Watermark off"
                            color: root.wantedWatermark ? MobileTheme.accent : "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedWatermark = !root.wantedWatermark
                        }
                    }
                    // 50 MP photos (at 1x; another zoom takes 12 MP ones)
                    Rectangle {
                        anchors.right: parent.right
                        width: hiResLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: root.hiResShown
                        border.width: root.hiResActive ? 2 : 0
                        border.color: MobileTheme.accent
                        Text {
                            id: hiResLabel
                            anchors.centerIn: parent
                            text: !root.wantedHiRes ? "50 MP off" : root.hiResActive ? "50 MP on" : "50 MP at 1×"
                            color: root.hiResActive ? MobileTheme.accent : "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedHiRes = !root.wantedHiRes
                        }
                    }
                    // Live photo: a moving moment with each photo.
                    Rectangle {
                        anchors.right: parent.right
                        width: liveLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: root.liveShown
                        border.width: root.wantedLive ? 2 : 0
                        border.color: MobileTheme.accent
                        Text {
                            id: liveLabel
                            anchors.centerIn: parent
                            text: root.wantedLive ? "Live on" : "Live off"
                            color: root.wantedLive ? MobileTheme.accent : "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedLive = !root.wantedLive
                        }
                    }
                    Rectangle {
                        anchors.right: parent.right
                        width: timerLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        border.width: root.wantedTimer > 0 ? 2 : 0
                        border.color: MobileTheme.accent
                        Text {
                            id: timerLabel
                            anchors.centerIn: parent
                            text: root.wantedTimer > 0 ? "Timer " + root.wantedTimer + "s" : "Timer off"
                            color: root.wantedTimer > 0 ? MobileTheme.accent : "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                const steps = root.timerSteps;
                                root.wantedTimer = steps[(steps.indexOf(root.wantedTimer) + 1) % steps.length];
                            }
                        }
                    }
                    Rectangle {
                        anchors.right: parent.right
                        width: gridLabel.implicitWidth + 28
                        height: 36
                        radius: 18
                        color: Qt.rgba(0, 0, 0, 0.45)
                        border.width: root.wantedGrid ? 2 : 0
                        border.color: MobileTheme.accent
                        Text {
                            id: gridLabel
                            anchors.centerIn: parent
                            text: root.wantedGrid ? "Grid on" : "Grid off"
                            color: root.wantedGrid ? MobileTheme.accent : "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 15
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.wantedGrid = !root.wantedGrid
                        }
                    }
                }

                // Panorama: which way to move, and how far it has got.
                Column {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 12
                    visible: root.panoMode && camera.recording
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: camera.panoramaDirection === 0 ? "Move the phone slowly to one side"
                            : camera.panoramaDirection > 0 ? "Keep moving \u2192" : "\u2190 Keep moving"
                        color: "white"
                        style: Text.Outline
                        styleColor: Qt.rgba(0, 0, 0, 0.5)
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 18
                    }
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: frame.width * 0.7
                        height: 6
                        radius: 3
                        color: Qt.rgba(1, 1, 1, 0.35)
                        Rectangle {
                            width: parent.width * camera.panoramaProgress
                            height: parent.height
                            radius: 3
                            color: MobileTheme.accent
                        }
                    }
                }

                // Time recorded, while recording.
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: parent.top
                    anchors.topMargin: 16
                    width: elapsed.implicitWidth + 36
                    height: 32
                    radius: 16
                    color: Qt.rgba(0, 0, 0, 0.45)
                    visible: camera.recording
                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        x: 12
                        width: 8
                        height: 8
                        radius: 4
                        color: "#e53935"
                    }
                    Text {
                        id: elapsed
                        anchors.verticalCenter: parent.verticalCenter
                        x: 26
                        // time-lapse: and how long the clip plays
                        text: root.clock(root.recorded)
                            + (camera.timeLapse ? " → " + root.clock(Math.floor(root.recorded / camera.timeLapse)) : "")
                        color: "white"
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 15
                    }
                }

                Text {
                    anchors.centerIn: parent
                    width: parent.width - 48
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    visible: camera.state === "starting" || camera.state === "error"
                    text: camera.state === "error" ? camera.error : "Starting the camera"
                    color: MobileTheme.foreground
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 16
                }
            }

            Item {
                id: controls
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 180

                // The most recent photo; tap to look at it.
                Rectangle {
                    id: thumb
                    width: 60
                    height: 60
                    radius: MobileTheme.radius(12)
                    anchors.verticalCenter: shutter.verticalCenter
                    anchors.left: parent.left
                    anchors.leftMargin: 40
                    color: MobileTheme.surface
                    border.width: 2
                    border.color: MobileTheme.accent
                    clip: true
                    // While photos are processed, the viewfinder's picture at
                    // the shutter, as stock's shows it at once
                    readonly property bool processing: camera.pending > 0 && !camera.video
                        && camera.quickThumbnail.length > 0
                    visible: (root.latest.length > 0 || processing) && !root.captureFor
                    Image {
                        autoTransform: true
                        anchors.fill: parent
                        anchors.margins: 2
                        source: thumb.processing ? camera.quickThumbnail
                            : !root.latest.length ? ""
                            : root.isVideo(root.latest) ? root.poster(root.latest) + "?" + root.posterVersion
                            : "file://" + root.latest
                        sourceSize: Qt.size(128, 128)
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                        cache: false
                    }
                    // ...with a turning arc until it is saved
                    Canvas {
                        id: processingArc
                        anchors.fill: parent
                        visible: thumb.processing
                        property real turn: 0
                        onTurnChanged: requestPaint()
                        onPaint: {
                            const ctx = getContext("2d");
                            ctx.reset();
                            ctx.lineWidth = 3;
                            ctx.strokeStyle = MobileTheme.accent;
                            ctx.beginPath();
                            ctx.arc(width / 2, height / 2, width / 2 - 6, turn, turn + Math.PI * 1.2);
                            ctx.stroke();
                        }
                        NumberAnimation on turn {
                            running: processingArc.visible
                            from: 0; to: Math.PI * 2; duration: 900; loops: Animation.Infinite
                        }
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: root.isVideo(root.latest)
                        text: "\u25B6"
                        color: "white"
                        style: Text.Outline
                        styleColor: Qt.rgba(0, 0, 0, 0.5)
                        font.pixelSize: 22
                    }
                    // photos lists the newest first.
                    TapHandler { onTapped: root.viewing = 0 }
                }

                // Available capture modes, above the shutter: centred, or
                // swiped along when they are wider than the screen.
                Flickable {
                    id: modeStrip
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: shutter.top
                    anchors.bottomMargin: 14
                    height: modeRow.height
                    contentWidth: Math.max(width, modeRow.width + 48)
                    flickableDirection: Flickable.HorizontalFlick
                    boundsBehavior: Flickable.StopAtBounds
                    clip: true
                    visible: (camera.canRecord || camera.photoModes.length > 1) && !camera.recording && !root.captureFor
                    Row {
                        id: modeRow
                        x: Math.max(24, (modeStrip.width - width) / 2)
                        spacing: 28
                        Repeater {
                            model: {
                                const modes = [{ label: "Photo", video: false, photoMode: "common" }];
                                if (camera.photoModes.includes("night"))
                                    modes.push({ label: "Night", video: false, photoMode: "night" });
                                if (pro.available)
                                    modes.push({ label: "Pro", video: false, photoMode: "common", pro: true });
                                if (root.portraitPython)
                                    modes.push({ label: "Portrait", video: false, photoMode: "common", portrait: true });
                                if (root.portraitPython)
                                    modes.push({ label: "ID photo", video: false, photoMode: "common", id: true });
                                modes.push({ label: "Scan", video: false, photoMode: "common", doc: true });
                                if (root.canReadText)
                                    modes.push({ label: "Text", video: false, photoMode: "common", text: true });
                                modes.push({ label: "XPan", video: false, photoMode: "common", xpan: true });
                                modes.push({ label: "Tilt-shift", video: false, photoMode: "common", tilt: true });
                                if (camera.canRecord) {
                                    modes.push({ label: "Video", video: true, photoMode: "common", lapse: false });
                                    // stock's Movie mode: video with Pro's controls
                                    if (pro.available)
                                        modes.push({ label: "Movie", video: true, photoMode: "common", lapse: false, pro: true });
                                    if (root.slowFormats.length > 0)
                                        modes.push({ label: "Slo-mo", video: true, photoMode: "common", lapse: false, slow: true });
                                    modes.push({ label: "Time-lapse", video: true, photoMode: "common", lapse: true });
                                    modes.push({ label: "Long exposure", video: true, photoMode: "common", lapse: false, long: true });
                                    modes.push({ label: "Panorama", video: true, photoMode: "common", lapse: false, pano: true });
                                    if (root.canDual)
                                        modes.push({ label: "Dual view", video: true, photoMode: "common", lapse: false, dual: true });
                                }
                                return modes;
                            }
                            Text {
                                required property var modelData
                                readonly property bool current: camera.video === modelData.video
                                    && root.proMode === (modelData.pro === true)
                                    && root.docMode === (modelData.doc === true)
                                    && root.textMode === (modelData.text === true)
                                    && root.portraitMode === (modelData.portrait === true)
                                    && root.xpanMode === (modelData.xpan === true)
                                    && root.tiltMode === (modelData.tilt === true)
                                    && root.idMode === (modelData.id === true)
                                    && (modelData.video ? root.timeLapseMode === modelData.lapse
                                                          && root.slowMode === (modelData.slow === true)
                                                          && root.longMode === (modelData.long === true)
                                                          && root.panoMode === (modelData.pano === true)
                                                          && root.dualMode === (modelData.dual === true)
                                                        : camera.photoMode === modelData.photoMode)
                                text: modelData.label
                                color: current ? MobileTheme.accent : MobileTheme.secondary
                                font.family: MobileTheme.fontFamily
                                font.pixelSize: 15
                                font.bold: current
                                TapHandler {
                                    enabled: camera.state === "preview" && camera.pending === 0 && root.countdown === 0
                                    onTapped: {
                                        if (camera.video !== parent.modelData.video
                                            || (!parent.modelData.video && camera.photoMode !== parent.modelData.photoMode))
                                            root.blurSwitch();
                                        root.timeLapseMode = parent.modelData.lapse === true;
                                        root.slowMode = parent.modelData.slow === true;
                                        root.longMode = parent.modelData.long === true;
                                        root.panoMode = parent.modelData.pano === true;
                                        root.dualMode = parent.modelData.dual === true;
                                        // Dual view starts from the back camera, the front beside it
                                        if (root.dualMode && camera.cameraIndex !== root.backIndex)
                                            camera.cameraIndex = root.backIndex;
                                        root.proMode = parent.modelData.pro === true;
                                        root.docMode = parent.modelData.doc === true;
                                        root.textMode = parent.modelData.text === true;
                                        root.portraitMode = parent.modelData.portrait === true;
                                        root.xpanMode = parent.modelData.xpan === true;
                                        root.tiltMode = parent.modelData.tilt === true;
                                        root.idMode = parent.modelData.id === true;
                                        camera.video = parent.modelData.video;
                                        if (!parent.modelData.video)
                                            camera.photoMode = parent.modelData.photoMode;
                                    }
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    id: shutter
                    readonly property bool ready: camera.state === "preview"
                        && (camera.video || camera.pending < 2)
                    anchors.centerIn: parent
                    width: 84
                    height: 84
                    radius: 42
                    color: "transparent"
                    border.width: 4
                    border.color: MobileTheme.accent
                    opacity: ready ? 1 : 0.5
                    // White for a photo, red to record, a red square to stop.
                    Rectangle {
                        anchors.centerIn: parent
                        width: camera.recording ? 34 : press.pressed ? 60 : 68
                        height: width
                        radius: camera.recording ? 6 : width / 2
                        color: camera.video && !root.longMode && !root.panoMode ? "#e53935"
                            : press.pressed ? MobileTheme.accent : MobileTheme.foreground
                        Behavior on width { NumberAnimation { duration: 80 } }
                    }
                    TapHandler {
                        id: press
                        enabled: shutter.ready
                        onTapped: root.pressShutter()
                    }
                }

                // A photo while recording, where the camera takes one.
                Rectangle {
                    id: snapshotButton
                    anchors.verticalCenter: shutter.verticalCenter
                    anchors.left: shutter.right
                    anchors.leftMargin: 40
                    width: 56
                    height: 56
                    radius: 28
                    color: Qt.rgba(0, 0, 0, 0.45)
                    border.width: 3
                    border.color: "white"
                    visible: camera.recording && !camera.videoQuality.startsWith("slow") && !root.longMode && !root.panoMode
                        && (camera.cameras[camera.cameraIndex] || {}).videoSnapshot === true
                    Rectangle {
                        anchors.centerIn: parent
                        width: snapshotPress.pressed ? 30 : 36
                        height: width
                        radius: width / 2
                        color: snapshotPress.pressed ? MobileTheme.accent : "white"
                    }
                    TapHandler {
                        id: snapshotPress
                        enabled: camera.pending < 2
                        onTapped: {
                            flashAnim.restart();
                            camera.capture();
                        }
                    }
                }

                // Front and back, as stock's button beside the shutter (its
                // place while recording is the photo button's).
                Rectangle {
                    anchors.verticalCenter: shutter.verticalCenter
                    anchors.left: shutter.right
                    anchors.leftMargin: 40
                    width: 56
                    height: 56
                    radius: 28
                    color: flipPress.pressed ? MobileTheme.accent : Qt.rgba(0, 0, 0, 0.45)
                    visible: root.otherSide >= 0 && !camera.recording && !root.dualMode
                    opacity: root.flipping ? 0.5 : 1
                    Text {
                        anchors.centerIn: parent
                        text: "\u{F0105}"
                        color: "white"
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 26
                        rotation: root.flipping ? 180 : 0
                        Behavior on rotation { NumberAnimation { duration: 400; easing.type: Easing.InOutQuad } }
                    }
                    TapHandler {
                        id: flipPress
                        enabled: !root.flipping && camera.state !== "capturing"
                        onTapped: root.flipCamera(root.otherSide)
                    }
                }

                Text {
                    id: status
                    function show(message) { text = message; hide.restart(); }
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: shutter.bottom
                    anchors.topMargin: 16
                    text: camera.state === "capturing" ? "Taking the photo"
                        : camera.pending > 0 ? "Processing" : ""
                    color: MobileTheme.secondary
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 14
                    Timer { id: hide; interval: 3000; onTriggered: status.text = Qt.binding(() => camera.state === "capturing" ? "Taking the photo" : camera.pending > 0 ? "Processing" : "") }
                }
            }
        }

        // Photos full screen, newest first; swipe between them. The camera
        // keeps running underneath, so going back is instant.
        Rectangle {
            id: viewer
            anchors.fill: parent
            color: MobileTheme.background
            visible: root.viewing >= 0
            onVisibleChanged: {
                deleteButton.asking = false;
                if (visible) gallery.positionViewAtIndex(root.viewing, ListView.Beginning);
            }
            ListView {
                id: gallery
                anchors.fill: parent
                orientation: ListView.Horizontal
                snapMode: ListView.SnapOneItem
                highlightRangeMode: ListView.StrictlyEnforceRange
                boundsBehavior: Flickable.StopAtBounds
                cacheBuffer: width
                model: photos
                delegate: Item {
                    id: page
                    required property url fileUrl
                    required property string filePath
                    readonly property bool video: root.isVideo(filePath)
                    // A live photo's moment plays over it (its LIVE button)
                    readonly property bool motion: root.isMotion(filePath)
                    property bool livePlaying: false
                    ListView.onIsCurrentItemChanged: livePlaying = false
                    readonly property Item scrubber: playback.item ? playback.item.scrubber : null
                    // The video in view plays here; tapping it plays or pauses.
                    function toggle() {
                        // A live photo: its moment
                        if (motion && !playback.item) {
                            livePlaying = true;
                            return;
                        }
                        if (!playback.item) return;
                        if (playback.item.player.playing) playback.item.player.pause();
                        else playback.item.player.play();
                    }
                    width: gallery.width
                    height: gallery.height
                    Image {
                        autoTransform: true
                        anchors.fill: parent
                        source: page.video ? root.poster(page.filePath) + "?" + root.posterVersion : page.fileUrl
                        visible: !playback.item || !playback.item.shown
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        cache: false
                        sourceSize: Qt.size(ui.width * 2, ui.height * 2)
                    }
                    Loader {
                        id: playback
                        anchors.fill: parent
                        active: (page.video || (page.motion && page.livePlaying)) && page.ListView.isCurrentItem
                                && root.viewing >= 0
                        sourceComponent: Item {
                            id: clip
                            readonly property alias player: player
                            readonly property Item scrubber: scrub
                            // The first picture is up (until then the poster).
                            property bool shown: false
                            VideoPlayer {
                                id: player
                                source: page.motion ? camera.motionClip(page.filePath) : page.filePath
                                onFrameReady: clip.shown = true
                                Component.onCompleted: if (page.motion) play()
                                // A live photo's moment once, then the photo again
                                onPlayingChanged: if (page.motion && !playing && position > 0) page.livePlaying = false
                            }
                            Viewfinder {
                                anchors.centerIn: parent
                                width: player.rotation % 180 ? parent.height : parent.width
                                height: player.rotation % 180 ? parent.width : parent.height
                                rotation: player.rotation
                                player: player
                            }
                            Text {
                                anchors.centerIn: parent
                                visible: player.error.length > 0
                                width: parent.width - 48
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.WordWrap
                                text: player.error
                                color: MobileTheme.foreground
                                font.family: MobileTheme.fontFamily
                                font.pixelSize: 16
                            }
                            // Where it is: drag to move through it.
                            Item {
                                id: scrub
                                anchors { left: parent.left; right: parent.right; bottom: parent.bottom
                                          leftMargin: 24; rightMargin: 24; bottomMargin: 96 }
                                height: 44
                                visible: player.duration > 0
                                readonly property real at: player.duration > 0 ? player.position / player.duration : 0
                                Text {
                                    anchors { left: parent.left; top: parent.top }
                                    text: root.clock(Math.floor(player.position))
                                    color: "white"
                                    font.family: MobileTheme.fontFamily
                                    font.pixelSize: 13
                                }
                                Text {
                                    anchors { right: parent.right; top: parent.top }
                                    text: root.clock(Math.round(player.duration))
                                    color: "white"
                                    font.family: MobileTheme.fontFamily
                                    font.pixelSize: 13
                                }
                                Rectangle {
                                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom; bottomMargin: 10 }
                                    height: 4
                                    radius: 2
                                    color: Qt.rgba(1, 1, 1, 0.4)
                                    Rectangle {
                                        width: parent.width * scrub.at
                                        height: parent.height
                                        radius: 2
                                        color: MobileTheme.accent
                                    }
                                    Rectangle {
                                        x: parent.width * scrub.at - width / 2
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 18
                                        height: 18
                                        radius: 9
                                        color: MobileTheme.accent
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    preventStealing: true
                                    function to(x) { return Math.max(0, Math.min(1, x / width)) * player.duration; }
                                    onPressed: mouse => player.seek(to(mouse.x), false)
                                    onPositionChanged: mouse => player.seek(to(mouse.x), false)
                                    onReleased: mouse => player.seek(to(mouse.x), true)
                                }
                            }
                        }
                    }
                    // LIVE, on a live photo: plays its moment.
                    Rectangle {
                        anchors { left: parent.left; top: parent.top; leftMargin: 20; topMargin: 72 }
                        width: liveText.implicitWidth + 24
                        height: 32
                        radius: 16
                        visible: page.motion
                        color: page.livePlaying ? MobileTheme.accent : Qt.rgba(0, 0, 0, 0.5)
                        Text {
                            id: liveText
                            anchors.centerIn: parent
                            text: "\u25C9 LIVE"
                            color: "white"
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 14
                            font.bold: true
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: page.livePlaying = !page.livePlaying
                        }
                    }
                    // Play, over a video not playing.
                    Rectangle {
                        anchors.centerIn: parent
                        width: 76
                        height: 76
                        radius: 38
                        color: Qt.rgba(0, 0, 0, 0.45)
                        visible: page.video && !(playback.item && playback.item.player.playing)
                        Text {
                            anchors.centerIn: parent
                            anchors.horizontalCenterOffset: 3
                            text: "\u25B6"
                            color: "white"
                            font.pixelSize: 32
                        }
                    }
                }
            }
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 32
                width: count.implicitWidth + 28
                height: 32
                radius: MobileTheme.radius(16)
                color: MobileTheme.surface
                border.width: 1
                border.color: MobileTheme.muted
                Text {
                    id: count
                    anchors.centerIn: parent
                    text: (gallery.currentIndex + 1) + " / " + photos.count
                    color: MobileTheme.secondary
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 14
                }
            }
            // The photo in view, through the share sheet.
            Rectangle {
                id: shareButton
                visible: !root.secure
                anchors { right: parent.right; bottom: parent.bottom; rightMargin: 24; bottomMargin: 24 }
                width: 52
                height: 52
                radius: 26
                color: shareTap.pressed ? MobileTheme.selection : MobileTheme.surface
                border.width: 1
                border.color: MobileTheme.muted
                Text {
                    anchors.centerIn: parent
                    text: "\u{F0497}"
                    color: MobileTheme.foreground
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 24
                }
                TapHandler {
                    id: shareTap
                    onTapped: Quickshell.execDetached([root.bin("omarchy-mobile-share"), "--file",
                                                       String(photos.get(gallery.currentIndex, "filePath"))])
                }
            }
            // Into the trash, after a second tap to make sure.
            Rectangle {
                id: deleteButton
                property bool asking: false
                anchors { left: parent.left; bottom: parent.bottom; leftMargin: 24; bottomMargin: 24 }
                width: asking ? deleteLabel.implicitWidth + 32 : 52
                height: 52
                radius: 26
                color: asking ? "#c62828" : deleteTap.pressed ? MobileTheme.selection : MobileTheme.surface
                border.width: asking ? 0 : 1
                border.color: MobileTheme.muted
                Text {
                    id: deleteLabel
                    anchors.centerIn: parent
                    text: deleteButton.asking ? "Delete" : "\u{F0A7A}"
                    color: deleteButton.asking ? "white" : MobileTheme.foreground
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: deleteButton.asking ? 16 : 24
                }
                Timer { id: deleteAsk; interval: 3000; onTriggered: deleteButton.asking = false }
                TapHandler {
                    id: deleteTap
                    onTapped: {
                        if (!deleteButton.asking) {
                            deleteButton.asking = true;
                            deleteAsk.restart();
                            return;
                        }
                        deleteButton.asking = false;
                        root.trash(String(photos.get(gallery.currentIndex, "filePath")));
                        // The last one gone: back to the camera.
                        if (photos.count <= 1) root.viewing = -1;
                    }
                }
            }
            // A tap elsewhere plays or pauses a video, else closes the photo
            // (the buttons' taps reach this handler too).
            TapHandler {
                onTapped: point => {
                    const page = gallery.currentItem;
                    for (const button of [shareButton, deleteButton, page ? page.scrubber : null])
                        if (button && button.contains(button.mapFromItem(viewer, point.position))) return;
                    if (page && page.video) page.toggle();
                    else root.viewing = -1;
                }
            }
        }

        // A document scan's page: its corners (dragged where they belong),
        // the look, and the page saved cut out square-on.
        Rectangle {
            id: scanReview
            anchors.fill: parent
            visible: root.scanPath !== ""
            color: "black"
            TapHandler {}
            Image {
                id: scanImage
                autoTransform: true
                anchors { left: parent.left; right: parent.right; top: parent.top; bottom: scanBar.top
                          margins: 24 }
                source: root.scanPath ? "file://" + root.scanPath : ""
                sourceSize: Qt.size(1440, 1920)
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                cache: false
                // the picture's place in the item
                readonly property real pictureLeft: (width - paintedWidth) / 2
                readonly property real pictureTop: (height - paintedHeight) / 2
                function at(i) {
                    return Qt.point(pictureLeft + root.scanCorners[2 * i] * paintedWidth,
                                    pictureTop + root.scanCorners[2 * i + 1] * paintedHeight);
                }
            }
            Canvas {
                id: scanOutline
                anchors.fill: scanImage
                visible: scanImage.status === Image.Ready
                onPaint: {
                    const ctx = getContext("2d");
                    ctx.reset();
                    ctx.strokeStyle = MobileTheme.accent;
                    ctx.lineWidth = 3;
                    ctx.fillStyle = Qt.rgba(1, 1, 1, 0.12);
                    ctx.beginPath();
                    for (let i = 0; i < 4; i++) {
                        const p = scanImage.at(i);
                        if (i === 0) ctx.moveTo(p.x, p.y);
                        else ctx.lineTo(p.x, p.y);
                    }
                    ctx.closePath();
                    ctx.fill();
                    ctx.stroke();
                }
                Connections {
                    target: root
                    function onScanCornersChanged() { scanOutline.requestPaint(); }
                }
                Connections {
                    target: scanImage
                    function onPaintedWidthChanged() { scanOutline.requestPaint(); }
                    function onStatusChanged() { scanOutline.requestPaint(); }
                }
            }
            Repeater {
                model: 4
                Rectangle {
                    required property int index
                    readonly property point spot: scanImage.at(index)
                    x: scanImage.x + spot.x - width / 2
                    y: scanImage.y + spot.y - height / 2
                    width: 40
                    height: 40
                    radius: 20
                    color: Qt.rgba(0, 0, 0, 0.35)
                    border.width: 3
                    border.color: MobileTheme.accent
                    visible: scanImage.status === Image.Ready
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -12
                        preventStealing: true
                        onPositionChanged: mouse => {
                            const p = mapToItem(scanImage, mouse.x, mouse.y);
                            const corners = root.scanCorners.slice();
                            corners[2 * parent.index] = Math.max(0, Math.min(1, (p.x - scanImage.pictureLeft) / scanImage.paintedWidth));
                            corners[2 * parent.index + 1] = Math.max(0, Math.min(1, (p.y - scanImage.pictureTop) / scanImage.paintedHeight));
                            root.scanCorners = corners;
                        }
                    }
                }
            }
            Column {
                id: scanBar
                anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 40 }
                spacing: 16
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 10
                    Repeater {
                        model: [{ key: "enhanced", label: "Enhanced" }, { key: "grey", label: "Grey" },
                                { key: "original", label: "Original" }]
                        Rectangle {
                            required property var modelData
                            readonly property bool chosen: root.scanStyle === modelData.key
                            width: styleLabel.implicitWidth + 28
                            height: 36
                            radius: 18
                            color: MobileTheme.surface
                            border.width: chosen ? 2 : 1
                            border.color: chosen ? MobileTheme.accent : MobileTheme.muted
                            Text {
                                id: styleLabel
                                anchors.centerIn: parent
                                text: parent.modelData.label
                                color: parent.chosen ? MobileTheme.accent : MobileTheme.foreground
                                font.family: MobileTheme.fontFamily
                                font.pixelSize: 15
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: root.scanStyle = parent.modelData.key
                            }
                        }
                    }
                }
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 16
                    TouchButton { width: 170; label: "Retake"; onClicked: root.cancelScan() }
                    TouchButton {
                        width: 170
                        label: scanner.busy ? "Saving…" : "Save scan"
                        selected: true
                        enabled: !scanner.busy
                        onClicked: scanner.scan(root.scanPath, root.scanCorners, root.scanStyle)
                    }
                }
            }
        }

        // Text mode's result: the words read from the viewfinder, to select
        // or copy (stock's Text keeps no photo either).
        Rectangle {
            anchors.fill: parent
            visible: root.textShown
            color: "#e6000000"
            TapHandler {}
            Text {
                id: textTitle
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 32; topMargin: 96 }
                text: textReader.running ? "Reading…" : root.textResult ? "Text" : "No text found"
                color: "white"
                font.family: MobileTheme.fontFamily
                font.pixelSize: 22
                font.bold: true
            }
            Flickable {
                anchors { left: parent.left; right: parent.right; top: textTitle.bottom; bottom: textBar.top
                          leftMargin: 32; rightMargin: 32; topMargin: 16; bottomMargin: 24 }
                contentHeight: textBody.paintedHeight
                clip: true
                TextEdit {
                    id: textBody
                    width: parent.width
                    text: root.textResult
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    color: "white"
                    selectionColor: MobileTheme.accent
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 18
                }
            }
            Row {
                id: textBar
                anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 48 }
                spacing: 16
                TouchButton { width: 170; label: "Close"; onClicked: root.textShown = false }
                TouchButton {
                    width: 170
                    label: textBody.selectedText ? "Copy selection" : "Copy all"
                    selected: true
                    enabled: !textReader.running && root.textResult !== ""
                    onClicked: {
                        Quickshell.execDetached(["wl-copy", "--", textBody.selectedText || root.textResult]);
                        status.show("Copied");
                    }
                }
            }
        }

        // The shot for the app that asked (capture mode): Retake or Use photo.
        Rectangle {
            anchors.fill: parent
            visible: root.reviewing !== ""
            color: "black"
            Image {
                autoTransform: true
                anchors { left: parent.left; right: parent.right; top: parent.top; bottom: reviewBar.top }
                source: root.reviewing ? "file://" + root.reviewing : ""
                sourceSize: Qt.size(1440, 1920)
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                cache: false
            }
            TapHandler {}
            Row {
                id: reviewBar
                anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 48 }
                spacing: 16
                TouchButton { width: 170; label: "Retake"; onClicked: root.reviewing = "" }
                TouchButton {
                    width: 170
                    label: handOver.running ? "Saving…" : "Use photo"
                    selected: true
                    enabled: !handOver.running
                    onClicked: handOver.running = true
                }
            }
            Process {
                id: handOver
                command: ["cp", "--", root.reviewing, root.captureFor]
                onExited: code => { if (code === 0) AppExit.quit(); else status.show("The photo could not be handed over"); }
            }
        }
        // Secure: no back gesture above the lock screen, so a button closes
        // a photo, then the camera.
        Rectangle {
            visible: root.secure
            z: 102
            anchors { left: parent.left; top: parent.top; leftMargin: 16; topMargin: 48 }
            width: 48
            height: 48
            radius: 24
            color: secureClose.pressed ? MobileTheme.selection : Qt.rgba(0, 0, 0, 0.5)
            Text {
                anchors.centerIn: parent
                text: root.viewing >= 0 ? "\u{F0141}" : "\u{F0156}"
                color: "white"
                font.family: MobileTheme.fontFamily
                font.pixelSize: 24
            }
            TapHandler {
                id: secureClose
                onTapped: {
                    if (root.reviewing) root.reviewing = "";
                    else if (root.viewing >= 0) root.viewing = -1;
                    else if (!root.saving) root.secureQuit();
                }
            }
        }
        }
    }
}
