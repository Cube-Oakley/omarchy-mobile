import QtQuick
import QtQuick.Window
import Quickshell
import Quickshell.Io
import Quickshell.Services.Mpris
import Quickshell.Services.UPower
import Quickshell.Services.Pipewire
import ".."
import "owl.mjs" as Owl
import "OwlShared.js" as OwlShared
import "OwlHttpCache.js" as OwlHttpCache

// One running OWL widget, face or app: its .owl file compiled by owl.mjs,
// the instance that runs it, and everything it asks of the phone. Sources
// run only while `active` (the tile's page on a lit screen, its screen open,
// the face in view, the app in front); one timer wakes for the next thing
// due, and nothing polls in between. The renderer (OwlView) shows `tree`
// and `screenTree` and sends taps back here.
Item {
    id: runtime
    visible: false

    // The .owl file, and the home screen (or an app's window) that gives it
    // the phone's data: open(id), searchWanted(), notifications,
    // notificationTimes, notificationAction(command, key), nextAlarm,
    // refreshAlarm() and recent, each where it has them.
    property string file: ""
    property var home: null
    // The shell's MobileStatus (battery, volume, modes, the controls); null
    // in an app's own window, where UPower, PipeWire and the controls helper
    // stand in (MobileStatus there would start the shell's probes again).
    property var status: null
    property bool active: false
    property bool screenOpen: false
    // A face in view or an app: the whole screen is the widget's, so its
    // triggers may play sounds and open things, as from a screen.
    property bool fullView: false
    // The tile in omalauncher's terms: 6 cells across, dp.
    property int cols: 3
    property int rows: 3
    property real tileWidth: 0
    property real tileHeight: 0
    property real screenWidth: 0
    property real screenHeight: 0
    // What the navigation bar (or the keyboard) covers of a face or an edge
    // app's bottom, in dp.
    property real screenInset: 0
    property real corners: 1
    // A panel's query (owl 11): the prompt bar's text, as typed.
    property string query: ""
    // owl-check's copy (apps/owl/check.qml): it runs and draws, but writes
    // neither persisted values nor the error log, which home's keeps.
    property bool preview: false

    readonly property string fileName: file.slice(file.lastIndexOf("/") + 1)
    readonly property string homeDir: Quickshell.env("HOME")
    // omalauncher's folder: errors go where its tools look for them, and
    // persisted values beside them.
    readonly property string widgetDir: (Quickshell.env("XDG_CONFIG_HOME") || homeDir + "/.config") + "/omalauncher/widgets"
    readonly property string statePath: widgetDir + "/.state/" + fileName + ".json"
    readonly property string errorPath: widgetDir + "/.errors/" + fileName + ".txt"

    property var program: null
    property var inst: null
    // The last instance that compiled, kept through a broken edit so a
    // fixed file takes its values back.
    property var lastGood: null
    // A compile error, as omalauncher formats it; empty when it runs.
    property string error: ""
    property var tree: null
    property var screenTree: null
    // Packages its `requires` names that aren't installed: it doesn't run
    // until they are (OwlNeeds offers to install them).
    property var missing: []
    readonly property bool live: active && inst !== null && missing.length === 0
    // Animated: reads `time` outside a Shader's code (a Shader can't run
    // here, so its time needs no frames).
    property bool readsTime: false
    readonly property bool animating: live && readsTime
    signal frame()
    signal screenWanted(bool open)

    // owl-send finds it by its file's name, which may come after it starts.
    property string registeredAs: ""
    function registerName() {
        if (registeredAs === fileName) return;
        if (registeredAs) OwlShared.unregister(registeredAs, runtime);
        registeredAs = fileName;
        if (fileName) OwlShared.register(fileName, runtime);
    }
    onFileNameChanged: registerName()

    // ---- compiling ----

    Component.onCompleted: {
        registerName();
        // fmtTime, fmtNum and parseTime in the phone's language (QML has no Intl).
        const loc = lang => Qt.locale(String(lang || "").replace("-", "_"));
        const fmt = style => style === "full" ? Locale.LongFormat : style === "short" ? Locale.ShortFormat : Locale.NarrowFormat;
        Owl.configure({
            language: Qt.locale().name.replace("_", "-"),
            names: {
                month: (m, style, standalone, lang) => standalone ? loc(lang).standaloneMonthName(m - 1, fmt(style)) : loc(lang).monthName(m - 1, fmt(style)),
                day: (d, style, standalone, lang) => standalone ? loc(lang).standaloneDayName(d % 7, fmt(style)) : loc(lang).dayName(d % 7, fmt(style)),
                ampm: (pm, lang) => pm ? loc(lang).pmText : loc(lang).amText
            },
            numberSymbols: lang => ({ decimal: loc(lang).decimalPoint, group: loc(lang).groupSeparator, zero: loc(lang).zeroDigit })
        });
    }
    Component.onDestruction: {
        if (registeredAs) OwlShared.unregister(registeredAs, runtime);
        if (inst) inst.stop();
        flushSave();
        stopRunners();
    }

    FileView {
        id: source
        path: runtime.file
        printErrors: false
        // A saved edit applies at once, keeping the widget's values.
        watchChanges: true
        onFileChanged: reload()
        onLoaded: runtime.compileText(text())
        onLoadFailed: runtime.compileFailed("can't read " + runtime.file)
    }

    function compileFailed(message) {
        error = message;
        writeErrors();
        console.warn("OWL_COMPILE " + fileName + ": " + message.split("\n")[0]);
        if (inst) {
            lastGood = inst;
            inst.stop();
            inst = null;
        }
        stopRunners();
        tree = null;
        screenTree = null;
    }

    function compileText(text) {
        const r = Owl.compile(text, fileName);
        if (!r.ok) { compileFailed(r.errors[0].formatted); return; }
        error = "";
        errorLines = r.warnings.map(w => "warning: " + w);
        writeErrors();
        const old = inst || lastGood;
        let next;
        try { next = Owl.createInstance(r.program, makeHost()); }
        catch (e) { compileFailed(String(e)); return; }
        if (old) next.adopt(old);
        if (inst) inst.stop();
        stopRunners();
        lastGood = null;
        program = r.program;
        checkRequires();
        readsTime = r.program.animated && timeOutsideShaders(text);
        // This file's sources first: setting inst can make it live at once.
        sourceList = next.sources();
        inst = next;
        applyEnv();
        next.start();
        syncRunners();
        if (live) {
            pushAndroid("");
            wake();
        }
        renderNow();
    }

    // `time` read anywhere but inside strings (a Shader's code is one).
    function timeOutsideShaders(text) {
        const bare = text.replace(/"""[\s\S]*?"""/g, "").replace(/"(?:[^"\\\n]|\\.)*"/g, "").replace(/'[^'\n]*'/g, "")
                         .replace(/\/\/[^\n]*/g, "");
        return /\btime\b/.test(bare);
    }

    // ---- the host side of owl.mjs ----

    function makeHost() {
        return {
            color: name => runtime.colorFor(name),
            action: (name, args, callback, info) => runtime.act(name, args, callback, info),
            load: () => runtime.loadState(),
            save: text => runtime.saveState(text),
            error: message => runtime.report(message),
            changed: () => runtime.changed(),
            sourcesChanged: list => runtime.sourcesChanged(list)
        };
    }

    // The theme by omalauncher's names, the shell's own colors where a
    // theme leaves one out.
    readonly property var themeFallback: ({
        accent: String(MobileTheme.accent), foreground: String(MobileTheme.secondary), background: String(MobileTheme.background),
        muted: "#565f89", surface: String(MobileTheme.surface), border: String(MobileTheme.muted)
    })
    function colorFor(name) {
        return OwlShared.owlColor(OwlShared.themeMap(MobileTheme.state.colors), name, themeFallback);
    }
    readonly property var viewColors: {
        const map = OwlShared.themeMap(MobileTheme.state.colors);
        const out = {};
        ["foreground", "muted", "accent", "surface", "border", "background"].forEach(n => out[n] = OwlShared.owlColor(map, n, themeFallback));
        return out;
    }
    // A new theme shows at once.
    onViewColorsChanged: scheduleRender()

    function applyEnv() {
        if (!inst) return;
        inst.setEnv("cols", cols);
        inst.setEnv("rows", rows);
        inst.setEnv("tileWidth", tileWidth > 0 ? tileWidth : null);
        inst.setEnv("tileHeight", tileHeight > 0 ? tileHeight : null);
        inst.setEnv("screenWidth", screenWidth > 0 ? screenWidth : null);
        inst.setEnv("screenHeight", screenHeight > 0 ? screenHeight : null);
        inst.setEnv("screenInset", screenInset);
        inst.setEnv("corners", corners);
        inst.setEnv("query", query);
        inst.setEnv("foreground", screenOpen || fullView);
        inst.setEnv("active", live);
    }
    onColsChanged: if (inst) inst.setEnv("cols", cols)
    onRowsChanged: if (inst) inst.setEnv("rows", rows)
    onTileWidthChanged: if (inst && tileWidth > 0) inst.setEnv("tileWidth", tileWidth)
    onTileHeightChanged: if (inst && tileHeight > 0) inst.setEnv("tileHeight", tileHeight)
    onScreenWidthChanged: if (inst && screenWidth > 0) inst.setEnv("screenWidth", screenWidth)
    onScreenHeightChanged: if (inst && screenHeight > 0) inst.setEnv("screenHeight", screenHeight)
    onScreenInsetChanged: if (inst) inst.setEnv("screenInset", screenInset)
    onCornersChanged: if (inst) inst.setEnv("corners", corners)
    onQueryChanged: if (inst) inst.setEnv("query", query)
    onScreenOpenChanged: {
        if (!inst) return;
        inst.setEnv("foreground", screenOpen || fullView);
        scheduleRender();
    }
    onFullViewChanged: if (inst) inst.setEnv("foreground", screenOpen || fullView)
    // Packages installed meanwhile (from another terminal, say) are seen the
    // next time it would run.
    onActiveChanged: if (active && missing.length) checkRequires()
    // Live: sources run, clocks tick and triggers fire; not live, nothing
    // runs but an `at` waiting for its time.
    onLiveChanged: {
        if (!inst) return;
        inst.setEnv("active", live);
        syncRunners();
        if (live) {
            pushAndroid("");
            wake();
        } else {
            schedule();
        }
    }

    // ---- rendering ----

    property bool renderPending: false
    property bool framing: false
    function changed() {
        // A frame's new time draws the canvases; the tree follows less often.
        if (framing) return;
        scheduleRender();
    }
    function scheduleRender() {
        if (renderPending) return;
        renderPending = true;
        Qt.callLater(runtime.renderNow);
    }
    function renderNow() {
        renderPending = false;
        if (!inst) return;
        tree = inst.render("main");
        screenTree = screenOpen && program && program.hasScreen ? inst.render("screen") : null;
    }
    function dispatch(id, args) { if (inst) inst.dispatch(id, args); }
    function draw(key, w, h) { return inst ? inst.draw(key, w, h) : []; }
    // An app's Back: up a level while its `back` holds (true), else false
    // and the window closes.
    function goBack() { return !!inst && inst.canGoUp() && inst.goUp(); }

    // Frames for widgets that read `time`, 30 a second while live (15 for
    // one that draws slowly); the tree is rendered again 5 times a second
    // for anything else that reads it.
    property double animationStart: Date.now()
    property int frameCount: 0
    property real frameCost: 0
    Timer {
        id: frames
        interval: runtime.frameCost > 12 ? 66 : 33
        repeat: true
        running: runtime.animating
        onTriggered: {
            const started = Date.now();
            runtime.framing = true;
            runtime.inst.setEnv("time", (started - runtime.animationStart) / 1000);
            runtime.framing = false;
            if (++runtime.frameCount % 6 === 0) runtime.renderNow();
            runtime.frame();
            runtime.frameCost = runtime.frameCost * 0.9 + (Date.now() - started) * 0.1;
        }
    }

    // ---- images ----

    // An Image's src as a URL the renderer can load: an asset, a file, an
    // https URL, or an app's icon by its desktop id (app:, icon:).
    function image(src) {
        if (!src || !inst) return "";
        if (src.indexOf("asset:") === 0) return inst.assetUrl(src.slice(6)) || "";
        if (src.indexOf("~/") === 0) return "file://" + homeDir + src.slice(1);
        if (src.charAt(0) === "/") return "file://" + src;
        if (src.indexOf("https://") === 0 || src.indexOf("file://") === 0 || src.indexOf("data:") === 0) return src;
        if (src.indexOf("app:") === 0 || src.indexOf("icon:") === 0) {
            const key = src.slice(src.indexOf(":") + 1).replace(/@.*$/, "").replace(/^[al]:/, "");
            const entry = findApp(key);
            const icon = entry ? entry.icon : src.indexOf("icon:") === 0 ? key : "";
            // A desktop entry's icon can be a file of its own (an OWL app's).
            if (icon && icon.charAt(0) === "/") return "file://" + icon;
            return icon ? Quickshell.iconPath(icon, true) : "";
        }
        return "";
    }

    // An installed app by desktop id, file name or name.
    function findApp(key) {
        if (!key) return null;
        const id = String(key).replace(/\.desktop$/, "");
        let entry = DesktopEntries.byId(id);
        if (entry) return entry;
        const lower = id.toLowerCase();
        const all = DesktopEntries.applications.values;
        for (let i = 0; i < all.length; i++) {
            const e = all[i];
            if ((e.name || "").toLowerCase() === lower || (e.command && e.command.length && String(e.command[0]).split("/").pop() === id))
                return e;
        }
        return null;
    }

    // ---- persistence and errors, where omalauncher keeps them ----

    FileView {
        id: stateFile
        path: runtime.file ? runtime.statePath : ""
        blockLoading: true
        printErrors: false
    }
    property var savedText: null
    property var pendingSave: null
    function loadState() {
        if (savedText !== null) return savedText;
        const text = stateFile.text();
        return text ? text : null;
    }
    // omalauncher writes persisted values at most every 5 s.
    function saveState(text) {
        pendingSave = text;
        savedText = text;
        if (!saveTimer.running) saveTimer.start();
    }
    Timer { id: saveTimer; interval: 5000; onTriggered: runtime.flushSave() }
    function flushSave() {
        if (pendingSave === null || preview) return;
        writeFile(statePath, pendingSave);
        pendingSave = null;
    }
    // Written whole and renamed into place, by a process that outlives the
    // shell's own exit.
    function writeFile(path, text) {
        Quickshell.execDetached(["sh", "-c", "mkdir -p \"${2%/*}\" && printf '%s' \"$1\" > \"$2.tmp\" && mv -f \"$2.tmp\" \"$2\"",
                                 "owl-write", text, path]);
    }

    property var errorLines: []
    // A runtime problem: to .errors/<file>.txt, as omalauncher appends it,
    // and to the journal.
    function report(message) {
        console.warn("OWL_RUNTIME " + fileName + ": " + message);
        if (errorLines.length >= 200) return;
        errorLines = errorLines.concat(["runtime: " + message]);
        errorWrite.restart();
    }
    Timer { id: errorWrite; interval: 1000; onTriggered: runtime.writeErrors() }
    property string writtenErrors: "-"
    function writeErrors() {
        if (!file || preview) return;
        const text = error ? error + "\n" : errorLines.length ? errorLines.join("\n") + "\n" : "";
        if (text === writtenErrors) return;
        writtenErrors = text;
        if (text === "") Quickshell.execDetached(["rm", "-f", errorPath]);
        else writeFile(errorPath, text.length > 65536 ? text.slice(0, 65536) : text);
    }

    // ---- sources ----

    property var sourceList: []
    property var runners: ({})
    readonly property var androidKinds: sourceList.filter(s => s.kind.indexOf("android.") === 0).map(s => s.kind)

    function sourcesChanged(list) {
        sourceList = list;
        syncRunners();
    }
    // A runner per cmd, stream, http and file source (and the polled
    // android.system and android.device); clocks are the instance's own.
    function syncRunners() {
        const seen = {};
        const list = sourceList;
        for (let i = 0; i < list.length; i++) {
            const s = list[i];
            const kind = s.kind === "android.system" || s.kind === "android.device" ? "probe"
                       : s.kind === "cmd" || s.kind === "stream" || s.kind === "http" || s.kind === "file" ? s.kind : "";
            if (!kind) continue;
            seen[s.name] = true;
            let r = runners[s.name];
            if (r && r.kind !== kind) { r.shutdown(); r.destroy(); r = null; }
            if (!r) {
                const made = runnerComponent(kind).createObject(runtime, { name: s.name, kind: kind });
                if (!made) continue;
                r = made;
                runners[s.name] = r;
            }
            r.update(s, live);
        }
        for (const name in runners) {
            if (seen[name]) continue;
            runners[name].shutdown();
            runners[name].destroy();
            delete runners[name];
        }
        schedule();
    }
    function stopRunners() {
        for (const name in runners) {
            runners[name].shutdown();
            runners[name].destroy();
        }
        runners = {};
        ticker.stop();
    }
    // Sources still to answer for the first time (a command or a probe
    // running or not yet run, a request in flight or not yet made): what
    // owl-check waits for before its picture. Files and streams don't count.
    function sourcesPending() {
        let n = 0;
        for (const name in runners) {
            const r = runners[name];
            if (!r.wanted) continue;
            if (r.kind === "cmd" || r.kind === "probe") { if (r.busy || !(r.lastEnd > 0)) n++; }
            else if (r.kind === "http") { if (r.busy || !(r.lastStart > 0)) n++; }
        }
        return n;
    }
    function runnerComponent(kind) {
        return kind === "stream" ? streamRunner : kind === "http" ? httpRunner : kind === "file" ? fileRunner : cmdRunner;
    }
    // refresh(): every source again now, at most once a second each.
    function refreshAll() {
        const now = Date.now();
        for (const name in runners) runners[name].refresh(now);
        schedule();
    }

    // One timer for everything due: a clock's next boundary, an `every`,
    // an `at`, or a source's next run.
    Timer { id: ticker; onTriggered: runtime.wake() }
    function wake() {
        const now = Date.now();
        if (inst) inst.tick(now / 1000);
        for (const name in runners) runners[name].due(now);
        schedule();
    }
    function schedule() {
        if (!inst) { ticker.stop(); return; }
        const now = Date.now();
        let next = Infinity;
        const due = inst.nextDue(now / 1000);
        // A little after a clock's boundary, so one wake is enough.
        if (due !== null && due !== undefined) next = now + due * 1000 + 15;
        for (const name in runners) {
            const at = runners[name].nextAt;
            if (at > 0) next = Math.min(next, at);
        }
        if (next === Infinity) { ticker.stop(); return; }
        ticker.interval = Math.max(10, Math.min(next - now, 86400000));
        ticker.restart();
    }

    // A command: `sh -c` in the home folder, with its timeout; a command
    // built from state runs again as soon as it changes, at most once a second.
    Component {
        id: cmdRunner
        Item {
            id: runner
            property string name
            property string kind
            property var src: null
            property bool wanted: false
            property double nextAt: 0
            property double lastStart: 0
            property double lastEnd: 0
            property string lastCommand: ""
            property bool timedOut: false
            readonly property bool busy: proc.running
            // What this runner runs: the source's command, or the probe's.
            function commandOf(s) { return kind === "probe" ? (s.kind === "android.device" ? runtime.deviceScript : runtime.systemScript) : s.command; }
            function update(s, live) {
                src = s;
                wanted = live && s.active && commandOf(s) !== null;
                if (!wanted) { nextAt = 0; return; }
                const now = Date.now();
                const command = commandOf(s);
                if (command !== lastCommand && lastStart > 0) nextAt = Math.max(now, lastStart + 1000);
                // The device never changes: it's asked once.
                else if (s.kind === "android.device") { if (lastEnd === 0 && !busy) nextAt = now; }
                else if (nextAt === 0) nextAt = lastEnd > 0 ? Math.max(now, lastEnd + Math.max(1, s.every || 60) * 1000) : now;
            }
            function due(now) { if (wanted && !busy && nextAt > 0 && now >= nextAt) start(); }
            function refresh(now) { if (wanted && !busy && kind !== "probe") nextAt = Math.max(now, lastStart + 1000); }
            function start() {
                lastStart = Date.now();
                lastCommand = commandOf(src);
                nextAt = 0;
                timedOut = false;
                proc.command = ["sh", "-c", lastCommand];
                proc.running = true;
                limit.interval = Math.max(1, src.timeout || 10) * 1000;
                limit.restart();
            }
            function shutdown() {
                wanted = false;
                limit.stop();
                if (proc.running) proc.signal(15);
            }
            Process {
                id: proc
                workingDirectory: runtime.homeDir
                stdout: StdioCollector {}
                stderr: StdioCollector {}
                onExited: (code, status) => {
                    limit.stop();
                    runner.lastEnd = Date.now();
                    if (runtime.inst) {
                        if (runner.kind === "probe") runtime.probeResult(runner.src, stdout.text);
                        else runtime.inst.setSourceResult(runner.name, { out: stdout.text, err: stderr.text, code: runner.timedOut ? 124 : code, timedOut: runner.timedOut });
                    }
                    if (runner.wanted && runner.src.kind !== "android.device") runner.nextAt = runner.lastEnd + Math.max(1, runner.src.every || 60) * 1000;
                    runtime.schedule();
                }
            }
            Timer {
                id: limit
                onTriggered: if (proc.running) { runner.timedOut = true; proc.signal(9); }
            }
        }
    }

    // A stream: each line it prints is the new value. At most 4 run at once
    // across all widgets; one that ends starts again after 5 s.
    Component {
        id: streamRunner
        Item {
            id: stream
            property string name
            property string kind
            property bool wanted: false
            property string command: ""
            property bool holdsSlot: false
            readonly property double nextAt: 0
            function update(s, live) {
                const next = s.command === null ? "" : s.command;
                wanted = live && s.active && next !== "";
                if (next !== command && proc.running) proc.signal(15);
                command = next;
                if (wanted && !proc.running) begin();
                if (!wanted && proc.running) proc.signal(15);
            }
            function begin() {
                if (!wanted || proc.running) return;
                if (!holdsSlot && !OwlShared.takeStream()) { retry.restart(); return; }
                holdsSlot = true;
                proc.command = ["sh", "-c", command];
                proc.running = true;
            }
            function due(now) {}
            function refresh(now) {}
            function shutdown() {
                wanted = false;
                retry.stop();
                if (proc.running) proc.signal(15);
                else release();
            }
            function release() {
                if (!holdsSlot) return;
                holdsSlot = false;
                OwlShared.giveStream();
            }
            Component.onDestruction: release()
            Process {
                id: proc
                workingDirectory: runtime.homeDir
                stdout: SplitParser {
                    onRead: line => { if (runtime.inst && stream.wanted) runtime.inst.setSource(stream.name, line); }
                }
                onExited: {
                    stream.release();
                    if (stream.wanted) retry.restart();
                }
            }
            Timer { id: retry; interval: 5000; onTriggered: stream.begin() }
        }
    }

    // A GET over https, with its headers; a failure is tried again in 30 s.
    // A widget shown again waits out its `every` from the last answer (it
    // fetched at once each time home came back), and a fresh answer another
    // instance had (OwlHttpCache) serves without the network.
    Component {
        id: httpRunner
        Item {
            id: fetcher
            property string name
            property string kind
            property var src: null
            property bool wanted: false
            property double nextAt: 0
            property double lastStart: 0
            property double lastEnd: 0
            property string lastUrl: ""
            property var request: null
            readonly property bool busy: request !== null
            function everyMs() { return Math.max(5, src.every || 60) * 1000; }
            function update(s, live) {
                src = s;
                wanted = live && s.active && s.url !== null;
                if (!wanted) { nextAt = 0; return; }
                const now = Date.now();
                if (s.url !== lastUrl && lastStart > 0) nextAt = Math.max(now, lastStart + 1000);
                else if (nextAt === 0) nextAt = lastEnd > 0 ? Math.max(now, lastEnd + everyMs()) : now;
            }
            function due(now) { if (wanted && !busy && nextAt > 0 && now >= nextAt) start(); }
            function refresh(now) { if (wanted && !busy) nextAt = Math.max(now, lastStart + 1000); }
            function finish(result) {
                limit.stop();
                request = null;
                lastEnd = Date.now();
                const ok = runtime.inst ? runtime.inst.setSourceResult(name, result) : true;
                if (ok && result.code >= 200 && result.code < 300) OwlHttpCache.put(src.url, src.headers, result);
                if (wanted) nextAt = Date.now() + (ok ? everyMs() : 30000);
                runtime.schedule();
            }
            function start() {
                lastStart = Date.now();
                lastUrl = src.url;
                nextAt = 0;
                if (src.url.indexOf("https://") !== 0) { finish({ error: "only https:// URLs are fetched" }); return; }
                const cached = OwlHttpCache.get(src.url, src.headers, everyMs());
                if (cached) {
                    lastEnd = cached.at;
                    const ok = runtime.inst ? runtime.inst.setSourceResult(name, cached.result) : true;
                    if (wanted) nextAt = ok ? cached.at + everyMs() : Date.now() + 30000;
                    runtime.schedule();
                    return;
                }
                const x = new XMLHttpRequest();
                request = x;
                x.onreadystatechange = () => {
                    if (x.readyState !== XMLHttpRequest.DONE || fetcher.request !== x) return;
                    let body = x.responseText || "";
                    // At most 1 MB, as omalauncher reads.
                    if (body.length > 1048576) body = body.slice(0, 1048576);
                    fetcher.finish({ out: body, err: x.status ? x.statusText : "request failed", code: x.status || -1 });
                };
                x.open("GET", src.url);
                const headers = src.headers || {};
                for (const key in headers) x.setRequestHeader(key, headers[key]);
                x.send();
                limit.interval = Math.max(1, src.timeout || 10) * 1000;
                limit.restart();
            }
            function shutdown() {
                wanted = false;
                limit.stop();
                if (request) { const x = request; request = null; x.abort(); }
            }
            Timer {
                id: limit
                onTriggered: if (fetcher.request) {
                    const x = fetcher.request;
                    fetcher.request = null;
                    x.abort();
                    fetcher.finish({ out: "", err: "timed out", code: -1 });
                }
            }
        }
    }

    // A file, read again whenever it changes (watched only while live).
    Component {
        id: fileRunner
        Item {
            id: reader
            property string name
            property string kind
            property bool wanted: false
            readonly property double nextAt: 0
            function update(s, live) {
                const was = wanted;
                wanted = live && s.active && s.path !== null;
                const path = s.path === null ? "" : s.path.indexOf("~/") === 0 ? runtime.homeDir + s.path.slice(1) : s.path;
                if (path !== view.path) view.path = path;
                else if (wanted && !was && path) view.reload();
            }
            function push(text) {
                if (!wanted || !runtime.inst) return;
                runtime.inst.setSource(name, text.length > 1048576 ? text.slice(0, 1048576) : text);
            }
            function due(now) {}
            function refresh(now) { if (wanted && view.path) view.reload(); }
            function shutdown() { wanted = false; }
            FileView {
                id: view
                printErrors: false
                watchChanges: reader.wanted
                onFileChanged: reload()
                onLoaded: reader.push(text())
                // A missing file reads as "".
                onLoadFailed: reader.push("")
            }
        }
    }

    // ---- android.* from the phone's own services ----

    // android.system, polled at its interval: what the phone says of itself.
    readonly property string systemScript: "
        m=$(awk '/^MemTotal/ {t=$2} /^MemAvailable/ {a=$2} END {print t*1024, a*1024}' /proc/meminfo)
        d=$(df -B1 --output=size,used,avail / 2>/dev/null | tail -1)
        f=$(cat /sys/devices/system/cpu/cpu*/cpufreq/cpuinfo_max_freq 2>/dev/null | sort -n | tail -1)
        z=$(readlink /etc/localtime 2>/dev/null | sed 's|.*/zoneinfo/||')
        printf '%s\\n' \"$(uname -r)\" \"$(cut -d. -f1 /proc/uptime)\" \"$m\" \"$d\" \"$(nproc)\" \"$(uname -m)\" \"$f\" \"$z\"
    "
    // android.device, once: the model, maker and SoC from the device tree
    // (a phone), else the DMI and /proc/cpuinfo (a computer).
    readonly property string deviceScript: "
        dt=/sys/firmware/devicetree/base
        if [ -r $dt/compatible ]; then
            tr -d '\\0' < $dt/model; echo
            tr '\\0' '\\n' < $dt/compatible | head -1 | cut -d, -f1
            tr '\\0' '\\n' < $dt/compatible | tail -1 | cut -d, -f2
        else
            cat /sys/class/dmi/id/product_name 2>/dev/null || echo
            cat /sys/class/dmi/id/sys_vendor 2>/dev/null || echo
            sed -n 's/^model name[^:]*: *//p' /proc/cpuinfo | head -1
        fi
    "
    property string deviceSoc: ""
    function probeResult(s, out) {
        const lines = String(out).split("\n");
        const num = v => { const n = Number(v); return isFinite(n) && String(v).trim() !== "" ? n : null; };
        if (s.kind === "android.device") {
            const maker = (lines[1] || "").trim();
            deviceSoc = (lines[2] || "").trim();
            // Unknown text is "", as omalauncher's is.
            inst.setSource(s.name, { model: (lines[0] || "").trim(), maker: maker ? maker.charAt(0).toUpperCase() + maker.slice(1) : "",
                                     android: "", sdk: null, soc: deviceSoc });
            return;
        }
        const mem = (lines[2] || "").trim().split(/\s+/).map(num);
        const disk = (lines[3] || "").trim().split(/\s+/).map(num);
        const dpr = Screen.devicePixelRatio || 1;
        inst.setSource(s.name, {
            kernel: (lines[0] || "").trim() || null, uptime: num(lines[1]),
            memory: mem.length === 2 && mem[0] !== null ? { total: mem[0], used: mem[0] - mem[1], available: mem[1] } : null,
            storage: disk.length === 3 && disk[0] !== null ? { total: disk[0], used: disk[1], free: disk[2] } : null,
            cpu: { soc: runtime.deviceSoc, maker: "", hardware: runtime.deviceSoc, cores: num(lines[4]), abi: (lines[5] || "").trim() || null,
                   maxMhz: num(lines[6]) !== null ? Math.round(num(lines[6]) / 1000) : null },
            display: { width: Math.round(Screen.width * dpr), height: Math.round(Screen.height * dpr),
                       hz: Math.round(Screen.refreshRate || 60) || null, dpi: Math.round(Screen.pixelDensity * 25.4 * dpr) },
            build: null, codename: null, patch: null, locale: Qt.locale().name.replace("_", "-"),
            timezone: (lines[7] || "").trim() || null, launcher: "omarchy-mobile",
            theme: MobileTheme.state.name || null, apps: DesktopEntries.applications.values.length
        });
    }

    // Each android.* value, in the shape omalauncher's Kotlin gives it.
    function androidValue(kind) {
        switch (kind) {
        case "android.battery": return batteryValue();
        case "android.media": return mediaValue();
        case "android.volume": return volumeValue();
        case "android.apps": return appsValue();
        case "android.modes": return { dnd: !!status && status.dnd === true, saver: false, ringer: "normal",
                                       torch: status && typeof status.controls.torch === "boolean" ? status.controls.torch : null };
        case "android.notifications": return notificationsValue();
        case "android.alarm": return alarmValue();
        case "android.agents": scanAgents(); return OwlShared.agentsFound;
        case "android.recent": return recentValue();
        case "android.drawer": return drawerValue();
        }
        return undefined;
    }
    // Sends the current values of the widget's android.* sources (kind ""
    // for all of them), while live.
    function pushAndroid(kind) {
        if (!inst || !live) return;
        // An app's window reads the next alarm as a source that wants it goes live.
        if (!kind && androidKinds.indexOf("android.alarm") >= 0 && home && home.refreshAlarm) home.refreshAlarm();
        for (let i = 0; i < sourceList.length; i++) {
            const s = sourceList[i];
            if (s.kind.indexOf("android.") !== 0 || (kind && s.kind !== kind)) continue;
            const value = androidValue(s.kind);
            if (value !== undefined) inst.setSource(s.name, value);
        }
    }
    function needs(kind) { return live && androidKinds.indexOf(kind) >= 0; }

    // The battery from the shell's own reader (sysfs, as the status bar
    // shows it), else UPower.
    function batteryValue() {
        const b = status ? status.battery : null;
        if (b && b.available) {
            const charger = (b.chargers || [])[0];
            const type = charger ? String(charger.type || "") : "";
            const full = b.status === "Full";
            const health = { Good: "good", Overheat: "overheating", Dead: "dead", "Over voltage": "over voltage", Cold: "cold" }[b.health];
            return { level: b.capacity, charging: b.charging === true || (full && !!charger), status: b.charging === true || (full && !!charger) ? "charging" : "on battery",
                     temp: typeof b.temperature_c === "number" ? b.temperature_c : null, voltage: typeof b.voltage_v === "number" ? b.voltage_v : null,
                     health: health || null, plugged: !charger ? null : /wireless/i.test(type) ? "wireless" : /usb/i.test(type) ? "usb" : /mains/i.test(type) ? "ac" : null,
                     technology: null, cycles: null };
        }
        const d = UPower.displayDevice;
        if (d && d.ready && d.isPresent) {
            const charging = d.state === UPowerDeviceState.Charging || d.state === UPowerDeviceState.FullyCharged;
            return { level: Math.round(d.percentage * 100), charging: charging, status: charging ? "charging" : "on battery",
                     temp: null, voltage: null, health: null, plugged: charging ? "ac" : null, technology: null, cycles: null };
        }
        return null;
    }
    Connections {
        target: runtime.status
        ignoreUnknownSignals: true
        function onBatteryChanged() { if (runtime.needs("android.battery")) runtime.pushAndroid("android.battery"); }
        function onVolumeChanged() { runtime.volumeState = null; if (runtime.needs("android.volume")) runtime.pushAndroid("android.volume"); }
        function onControlsChanged() { if (runtime.needs("android.modes")) runtime.pushAndroid("android.modes"); }
        function onDndChanged() { if (runtime.needs("android.modes")) runtime.pushAndroid("android.modes"); }
    }
    // UPower, MPRIS and PipeWire are asked only by a file that uses them:
    // each is a connection of its own in an app's window.
    Connections {
        target: runtime.androidKinds.indexOf("android.battery") >= 0 ? UPower.displayDevice : null
        function onReadyChanged() { if (runtime.needs("android.battery")) runtime.pushAndroid("android.battery"); }
        function onPercentageChanged() { if (runtime.needs("android.battery")) runtime.pushAndroid("android.battery"); }
        function onStateChanged() { if (runtime.needs("android.battery")) runtime.pushAndroid("android.battery"); }
    }

    // What's playing, from MPRIS: the player that plays, else the first.
    // Asked for once the file reads android.media or sends a media action.
    property bool mediaUsed: false
    readonly property var player: {
        if (!mediaUsed && androidKinds.indexOf("android.media") < 0) return null;
        const list = Mpris.players.values;
        for (let i = 0; i < list.length; i++) if (list[i].isPlaying) return list[i];
        return list.length ? list[0] : null;
    }
    function mediaValue() {
        const p = player;
        if (!p) return { available: true, playing: false };
        return { available: true, playing: p.isPlaying, title: p.trackTitle || null, artist: p.trackArtist || null,
                 album: p.trackAlbum || null, app: p.identity || null, package: p.desktopEntry || p.dbusName || null,
                 position: p.positionSupported ? Math.floor(p.position) : null,
                 duration: p.lengthSupported && p.length > 0 ? Math.floor(p.length) : null, art: p.trackArtUrl || null };
    }
    Connections {
        target: runtime.player
        ignoreUnknownSignals: true
        function onIsPlayingChanged() { runtime.pushAndroid("android.media"); }
        function onTrackTitleChanged() { runtime.pushAndroid("android.media"); }
        function onTrackArtUrlChanged() { runtime.pushAndroid("android.media"); }
    }
    onPlayerChanged: if (needs("android.media")) pushAndroid("android.media")
    // The position moves once a second while something plays.
    Timer {
        interval: 1000
        repeat: true
        running: runtime.player !== null && runtime.player.isPlaying && runtime.androidKinds.indexOf("android.media") >= 0 && runtime.live
        onTriggered: {
            runtime.player.positionChanged();
            runtime.pushAndroid("android.media");
        }
    }

    // The media volume: the shell's (the phone's media group), else PipeWire's sink.
    property var volumeState: null
    function volumeValue() {
        const v = volumeState || (status ? status.volume : null);
        if (v && v.available) return { level: v.percent, muted: v.muted === true, steps: 20 };
        const sink = Pipewire.defaultAudioSink;
        if (sink && sink.audio) return { level: Math.round(sink.audio.volume * 100), muted: sink.audio.muted, steps: 20 };
        return null;
    }
    PwObjectTracker {
        objects: runtime.androidKinds.indexOf("android.volume") >= 0 && !(runtime.status && runtime.status.volume.available)
                 && Pipewire.defaultAudioSink ? [Pipewire.defaultAudioSink] : []
    }
    Connections {
        target: runtime.androidKinds.indexOf("android.volume") >= 0 && Pipewire.defaultAudioSink ? Pipewire.defaultAudioSink.audio : null
        ignoreUnknownSignals: true
        function onVolumeChanged() { if (runtime.needs("android.volume")) runtime.pushAndroid("android.volume"); }
        function onMutedChanged() { if (runtime.needs("android.volume")) runtime.pushAndroid("android.volume"); }
    }

    // The apps in the drawer, keyed by desktop id (androidApp(key) and
    // open(key) open one; `icon` shows it).
    function appsValue() {
        const all = DesktopEntries.applications.values;
        const out = [];
        for (let i = 0; i < all.length && out.length < 1000; i++) {
            const e = all[i];
            if (e.noDisplay) continue;
            out.push({ key: e.id, name: e.name, package: e.id, component: e.id, profile: null, system: false,
                       icon: "app:" + e.id, score: 0, last: null });
        }
        return out;
    }
    Connections {
        target: DesktopEntries.applications
        function onValuesChanged() {
            if (runtime.needs("android.apps")) runtime.pushAndroid("android.apps");
            if (runtime.needs("android.recent")) runtime.pushAndroid("android.recent");
            if (runtime.needs("android.drawer")) runtime.pushAndroid("android.drawer");
        }
    }

    // The shell's notifications (its notification server, newest first), in
    // omalauncher's shape; `package` is the desktop id, as android.apps
    // has it, so a widget can match them. None in an app's own window.
    // One kept over a shell reload has no arrival time: it's when first seen.
    property var seenAt: ({})
    function notificationsValue() {
        const list = home && home.notifications ? home.notifications : null;
        if (!list) return { available: false, count: 0, items: [] };
        const times = home.notificationTimes || {};
        const shown = [];
        for (let i = 0; i < list.length; i++) {
            const n = list[i];
            if (!n) continue;
            const title = OwlShared.plainText(n.summary), text = OwlShared.plainText(n.body);
            if (!title && !text) continue;
            let at = times[n.id];
            if (typeof at !== "number") at = seenAt[n.id] || (seenAt[n.id] = Date.now());
            shown.push({ n: n, title: title, text: text, time: Math.floor(at / 1000), order: i });
        }
        shown.sort((a, b) => b.time - a.time || b.order - a.order);
        const items = shown.slice(0, 50).map(s => {
            const entry = String(s.n.desktopEntry || "");
            const icon = String(s.n.appIcon || "");
            return { key: String(s.n.id), app: s.n.appName || entry || "", package: entry || s.n.appName || "", profile: null,
                     icon: entry ? "app:" + entry : icon.charAt(0) === "/" ? icon : icon.indexOf("file://") === 0 ? icon.slice(7) : icon ? "icon:" + icon : "",
                     title: s.title, text: s.text, time: s.time, clearable: true };
        });
        return { available: true, count: shown.length, items: items };
    }
    // The next alarm the Clock app has set (Unix seconds); `app` opens it.
    function alarmValue() {
        const at = home && typeof home.nextAlarm === "number" ? Math.floor(home.nextAlarm) : null;
        return { set: at !== null, time: at, app: at !== null && DesktopEntries.byId("clock") ? "clock" : null };
    }
    // The apps opened last, newest first (the shell's recent.json), keyed by
    // desktop id for open(key); an OWL app's entries are owl-*.
    // android.drawer (owl 11): the drawer's apps in omalauncher's order (OWL
    // apps, Linux apps, then Android's), each {key, kind, name, label, icon,
    // hasIcon, initials, profile, alias, paused, actions, score, last}, and
    // {linux, monochrome, work, updates}: Linux is this phone's own, and
    // there is no work profile or update count here. actions are the long-
    // press menu's words appAction(...) takes, as omalauncher's drawer
    // offers them for each kind of app.
    function drawerKind(id) { return id.indexOf("owl-") === 0 ? "owl" : id.indexOf("waydroid.") === 0 ? "android" : "linux"; }
    function drawerActions(kind) { return kind === "owl" ? ["pin", "edit", "share", "remove"] : ["pin"]; }
    function initials(name) {
        const words = String(name).split(/[^A-Za-z0-9]+/).filter(w => w.length > 0);
        if (words.length >= 2) return (words[0][0] + words[1][0]).toUpperCase();
        if (words.length === 1) return words[0].slice(0, 2).charAt(0).toUpperCase() + words[0].slice(1, 2);
        return "?";
    }
    // Whether an entry's icon draws anything: a file of its own, or a name
    // the icon theme has; without, the drawer shows the initials.
    function iconDraws(icon) {
        if (!icon) return false;
        return String(icon).charAt(0) === "/" || Quickshell.iconPath(icon, true) !== "";
    }
    function drawerValue() {
        const order = { owl: 0, linux: 1, android: 2 };
        // The shell's drawer list where there is one (home's apps: no desktop tools,
        // Android apps only once shown), else every entry that shows.
        const entries = home && home.apps && home.apps.length ? home.apps : DesktopEntries.applications.values.filter(e => !e.noDisplay);
        const all = entries.map(e => {
            const id = String(e.id);
            return { e: e, id: id, kind: drawerKind(id), name: e.name || id };
        });
        all.sort((a, b) => order[a.kind] - order[b.kind] || (a.name.toLowerCase() < b.name.toLowerCase() ? -1 : a.name.toLowerCase() > b.name.toLowerCase() ? 1 : 0));
        const apps = all.slice(0, 1000).map(a => ({
            key: a.id, kind: a.kind, name: a.name, label: a.name, icon: "icon:" + a.id, hasIcon: iconDraws(a.e.icon),
            initials: initials(a.name), profile: null, alias: null, paused: false, actions: drawerActions(a.kind),
            score: 0, last: null
        }));
        return { apps: apps, linux: "installed", monochrome: false, work: null, updates: 0 };
    }

    // appAction(word, key): the drawer's long-press menu entry for an app, as
    // android.drawer lists them; a word its menu doesn't offer does nothing.
    // An OWL app's file is the last word of its entry's command.
    function appAction(word, key) {
        const entry = findApp(key);
        if (!entry) { console.info("OWL_NOOP " + fileName + ": appAction(" + word + ", " + key + ") found no app"); return; }
        const id = String(entry.id);
        if (drawerActions(drawerKind(id)).indexOf(word) < 0) return;
        if (word === "pin") {
            if (home && home.addApp) home.addApp(id);
            else console.info("OWL_NOOP " + fileName + ": appAction(pin) outside the home screen");
            return;
        }
        const command = entry.command || [];
        const file = command.length ? String(command[command.length - 1]) : "";
        if (!/\.owl$/.test(file)) return;
        if (word === "edit") {
            // As omalauncher's: a coding agent on the file (a shipped one copied into the folder first).
            const fileName = file.split("/").pop();
            Quickshell.execDetached(OwlShared.agentLaunch(widgetDir, OwlShared.editPrompt("app", entry.name || fileName, fileName),
                                                          false, "edit " + fileName, file));
        } else if (word === "share") {
            // A share link holding the file, through the share sheet, as omalauncher's share.
            Quickshell.execDetached(["sh", "-c", "link=$(\"$1\" link \"$2\" | python3 -c 'import json,sys; print(json.load(sys.stdin).get(\"link\", \"\"))') && [ -n \"$link\" ] && exec \"$3\" --text \"$link\"",
                                     "owl-share", homeDir + "/.local/bin/omarchy-mobile-owl-store", file, homeDir + "/.local/bin/omarchy-mobile-share"]);
        } else if (word === "remove") {
            // Only a file of the user's own (the widgets folder), never a shipped one; kept in .removed there, as omalauncher keeps it.
            const dir = homeDir + "/.config/omalauncher/widgets/";
            if (file.indexOf(dir) !== 0 || file.slice(dir.length).indexOf("/") >= 0) return;
            Quickshell.execDetached(["sh", "-c", "mkdir -p \"$1/.removed\" && mv -f \"$2\" \"$1/.removed/\"", "owl-remove", dir.slice(0, -1), file]);
        }
    }

    function recentValue() {
        const ids = home && home.recent ? home.recent : [];
        const out = [];
        for (let i = 0; i < ids.length; i++) {
            const entry = DesktopEntries.byId(String(ids[i]));
            if (!entry) continue;
            const id = String(ids[i]);
            out.push({ key: id, kind: id.indexOf("waydroid.") === 0 ? "android" : id.indexOf("owl-") === 0 ? "owl" : "linux",
                       name: entry.name || id, icon: "icon:" + id, score: 0, last: null });
        }
        return out;
    }
    Connections {
        target: runtime.home
        ignoreUnknownSignals: true
        function onNotificationsChanged() { if (runtime.needs("android.notifications")) runtime.pushAndroid("android.notifications"); }
        function onNextAlarmChanged() { if (runtime.needs("android.alarm")) runtime.pushAndroid("android.alarm"); }
        function onRecentChanged() { if (runtime.needs("android.recent")) runtime.pushAndroid("android.recent"); }
        function onAppsChanged() { if (runtime.needs("android.drawer")) runtime.pushAndroid("android.drawer"); }
    }

    // ---- actions ----

    // host.action: what a handler or trigger asks for. Each calls back once
    // when done, after which the widget's sources run again.
    function act(name, args, callback, info) {
        const done = result => { if (callback) callback(result); };
        const first = args.length ? args[0] : null;
        const text = first === null || first === undefined ? "" : String(first);
        try {
            switch (name) {
            case "run": run(text, done); return;
            case "post": post(text, args[1], args[2], done); return;
            case "refresh": refreshAll(); return;
            case "screen": if (program && program.hasScreen) screenWanted(true); return;
            case "close": screenWanted(false); return;
            case "terminal":
                Quickshell.execDetached(text ? ["kitty", "--title", args.length > 1 && args[1] ? String(args[1]) : text.split(" ")[0], "--", "sh", "-c", text] : ["kitty"]);
                break;
            case "app": case "androidApp": case "launcher": case "open":
                openApp(name, text);
                break;
            case "url":
                Qt.openUrlExternally(text);
                break;
            case "copy":
                Quickshell.execDetached(["sh", "-c", "printf '%s' \"$1\" | wl-copy", "owl-copy", text]);
                break;
            case "notify":
                Quickshell.execDetached(["notify-send", "--app-name", "OWL", text, args.length > 1 && args[1] !== null ? String(args[1]) : ""]);
                break;
            case "media": media(text); break;
            case "volume": volume(first, done); return;
            case "torch":
                // Without the shell's status (an app's window) the helper is
                // asked anyway; it does nothing on a phone without a flash.
                if (!status || typeof status.controls.torch === "boolean")
                    control(["torch", first === true || text === "on" ? "on" : first === false || text === "off" ? "off" : "toggle"]);
                else console.info("OWL_NOOP " + fileName + ": torch(" + text + ") on a phone without a flash");
                break;
            case "haptic":
                if (!status || status.controls.haptics) control(["vibrate", "20"]);
                break;
            case "share":
                // The shell's share sheet (omarchy-mobile-share), as Android's.
                Quickshell.execDetached([homeDir + "/.local/bin/omarchy-mobile-share", "--text", text]);
                break;
            case "sound": sound(first === null || first === undefined ? "" : text); break;
            case "ask": ask(text, args.length > 1 ? args[1] : null); break;
            case "appAction":
                if (args.length > 1 && args[1] !== null) appAction(text, String(args[1]));
                break;
            case "workApps":
                // No work profile here: nothing to pause or resume.
                console.info("OWL_NOOP " + fileName + ": workApps(" + text + ") without a work profile");
                break;
            case "shortcuts":
                // An app's shortcuts, as its long-press menu offers them: a
                // desktop entry's actions ("New Window"), each {key, name, icon}.
                done(shortcutsOf(text));
                return;
            case "notification":
                // notification("open" | "dismiss", key), on the shell's own.
                if (home && home.notificationAction && args.length > 1 && args[1] !== null) home.notificationAction(text, String(args[1]));
                else console.info("OWL_NOOP " + fileName + ": notification(" + text + ")");
                break;
            default:
                console.info("OWL_NOOP " + fileName + ": " + name + "(" + text + ")");
            }
        } catch (e) {
            report(name + ": " + e);
        }
        done(null);
    }

    function control(args) {
        if (status) status.control(args);
        else Quickshell.execDetached([homeDir + "/.local/bin/omarchy-mobile-controls"].concat(args));
    }

    // sound(src): plays once, in place of the one playing; "stop" stops it.
    // An https URL is kept in ~/.cache/omarchy-mobile/owl-sounds (8 MB at
    // most), an asset is written there, a file plays as it is; GStreamer's
    // playbin plays it (this phone's has no HTTP source of its own).
    property var soundPlaying: null
    Component {
        id: soundPlayer
        Process {
            property string data: ""
            stdinEnabled: data !== ""
            onStarted: if (data) { write(data); data = ""; stdinEnabled = false; }
            onExited: { if (runtime.soundPlaying === this) runtime.soundPlaying = null; destroy(500); }
        }
    }
    function sound(src) {
        if (soundPlaying) { soundPlaying.signal(15); soundPlaying = null; }
        if (!src || src === "stop") return;
        let from = src, data = "";
        if (src.indexOf("asset:") === 0) {
            const url = inst ? inst.assetUrl(src.slice(6)) || "" : "";
            if (!url) { report("sound: no asset " + src.slice(6)); return; }
            from = "-";
            data = url.slice(url.indexOf(",") + 1);
        } else if (src.indexOf("~/") === 0) from = homeDir + src.slice(1);
        else if (src.indexOf("file://") === 0) from = src.slice(7);
        else if (src.indexOf("https://") !== 0 && src.charAt(0) !== "/") { report("sound: can't play " + src); return; }
        const cache = (Quickshell.env("XDG_CACHE_HOME") || homeDir + "/.cache") + "/omarchy-mobile/owl-sounds";
        soundPlaying = soundPlayer.createObject(runtime, { data: data, command: ["sh", "-c",
            'set -e; src="$1"; dir="$2"; mkdir -p "$dir"\n'
            + 'case "$src" in\n'
            + '  -) f="$dir/asset-$(cat | tee "$dir/.asset" | sha1sum | cut -c1-16)"; [ -s "$f" ] || base64 -d "$dir/.asset" > "$f"; rm -f "$dir/.asset" ;;\n'
            + '  https://*) f="$dir/$(printf %s "$src" | sha1sum | cut -c1-16)"\n'
            + '    [ -s "$f" ] || { curl -sfL --max-filesize 8388608 -m 30 -o "$f.part" "$src" && mv "$f.part" "$f"; } ;;\n'
            + '  *) f="$src" ;;\n'
            + 'esac\n'
            + 'exec gst-launch-1.0 -q playbin uri="$(python3 -c "import pathlib, sys; print(pathlib.Path(sys.argv[1]).resolve().as_uri())" "$f")"',
            "owl-sound", from, cache], running: true });
    }

    // The coding agents installed here (android.agents): their CLIs on the
    // PATH or mise's shims, the preferred one from omalauncher's own
    // ~/.config/omalauncher/agent. Scanned at most once a minute for all
    // widgets; a scan pushes the new value to the ones that read it.
    Process {
        id: agentScan
        command: ["sh", "-c", 'PATH="$HOME/.local/share/mise/shims:$HOME/.local/bin:$PATH"; '
            + 'for b in "$@"; do command -v "$b" >/dev/null 2>&1 && printf "%s " "$b"; done; echo; '
            + 'cat "${XDG_CONFIG_HOME:-$HOME/.config}/omalauncher/agent" 2>/dev/null', "owl-agents"]
            .concat(OwlShared.AGENTS.map(a => a.bin))
        stdout: StdioCollector { id: agentOut }
        onExited: {
            const lines = agentOut.text.split("\n");
            OwlShared.agentsFrom(lines[0].trim().split(/\s+/).filter(b => b), (lines[1] || "").trim());
            runtime.pushAndroid("android.agents");
        }
    }
    function scanAgents() {
        if (!agentScan.running && Date.now() - OwlShared.agentsScanned > 60000) agentScan.running = true;
    }
    function agentCommand(bin, prompt) {
        const agent = OwlShared.AGENTS.find(a => a.bin === bin);
        return prompt === null ? (agent ? agent.command : bin) : OwlShared.agentInvocation(bin, prompt);
    }
    function runAgent(bin, prompt) {
        const line = agentCommand(bin, prompt);
        Quickshell.execDetached(["sh", "-c", 'PATH="$HOME/.local/share/mise/shims:$HOME/.local/bin:$PATH"; '
            + 'command -v "$1" >/dev/null 2>&1 && exec kitty --title "$1" -- sh -c "$2"; '
            + 'notify-send --app-name OWL "$1 isn\'t installed" "a widget wanted it"', "owl-agent", bin, line]);
    }

    // ask(text, agent): that coding agent's CLI in a terminal answering the
    // question, as omalauncher's (agentInvocation), or the default one
    // without a name; with no coding agent installed, the agent the home
    // screen's prompt bar asks (Layout → Ask), as sending it from the bar does.
    function ask(text, agent) {
        const name = agent === null || agent === undefined ? "" : String(agent);
        if (/^[a-z0-9][a-z0-9._-]*$/.test(name)) { runAgent(name, text); return; }
        const chosen = OwlShared.agentsFound.default;
        if (chosen) { runAgent(chosen.bin, text); return; }
        scanAgents();
        if (home && home.askWanted) home.askWanted(text);
        else console.info("OWL_NOOP " + fileName + ": ask(" + text + ")");
    }

    // Shortcuts handed out by shortcuts(...), by the key they got, for
    // open(key): a desktop entry's action ("x:<entry>:<n>").
    property var offeredShortcuts: ({})
    function shortcutsOf(key) {
        const entry = findApp(key);
        const actions = entry && entry.actions ? entry.actions : [];
        const out = [];
        const offered = Object.assign({}, offeredShortcuts);
        for (let i = 0; i < actions.length && i < 16; i++) {
            const action = actions[i];
            const id = "x:" + entry.id + ":" + i;
            offered[id] = action;
            out.push({ key: id, name: action.name || entry.name, icon: action.icon ? "icon:" + action.icon : "icon:" + entry.id });
        }
        offeredShortcuts = offered;
        return out;
    }

    function openApp(kind, key) {
        // A shortcut from shortcuts(...): its desktop action.
        if (kind === "open" && offeredShortcuts[key]) { offeredShortcuts[key].execute(); return; }
        // open(a.key) of an android.agents entry: the agent, without a prompt.
        if (kind === "open" && String(key).indexOf("agent:") === 0) { runAgent(String(key).slice(6), null); return; }
        if (kind === "launcher" && key === "drawer" && home && home.searchWanted) { home.searchWanted(); return; }
        if (kind === "launcher" && key === "store" && home && home.openStore) { home.openStore("widget"); return; }
        // launcher("settings") (owl 11): the phone's Settings.
        if (kind === "launcher" && key === "settings") { Quickshell.execDetached([homeDir + "/.local/bin/omarchy-mobile-app", "launch", "settings"]); return; }
        const entry = findApp(key);
        if (entry && home && home.open) { home.open(entry.id); return; }
        if (entry) { entry.execute(); return; }
        // app("gtk3-demo") names a program; open(...) also takes links and files.
        if (kind === "app") Quickshell.execDetached(["sh", "-c", key]);
        else if (kind === "open" && /^[a-z]+:|^\//.test(key)) Qt.openUrlExternally(key);
        else console.info("OWL_NOOP " + fileName + ": " + kind + "(" + key + ") found no app");
    }

    function media(what) {
        mediaUsed = true;
        const p = player;
        if (!p) return;
        if (what === "toggle") p.togglePlaying();
        else if (what === "play") p.play();
        else if (what === "pause") p.pause();
        else if (what === "next") p.next();
        else if (what === "previous") p.previous();
        else if (what === "open") {
            const entry = findApp(p.desktopEntry);
            if (entry && home && home.open) home.open(entry.id);
            else if (p.canRaise) p.raise();
        }
    }

    // volume(50), volume("up"), ...: the phone's media group through the
    // shell's own helper, or the default sink through wpctl.
    function volume(value, done) {
        const helper = homeDir + "/.local/bin/omarchy-mobile-volume";
        const word = typeof value === "number" ? "set" : String(value);
        const helperArgs = typeof value === "number" ? ["set", String(Math.round(Math.max(0, Math.min(100, value)))), "media"]
                         : word === "up" || word === "down" ? [word, "media"]
                         : word === "mute" ? ["mute", "media", "on"] : word === "unmute" ? ["mute", "media", "off"] : ["mute", "media"];
        const wp = typeof value === "number" ? "wpctl set-volume @DEFAULT_AUDIO_SINK@ " + Math.round(Math.max(0, Math.min(100, value))) + "%"
                 : word === "up" ? "wpctl set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ 5%+" : word === "down" ? "wpctl set-volume @DEFAULT_AUDIO_SINK@ 5%-"
                 : "wpctl set-mute @DEFAULT_AUDIO_SINK@ " + (word === "mute" ? "1" : word === "unmute" ? "0" : "toggle");
        oneShot.createObject(runtime, {
            command: ["sh", "-c", "h=$1; shift; if [ -x \"$h\" ]; then exec \"$h\" \"$@\"; fi; " + wp, "owl-volume", helper].concat(helperArgs),
            callback: result => {
                try {
                    const state = JSON.parse(result.out);
                    if (state && state.available) runtime.volumeState = state;
                } catch (e) {}
                runtime.pushAndroid("android.volume");
                done(null);
            }
        });
    }

    // run("..."): its output, error and exit code, once it ends.
    function run(command, done) {
        oneShot.createObject(runtime, { command: ["sh", "-c", command], callback: done });
    }
    Component {
        id: oneShot
        Process {
            id: job
            property var callback: null
            workingDirectory: runtime.homeDir
            running: true
            stdout: StdioCollector {}
            stderr: StdioCollector {}
            onExited: (code, status) => {
                const done = job.callback;
                job.callback = null;
                if (done) done({ out: stdout.text, err: stderr.text, code: code });
                job.destroy();
            }
        }
    }

    // post(url, body, headers): the answer's code and body.
    function post(url, body, headers, done) {
        if (url.indexOf("https://") !== 0) { done({ code: -1, out: "", err: "only https:// URLs are sent to" }); return; }
        const x = new XMLHttpRequest();
        x.onreadystatechange = () => {
            if (x.readyState !== XMLHttpRequest.DONE) return;
            done({ code: x.status || -1, out: x.responseText || "", err: x.status ? x.statusText : "request failed" });
        };
        x.open("POST", url);
        const hs = headers && typeof headers === "object" ? headers : {};
        for (const key in hs) x.setRequestHeader(key, String(hs[key]));
        x.send(body === null || body === undefined ? "" : String(body));
    }

    // A Terminal node's tap (there is no terminal in a tile here).
    function userAction(name, args) {
        if (name === "terminal") act("terminal", args, null, {});
    }

    // ---- requires ----

    // `requires { pacman: [...] }`: pacman -T names the packages that aren't
    // installed (a system without pacman has nothing to check).
    function checkRequires() {
        const names = program && program.requires && Array.isArray(program.requires.pacman)
            ? program.requires.pacman.filter(n => /^[a-z0-9@._+-]+$/.test(String(n))) : [];
        if (!names.length) { missing = []; return; }
        oneShot.createObject(runtime, {
            command: ["sh", "-c", "command -v pacman >/dev/null || exit 0; pacman -T \"$@\"", "owl-requires"].concat(names),
            callback: result => {
                runtime.missing = result.code === 127 ? String(result.out).split(/\s+/).filter(n => n !== "") : [];
            }
        });
    }
    // The install button: pacman in a terminal, as omalauncher's tile runs
    // it (without upgrading the system). Checked again once it closes.
    function installRequired() {
        if (!missing.length) return;
        oneShot.createObject(runtime, {
            command: ["kitty", "--title", "install " + missing.join(" "), "--", "sh", "-c",
                      "sudo pacman -S --needed \"$@\"; printf '\\npress Enter to close'; read -r _", "owl-install"].concat(missing),
            callback: () => runtime.checkRequires()
        });
    }
}
