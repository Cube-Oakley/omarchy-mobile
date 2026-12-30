//@ pragma IconTheme Yaru
// App icons come from Yaru (the pragma above), as on desktop Omarchy; its app
// icons are the same in every colour variant.
import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import Quickshell
import Quickshell.Io
import Quickshell.Wayland
import Quickshell.Hyprland
import Quickshell.Services.Notifications
import "owl" as Owl

ShellRoot {
    id: root
    // The first child, and it must stay first: on a reload Quickshell pairs
    // the shell's children with the old ones by position, and a lock that is
    // not paired with its predecessor aborts the shell (LockScreen.qml).
    LockScreen {
        id: lockScreen
        reloadableId: "omarchy-mobile-lockscreen"
        prefs: root.prefsData
        screenOn: root.screenLit
        dark: root.screenDark
        ambient: MobileStatus.ambient
        onKeyboardRequested: show => root.keyboard(show ? "show" : "hide")
    }
    property string page: ""
    property string startupError: ""
    property string lastDispatch: ""
    property bool openLanded: false
    property bool openingCard: false
    property string keyboardError: ""
    property var keyboardQueue: []
    property var keyboardLayer: null
    // Alphabetical, so an app stays where it was found. Android apps
    // (Waydroid's waydroid.PACKAGE entries) only once chosen in Settings >
    // Apps, which marks the entry; Waydroid's own full-Android window is left
    // out, since each Android app opens as its own window.
    // Desktop tools installed with libraries the phone needs (avahi,
    // v4l-utils): of no use in a phone's drawer.
    readonly property var hiddenApps: ["avahi-discover", "bssh", "bvnc", "qv4l2", "qvidcap"]
    property var apps: DesktopEntries.applications.values.filter(app => app.command.length > 0
            && (app.id.startsWith("waydroid.") ? app.categories.indexOf("X-Omarchy-Mobile-Shown") >= 0
                                               : !app.noDisplay && app.id !== "Waydroid"
                                                 && hiddenApps.indexOf(app.id) < 0))
        .sort((a, b) => (a.name || "").toLowerCase().localeCompare((b.name || "").toLowerCase()))
    // The drawer's search (omalauncher's bar filters apps the same way): by
    // name or id, words in any order.
    property string appQuery: ""
    property bool appSearching: false
    // A panel picked for the swipe up (owl 11): omalauncher's style.toml
    // names one with gestures.swipe-up ("drawer.owl", its own drawer is one),
    // and the drawer is then that file, the search its prompt bar (query,
    // enter, onSubmit). Without one, or one that doesn't compile, the
    // drawer is the shell's own.
    readonly property string owlWidgets: (Quickshell.env("XDG_CONFIG_HOME") || Quickshell.env("HOME") + "/.config") + "/omalauncher/widgets"
    readonly property string owlShipped: (Quickshell.env("XDG_DATA_HOME") || Quickshell.env("HOME") + "/.local/share") + "/omarchy-mobile/owl-widgets"
    property string drawerPanelName: ""
    FileView {
        path: (Quickshell.env("XDG_CONFIG_HOME") || Quickshell.env("HOME") + "/.config") + "/omalauncher/style.toml"
        watchChanges: true
        printErrors: false
        onFileChanged: reload()
        onLoaded: {
            // gestures.swipe-up = "x.owl", or swipe-up = "x.owl" under [gestures].
            let section = "", name = "";
            for (const raw of text().split("\n")) {
                const line = raw.replace(/#.*$/, "").trim();
                const header = /^\[([^\]]+)\]$/.exec(line);
                if (header) { section = header[1].trim(); continue; }
                const pair = /^([A-Za-z0-9_.-]+)\s*=\s*"([^"]*)"$/.exec(line);
                if (!pair) continue;
                const key = section ? section + "." + pair[1] : pair[1];
                if (key === "gestures.swipe-up") name = pair[2];
            }
            root.drawerPanelName = /^[A-Za-z0-9_.-]+\.owl$/.test(name) ? name : "";
        }
        onLoadFailed: root.drawerPanelName = ""
    }
    property string drawerPanelPath: ""
    Binding { target: home; property: "drawerPanel"; value: root.drawerPanelName }
    onDrawerPanelNameChanged: findDrawerPanel()
    function findDrawerPanel() {
        if (!drawerPanelName) { drawerPanelPath = ""; return; }
        drawerPanelProbe.command = ["sh", "-c", 'for f in "$1/$3" "$2/$3"; do [ -f "$f" ] && { echo "$f"; exit 0; }; done',
                                    "owl-panel", owlWidgets, owlShipped, drawerPanelName];
        drawerPanelProbe.running = true;
    }
    Process {
        id: drawerPanelProbe
        stdout: StdioCollector { onStreamFinished: root.drawerPanelPath = this.text.trim() }
    }
    readonly property var homeScreen: home
    // The panel's runtime and view, made only while one is picked.
    readonly property var panelRuntime: panelLoader.item ? panelLoader.item.runtime : null
    readonly property bool drawerPanelActive: drawerPanelPath !== "" && !!panelRuntime && !!panelRuntime.program
        && panelRuntime.program.kind === "panel" && panelRuntime.error === ""
    readonly property var shownApps: {
        const words = appQuery.toLowerCase().split(/\s+/).filter(word => word.length > 0);
        if (words.length === 0) return apps;
        return apps.filter(app => {
            const text = ((app.name || "") + " " + (app.id || "") + " " + (app.genericName || "")).toLowerCase();
            return words.every(word => text.indexOf(word) >= 0);
        });
    }
    // The framed style splits the drawer as omalauncher does: Linux apps,
    // then Android ones.
    readonly property var shownLinuxApps: shownApps.filter(app => !app.id.startsWith("waydroid."))
    readonly property var shownAndroidApps: shownApps.filter(app => app.id.startsWith("waydroid."))
    // The field in use: the framed style keeps it fixed in the drawer's
    // header, the classic one at the top of the list.
    readonly property Item searchField: MobileTheme.framed ? headerSearch : appSearch
    readonly property var wispApp: apps.find(app => app.id === "wisp") || null
    // Who the bar's sentences go to, chosen on the home screen (Layout →
    // Ask), as omalauncher lets its agent be changed (owner, October 19):
    // Wisp on the phone, or a web agent in its own web app, the question in
    // the address (grok.com/?q=...), as their search-engine links take it.
    readonly property var agentChoices: [
        { id: "wisp", name: "Wisp" },
        { id: "grok", name: "Grok", url: "https://grok.com/?q=%s" },
        { id: "chatgpt", name: "ChatGPT", url: "https://chatgpt.com/?q=%s" },
        { id: "claude", name: "Claude", url: "https://claude.ai/new?q=%s" },
        { id: "perplexity", name: "Perplexity", url: "https://www.perplexity.ai/search?q=%s" }
    ]
    readonly property bool browserInstalled: apps.some(app => app.id === "omarchy-mobile-browser")
    readonly property var agents: agentChoices.filter(agent => agent.url ? browserInstalled : wispApp !== null)
    readonly property var agent: agents.find(agent => agent.id === home.layout.agent) || agents[0] || null
    function askAgent(text) {
        if (!agent) return;
        if (agent.url) askWeb(agent, text); else askWisp(text);
    }
    // A web agent's question: its web app opens at the address (a running
    // one takes it in a new tab and comes forward itself).
    function askWeb(agent, text) {
        text = text.trim();
        if (!text) return;
        const url = agent.url.replace("%s", encodeURIComponent(text));
        const host = url.split("/")[2].replace(/^www\./, "");
        const id = "omarchy-mobile-webapp-" + host.replace(/[^a-z0-9]+/g, "-");
        const command = [Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-browser", "--app", url];
        if (focusApp(id)) {
            closeDrawer();
            Quickshell.execDetached(command);
            return;
        }
        const entry = apps.find(app => app.id === id);
        launch({ id: id, name: agent.name, command: command }, searchField, entry && entry.icon ? Quickshell.iconPath(entry.icon, true) : "");
    }
    function endAppSearch() {
        if (appSearching && !keyboardAwayForClose) keyboard("hide");
        keyboardAwayForClose = false;
        appSearching = false;
        appSearch.text = "";
        headerSearch.text = "";
        appQuery = "";
    }
    // As omalauncher's drawer: once open it is ready to type (the search
    // field focused, the keyboard up), and leaving it, however it closes,
    // puts the keyboard away (owner, October 19).
    readonly property bool drawerSettledOpen: page === "apps" && (motion.settledOpen || motion.opening)
    // The keyboard's room in the drawer, kept from the moment it opens and
    // while it closes, so the apps never show where the keyboard comes and
    // then get covered (they flashed under it, October 20). Its height as
    // last seen there; a Back that put the keyboard away gives the room up.
    property real drawerKeyboardHeight: 348
    property bool drawerKeyboardDismissed: false
    onKeyboardLayerChanged: if (keyboardLayer && page === "apps" && !drawerKeyboardDismissed) drawerKeyboardHeight = keyboardLayer.h
    readonly property real drawerKeyboardRoom: keyboardLayer ? keyboardLayer.h
        : page === "apps" && !drawerKeyboardDismissed ? drawerKeyboardHeight : 0
    // The keyboard leaves as soon as a close begins (a pull down, the motion
    // back), not once the drawer is gone: it hung over home and then
    // vanished (owner, October 19). A pull let go of brings it back.
    property bool keyboardAwayForClose: false
    onDrawerSettledOpenChanged: {
        if (drawerSettledOpen) {
            if (!appSearching) startSearch();
            else if (keyboardAwayForClose) {
                keyboardAwayForClose = false;
                keyboard("show-text");
            }
        } else if (page === "apps" && appSearching && !keyboardAwayForClose) {
            keyboardAwayForClose = true;
            keyboard("hide");
        }
    }
    onPageChanged: {
        if (page !== "apps" && appSearching) endAppSearch();
        if (page === "apps") drawerKeyboardDismissed = false;
    }
    // The drawer, typing: from the home screen's bar.
    function startSearch() {
        // Not while the drawer is already on its way open (it asks for the
        // search itself then): restarting that motion was a binding loop.
        if (page !== "apps" || (motion.progress === 0 && !motion.opening)) showPage("apps");
        appSearching = true;
        drawerKeyboardDismissed = false;
        searchField.forceActiveFocus(Qt.MouseFocusReason);
        // The plain keyboard: over a terminal (kitty behind the drawer) the
        // keyboard's own guess would add the terminal keys.
        keyboard("show-text");
    }
    // Enter: the first app that matches; with none (a sentence, say), the
    // words go to the agent.
    function searchAccepted() {
        // A panel's onSubmit, with what's typed; without one Enter does what the bar does.
        const handlers = drawerPanelActive && panelRuntime.tree ? panelRuntime.tree.handlers || {} : {};
        if (handlers.onSubmit) { panelRuntime.dispatch(handlers.onSubmit, [appQuery]); return; }
        const first = shownApps[0];
        if (first) launch(first, searchField, "");
        else if (agent && appQuery.trim()) askAgent(appQuery);
    }
    // A question for Wisp, the phone's assistant: left where Wisp picks it
    // up (it starts a new chat with it, open or not), then Wisp comes up.
    function askWisp(text) {
        text = text.trim();
        if (!text || !wispApp) return;
        wispHandoff.command = ["sh", "-c", 'mkdir -p "$(dirname "$1")" && printf "%s\\n" "$2" > "$1"', "sh",
                               (Quickshell.env("XDG_CACHE_HOME") || Quickshell.env("HOME") + "/.cache")
                               + "/omarchy-mobile/wisp-ask.txt", text];
        wispHandoff.running = true;
    }
    Process {
        id: wispHandoff
        onExited: (code, status) => { if (root.wispApp) root.launch(root.wispApp, root.searchField, ""); }
    }
    readonly property int workspace: Hyprland.focusedWorkspace ? Hyprland.focusedWorkspace.id : 1
    // A window that opens before Quickshell has loaded the workspace list
    // (an app started with the session) keeps a null workspace for good, and
    // the shell then treats the phone as home: no switcher card, no minimize.
    // Re-query workspaces, then windows, until every window has one.
    readonly property bool untrackedWindow: Hyprland.toplevels.values.some(w => !w.workspace)
    onUntrackedWindowChanged: if (untrackedWindow) workspaceRepair.begin()
    Timer {
        id: workspaceRepair
        property int attempts: 0
        function begin() { attempts = 0; Hyprland.refreshWorkspaces(); restart(); }
        Component.onCompleted: begin()
        interval: 250
        onTriggered: {
            Hyprland.refreshToplevels();
            if (root.untrackedWindow && ++attempts < 8) { Hyprland.refreshWorkspaces(); restart(); }
        }
    }
    function windowAddress(window) {
        if (!window) return "";
        const address = String(window.address).replace(/^0x/, "");
        return /^[0-9a-fA-F]+$/.test(address) ? "0x" + address : "";
    }
    function windowAction(window, action, extra) {
        const address = windowAddress(window);
        if (!address) return;
        const selector = 'window = "address:' + address + '"';
        dispatch(action + '({' + selector + (extra ? ', ' + extra : '') + '})');
    }
    function focusWindow(window) {
        const address = windowAddress(window);
        if (!address || !window.workspace || focusRequest.running) return;
        // Workspace 1 is the mobile foreground. Merely focusing a parked
        // workspace leaves atHome true, so the home input layer covers the app.
        const others = windowsOn(1).filter(w => windowAddress(w) !== address);
        let slot = window.workspace.id;
        if (slot === 1 && others.length) {
            const used = {};
            Hyprland.toplevels.values.forEach(w => { if (w.workspace) used[w.workspace.id] = true; });
            slot = 2;
            while (used[slot]) slot++;
        }
        const lines = [];
        others.forEach(w => {
            const other = windowAddress(w);
            if (other) lines.push('dispatch hl.dsp.window.move({window="address:' + other + '", workspace=' + slot + ', follow=false})');
        });
        if (window.workspace.id !== 1)
            lines.push('dispatch hl.dsp.window.move({window="address:' + address + '", workspace=1, follow=false})');
        lines.push("dispatch hl.dsp.focus({workspace=1})");
        lines.push('dispatch hl.dsp.focus({window="address:' + address + '"})');
        focusRequest.command = ["hyprctl", "--batch", lines.join("; ")];
        console.log("MOBILE_FOCUS " + address + " workspace=1");
        focusRequest.running = true;
    }
    Process {
        id: focusRequest
        stdout: StdioCollector {}
        stderr: StdioCollector {}
        onExited: (code, status) => {
            Hyprland.refreshWorkspaces();
            Hyprland.refreshToplevels();
            // Dismiss on a clean exit. hyprctl often prints nothing or an extra
            // token after a successful batch; requiring every word to be "ok"
            // left the switcher up after the app had already focused.
            const output = (stdout.text + " " + stderr.text).trim();
            if (!root.openingCard) {
                if (code === 0) root.closeDrawer();
                else root.startupError = "Could not focus that window";
                return;
            }
            if (code === 0) {
                root.startupError = "";
                if (output && output.split(/\s+/).some(word => word !== "ok"))
                    console.warn("MOBILE_FOCUS_NOTE " + output);
                root.openLanded = true;
                root.tryReveal();
            } else {
                root.openingCard = false;
                root.openLanded = false;
                overview.cancelExpand();
                root.startupError = "Could not open that app";
                console.warn("MOBILE_FOCUS_FAILED " + output + " :: " + root.lastDispatch);
            }
        }
    }

    // Over Hyprland's socket: starting hyprctl forked the whole shell on the
    // UI thread, a dropped frame as a closed card finished flying off.
    function dispatch(action) {
        Hyprland.dispatch(action);
    }
    function keyboard(action) {
        keyboardQueue = keyboardQueue.concat([action]);
        runKeyboardRequest();
    }
    function runKeyboardRequest() {
        if (keyboardRequest.running || keyboardQueue.length === 0) return;
        const action = keyboardQueue[0];
        keyboardQueue = keyboardQueue.slice(1);
        keyboardRequest.command = [Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-keyboard", action];
        keyboardRequest.running = true;
    }
    Process {
        id: keyboardRequest
        stderr: StdioCollector {}
        onExited: (code, status) => {
            root.keyboardError = code === 0 ? "" : "Keyboard failed to start";
            if (code !== 0) console.warn("MOBILE_KEYBOARD_FAILED exit=" + code + " " + stderr.text.trim());
            Qt.callLater(root.runKeyboardRequest);
        }
    }
    DrawerMotion {
        id: motion
        travel: drawer.height
        onClosed: root.page = ""
    }
    property bool clearing: false
    // What decides where touches go, for the IPC and the stuck check.
    function inputState() {
        return {
            page: page, progress: motion.progress, dragging: motion.dragging, moving: motion.moving,
            launchT: launchZoom.t, launchFade: launchZoom.fade, grow: growAnim.running, fade: fadeAnim.running,
            clearing: clearing, homeDrag: homeDrag.active, shade: shade.opened, atHome: atHome,
            parked: parkedGesture, fromApp: gestureFromApp, closesSwitcher: gestureClosesSwitcher,
            edge: navEdge.dragActive, edgeTracking: navEdge.tracking,
            back: backSwipe.down || backSwipe.pressed || backSwipe.tracking, keyboard: !!keyboardLayer,
            openingCard: openingCard
        };
    }
    function closeDrawer() {
        shellActedAt = Date.now();
        endAppSearch();
        root.page = "";
        motion.dismiss();
        // Present one transparent frame. Otherwise the next open can show
        // the previous switcher image for a frame before Qt draws the new one.
        clearing = true;
        clearFrame.restart();
    }
    Timer { id: clearFrame; interval: 32; onTriggered: root.clearing = false }
    readonly property bool atHome: !Hyprland.toplevels.values.some(w => w.workspace && w.workspace.id === 1)
    // Each open app keeps a workspace of its own from 2 up, as many as are
    // open. A cap of 8 (the device's workspaceCount) left a ninth app on
    // workspace 1 with nowhere to park: it stayed behind the home screen,
    // or the next app opened beside it (October 4).
    readonly property int workspaceLimit: 64
    function windowsOn(id) {
        return Hyprland.toplevels.values.filter(w => w.workspace && w.workspace.id === id);
    }
    function foregroundApp() {
        const tops = Hyprland.toplevels.values;
        for (let i = 0; i < tops.length; i++) {
            const window = tops[i];
            if (window.workspace && window.workspace.id === 1) return true;
        }
        return false;
    }
    // An Android text field took focus: Android shows the keyboard bridge
    // (devices/pixel7pro/waydroid/keyboard-bridge), which says so in
    // Android's log; Waydroid's watcher (waydroid-container.sh) writes it to
    // $XDG_RUNTIME_DIR/omarchy-mobile/android-keyboard. The phone's keyboard
    // follows it while an Android app is in front: leaving the app with a
    // field still focused hides it, and coming back brings it back.
    readonly property bool androidInFront: Hyprland.toplevels.values.some(w => w.workspace && w.workspace.id === 1
                                                                          && isAndroidWindow(w))
    property bool androidKeyboardShown: false
    // Made first (with the volume keys' files below), as a watch needs the
    // file: Waydroid usually starts long after the shell, and a watch set on
    // a file not there yet never saw it appear (October 19: no keyboard in
    // WhatsApp's or Signal's sign-up).
    FileView {
        id: androidKeyboardFile
        watchChanges: true
        printErrors: false
        onFileChanged: reload()
        onLoaded: root.androidKeyboardShown = text().trim() === "shown"
        onLoadFailed: root.androidKeyboardShown = false
    }
    readonly property bool androidWantsKeyboard: androidKeyboardShown && androidInFront
    // The phone's keyboard stands in for Android's while nothing covers the
    // app: the shade, the drawer and the lock screen hide it, and when they
    // go it comes back if Android still has its keyboard up. Following
    // androidWantsKeyboard alone, it stayed hidden after a reply from the
    // shade, and Android's keyboard space was left black and dead (October 7).
    readonly property bool androidKeyboardUp: androidWantsKeyboard && !shade.opened && page === ""
                                              && !lockScreen.locked
    onAndroidKeyboardUpChanged: keyboard(androidKeyboardUp ? "show" : "hide")
    // Android's screen is on only while an Android app is in front of a lit,
    // unlocked screen. Otherwise every Android app is in Android's
    // background, so it notifies (an app Android thinks is on screen does
    // not), and Android dozes. The watcher runs the request (Android's power
    // keys) as root; a request with no watcher reading is dropped after 2 s.
    // A launch wakes it too, for a few seconds: Android draws nothing while
    // asleep, so an app started then never got a window to bring to front.
    readonly property bool androidAwake: (androidInFront || androidLaunching.running) && screenLit && !lockScreen.locked
    Timer { id: androidLaunching; interval: 10000 }
    onAndroidInFrontChanged: if (androidInFront) androidLaunching.stop()
    // An Android app that leaves the screen with its keyboard up closes the
    // keyboard first (the bridge's HideReceiver, never Back, which could
    // reach the app), so it lays itself out at full height again: the
    // switcher's card showed it squeezed above an empty keyboard space, as
    // Android kept its last frame. The home and switcher gesture asks at its
    // start, while the card's picture is still live (overview.holdLive);
    // Android's sleep asks too, for any other way out, and sleeps a moment
    // later.
    function hideAndroidKeyboard() {
        if (!androidKeyboardShown) return;
        androidPower("hide-keyboard");
        overview.holdLive();
    }
    onAndroidAwakeChanged: {
        if (androidAwake) { androidSleep.stop(); androidPower("awake"); }
        else androidSleep.restart();
    }
    // The blank screen Android shows before it sleeps (keyboard-bridge's
    // SleepActivity) keeps its window out of sight on special:android-input:
    // closing it after each wake made the next sleep map a new one, and
    // Hyprland's refocus then flashed the app just left over home.
    // Going to sleep waits a moment: a switch between two Android apps
    // leaves workspace 1 empty for a few frames.
    Timer {
        id: androidSleep; interval: 1500
        onTriggered: {
            if (root.androidAwake) return;
            if (root.androidKeyboardShown) { root.hideAndroidKeyboard(); androidSleepAfterHide.restart(); }
            else root.androidPower("asleep");
        }
    }
    Timer { id: androidSleepAfterHide; interval: 600; onTriggered: if (!root.androidAwake) root.androidPower("asleep") }
    function androidPower(state) {
        const fifo = Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile/android-power";
        Quickshell.execDetached(["sh", "-c", "[ -p \"$1\" ] && timeout 2 sh -c 'printf \"%s\\n\" \"$2\" > \"$1\"' power \"$1\" \"$2\"",
                                 "android-power", fifo, state]);
        console.log("MOBILE_ANDROID " + state);
    }
    // notification("open" | "dismiss", key) from an OWL widget or face on
    // home: one of the notification server's, by its id.
    function owlNotification(command, key) {
        const notification = shade.notificationValues.slice().find(item => String(item.id) === key);
        if (!notification) return;
        if (command === "dismiss") notification.dismiss();
        else if (command === "open" && !openNotification(notification)) shade.open();
    }
    // A tapped notification opens its app, as on Android: its "default"
    // action when it has one (an Android app's own: Waydroid's bridge fires
    // the notification's intent, which opens the conversation), else the app
    // of its desktop entry. An Android app's window comes forward, and
    // Android is woken to draw it.
    function openNotification(notification) {
        if (!notification) return false;
        const entry = String(notification.desktopEntry || "");
        const open = (notification.actions || []).find(a => a.identifier === "default");
        const app = apps.find(item => item.id === entry || item.id === entry + ".desktop");
        if (!open && !app) return false;
        closeDrawer();
        shade.close();
        raiseWantedAt = Date.now();
        if (entry.startsWith("waydroid.")) {
            androidLaunching.restart();
            launchedId = entry;
            launchedAt = Date.now();
            if (open) open.invoke();
            if (!focusApp(entry) && !open && app) launch(app);
        } else if (open) open.invoke();
        else launch(app);
        console.log("MOBILE_NOTIFICATION_OPEN " + entry);
        return true;
    }
    // A reply typed in the shade for an Android app's notification: the
    // watcher has keyboard-bridge's ReplyService fill in the notification's
    // reply action (title and text in base64, one FIFO line).
    function androidReply(notification, text) {
        const fifo = Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile/android-power";
        const entry = String(notification.desktopEntry || "");
        Quickshell.execDetached(["sh", "-c",
            "[ -p \"$1\" ] && line=\"reply $2 $(printf %s \"$3\" | base64 -w0) $(printf %s \"$4\" | base64 -w0)\" && " +
            "timeout 2 sh -c 'printf \"%s\\n\" \"$2\" > \"$1\"' reply \"$1\" \"$line\"",
            // An empty title would leave a field empty in the line; a space
            // matches no notification, so only a lone one is answered.
            "android-reply", fifo, entry.replace(/^waydroid\./, ""), notification.summary || " ", text]);
        console.log("MOBILE_ANDROID_REPLY " + entry);
    }
    function requestBack() {
        // As on Android, Back with the keyboard up puts the keyboard away
        // first, for an app, the drawer's search or a field on home (a
        // terminal tile keeps its keys: a tap on it brings the keyboard back).
        if (keyboardLayer !== null) {
            if (androidWantsKeyboard) hideAndroidKeyboard();
            else keyboard("hide");
            if (page === "apps") drawerKeyboardDismissed = true;
            console.log("MOBILE_BACK keyboard");
            return;
        }
        if (page !== "" || shade.opened) return;
        // At home Back closes an OWL widget's screen, if one is open.
        if (!foregroundApp()) {
            if (home.back()) console.log("MOBILE_BACK home");
            return;
        }
        // Android apps (Waydroid's waydroid.PACKAGE windows) get the evdev
        // Back key (158), which Android's Generic.kl maps to BACK. It is held
        // briefly: Android ignored a press and release sent together, and
        // Escape, which only falls back to BACK, some apps keep for themselves.
        // A new window's lastIpcObject is empty until the next refresh.
        const android = Hyprland.toplevels.values.some(w => w.workspace && w.workspace.id === 1
            && String((w.wayland && w.wayland.appId) || (w.lastIpcObject && w.lastIpcObject.class) || "")
                .startsWith("waydroid."));
        if (android) {
            androidBack();
            console.log("MOBILE_BACK android");
            return;
        }
        const runtime = Quickshell.env("XDG_RUNTIME_DIR") || "/tmp";
        Quickshell.execDetached(["sh", "-c", "mkdir -p \"$1\" && printf '%s\\n' \"$(date +%s%N)\" > \"$1/back\"", "omarchy-back", runtime + "/omarchy-mobile"]);
        console.log("MOBILE_BACK");
    }
    function androidBack() {
        Quickshell.execDetached(["sh", "-c", "{ echo 'down 158'; sleep 0.08; echo 'up 158'; } | \"$1\"", "omarchy-back",
                                 Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-vkbd"]);
    }
    function beginDrawer(name) {
        shade.close();
        if (page !== name) { motion.begin(); motion.progress = 0; page = name; }
        keyboard("hide"); motion.begin();
    }
    property bool parkedGesture: false
    property var parkedAddresses: []
    property bool gestureFromApp: false
    // Set only when the finger goes down while the switcher is already open.
    // The gesture that opens the switcher also sets page to spaces, so the
    // release check cannot use the page alone.
    property bool gestureClosesSwitcher: false
    // Over a widget's full screen the swipe closes it, as from an app it goes
    // home: the drawer stays shut (owner, October 22).
    property bool gestureClosesScreen: false
    function edgeStarted() {
        gestureClosesSwitcher = page === "spaces";
        if (gestureClosesSwitcher) return;
        gestureClosesScreen = atHome && page === "" && home.openScreens.length > 0;
        if (gestureClosesScreen) return;
        parkedGesture = false;
        parkedAddresses = [];
        gestureFromApp = !atHome;
        if (atHome) return;
        if (androidWantsKeyboard) hideAndroidKeyboard();
        overview.touchWindows(windowsOn(1));
        overview.capturing = false;
        beginDrawer("spaces");
        if (overview.frontReady) schedulePark();
    }
    Timer { id: parkHold; interval: 48; onTriggered: root.parkForeground() }
    function schedulePark() {
        if (!gestureFromApp || parkedGesture) return;
        parkHold.restart();
    }
    function parkForeground() {
        if (parkedGesture || atHome) return;
        const command = goHome();
        if (!command || command === "stay") return;
        parkedGesture = true;
        Quickshell.execDetached(command);
    }
    function edgeHeld() {
        if (gestureClosesSwitcher || gestureClosesScreen) return;
        overview.capturing = true;
        overview.browse = 0;
        const opening = page !== "spaces";
        if (opening) beginDrawer("spaces");
        if (!gestureFromApp) {
            // From home, the backdrop dims in while the cards grow and fade in
            // (the minimize animation reversed), with one easing and duration.
            // animateTo() also ends the drag beginDrawer() started, so finger
            // jitter while held cannot pull the switcher back to the finger.
            // Releasing calls this again; the reveal is already running then.
            if (opening) {
                motion.progress = 0;
                overview.revealFromHome(210);
                motion.animateTo(1);
            }
        } else {
            overview.home = 0;
            motion.animateTo(1);
        }
        if (gestureFromApp && overview.frontReady) schedulePark();
    }
    function edgeReleased(distance, velocity, held) {
        if (gestureClosesSwitcher) {
            gestureClosesSwitcher = false;
            if (!held && distance >= 48) closeDrawer();
            return;
        }
        if (gestureClosesScreen) {
            gestureClosesScreen = false;
            if (!held && distance >= 48) home.back();
            return;
        }
        if (held) { edgeHeld(); return; }
        if (!gestureFromApp) {
            if (distance < 64) return;
            beginDrawer("apps");
            motion.animateTo(1);
            return;
        }
        if (distance < 48 && motion.progress < 0.2) { parkHold.stop(); restoreForeground(); closeDrawer(); return; }
        // The app in front: parked already by this swipe, or still on 1.
        const front = (parkedGesture ? Hyprland.toplevels.values.filter(w => parkedAddresses.indexOf(windowAddress(w)) >= 0)
                                     : windowsOn(1)).filter(w => !isFloating(w));
        parkForeground();
        const closing = closeIntoIcon(front);
        // The switcher closes once the app has landed in its icon (onShrunk):
        // its teardown on the GUI thread stalled the close's first frames
        // (October 21, 148 ms). Meanwhile home shows and the switcher is
        // clear (closingIntoIcon), its cards gone (home progress 2).
        if (closing) overview.home = 2;
        else overview.minimizeHome(animations === "off" ? 0 : Math.round(260 * (animations === "fast" ? 0.6 : 1) * motionSlow));
    }
    function goHome() {
        shellActedAt = Date.now();
        const home = windowsOn(1);
        if (home.length === 0) { dispatch("hl.dsp.focus({workspace = 1})"); return; }
        const used = {};
        Hyprland.toplevels.values.forEach(w => { if (w.workspace) used[w.workspace.id] = true; });
        let slot = 0;
        for (let i = 2; i <= workspaceLimit; i++) if (!used[i]) { slot = i; break; }
        if (!slot) { motion.animateTo(1); return "stay"; }
        const commands = home.map(w => {
            const address = windowAddress(w);
            return address ? 'dispatch hl.dsp.window.move({window = "address:' + address + '", workspace = ' + slot + ', follow = false})' : "";
        }).filter(Boolean);
        commands.push("dispatch hl.dsp.focus({workspace = 1})");
        overview.touchWindows(home);
        noteSnapshots(home);
        parkedAddresses = home.map(windowAddress).filter(Boolean);
        parkedSlot = slot;
        console.log("MOBILE_HOME slot=" + slot);
        return ["hyprctl", "--batch", commands.join("; ")];
    }
    property int parkedSlot: 0
    // An app on a parked workspace that takes the focus by itself (Settings
    // shown again while parked, an app raising itself) makes Hyprland go to
    // that workspace, where the shell does not treat it as the open app: the
    // next app opened lands there too, and a swipe opens the drawer over it.
    // It comes forward to workspace 1 instead, as from the switcher; focus left
    // on an empty parked workspace goes back to 1. While a switch, a home move
    // or a gesture moves windows itself it waits (up to 3 s), then looks
    // again: it gave up at once before, and a home swipe's parking counted as
    // under way until the next swipe, so an app that took the focus at home
    // after one stayed in sight with the shell at home, the drawer opening
    // over it (October 21: WhatsApp, raised by Android woken to start Signal).
    // Not every such focus is an app's: when the shell's drawer closes as it
    // launches an app, or Android wakes to start one, Hyprland hands the focus
    // back to the app used last, parked. Brought forward, that opened X for
    // the test dashboard (October 21). So during a launch, and just after the shell's own
    // moves, the focus goes back to 1 instead (where the launched app opens),
    // unless the window is the launched app's or a raise was asked for (a
    // tapped notification, Settings opened again: raiseWantedAt).
    property double shellActedAt: 0
    property double raiseWantedAt: 0
    Connections {
        target: Hyprland
        function onFocusedWorkspaceChanged() { pullForward.waits = 0; pullForward.restart(); }
    }
    Timer {
        id: pullForward
        interval: 150
        property int waits: 0
        onTriggered: root.bringForward()
    }
    function bringForward() {
        const workspace = Hyprland.focusedWorkspace;
        if (!workspace || workspace.id === 1)
            return;
        if (focusRequest.running || homeRequest.running || root.openingCard
                || (root.parkedGesture && root.page !== "")) {
            if (pullForward.waits++ < 20) pullForward.restart();
            return;
        }
        const incoming = windowsOn(workspace.id);
        const now = Date.now();
        const launching = now - launchedAt < 6000;
        const wanted = now - raiseWantedAt < 5000 || (launching && incoming.some(w => windowClass(w) === launchedId));
        if (!wanted && (launching || now - shellActedAt < 1500)) {
            console.log("MOBILE_FORWARD back " + workspace.id);
            dispatch("hl.dsp.focus({workspace = 1})");
            return;
        }
        const lines = ["dispatch hl.dsp.focus({workspace=1})"];
        windowsOn(1).forEach(w => {
            const address = windowAddress(w);
            if (address) lines.push('dispatch hl.dsp.window.move({window = "address:' + address + '", workspace = ' + workspace.id + ', follow = false})');
        });
        incoming.forEach(w => {
            const address = windowAddress(w);
            if (address) lines.push('dispatch hl.dsp.window.move({window = "address:' + address + '", workspace = 1, follow = false})');
        });
        const first = incoming.length ? windowAddress(incoming[0]) : "";
        if (first) lines.push('dispatch hl.dsp.focus({window="address:' + first + '"})');
        console.log("MOBILE_FORWARD " + workspace.id + " " + incoming.length);
        Quickshell.execDetached(["hyprctl", "--batch", lines.join("; ")]);
    }
    function restoreForeground() {
        if (!parkedGesture || !parkedAddresses.length) return;
        // A window that opened on 1 meanwhile (started from outside the
        // shell, or an incoming call) is the open app now. Moving the parked
        // one back would tile the two into one card, and closing that card
        // closed both.
        if (windowsOn(1).some(w => parkedAddresses.indexOf(windowAddress(w)) < 0)) {
            parkedGesture = false;
            return;
        }
        const lines =parkedAddresses.map(address => 'dispatch hl.dsp.window.move({window = "address:' + address + '", workspace = 1, follow = false})');
        lines.push("dispatch hl.dsp.focus({workspace = 1})");
        if (parkedAddresses[0]) lines.push('dispatch hl.dsp.focus({window="address:' + parkedAddresses[0] + '"})');
        parkedGesture = false;
        Quickshell.execDetached(["hyprctl", "--batch", lines.join("; ")]);
    }
    function finishHome() {
        if (page !== "spaces") return;
        if (parkedGesture) { closeDrawer(); return; }
        const command = goHome();
        if (command === "stay") return;
        if (!command) { closeDrawer(); return; }
        if (homeRequest.running) return;
        homeRequest.command = command;
        homeRequest.running = true;
    }
    Process {
        id: homeRequest
        stdout: StdioCollector {}
        stderr: StdioCollector {}
        onExited: root.closeDrawer()
    }
    function tryReveal() {
        if (!openingCard || !openLanded || overview.lift < 0.98) return;
        revealHold.restart();
    }
    Timer {
        id: revealHold
        interval: 48
        onTriggered: root.finishReveal()
    }
    function finishReveal() {
        if (!openingCard || !openLanded || overview.lift < 0.98) return;
        openingCard = false;
        openLanded = false;
        closeDrawer();
        overview.expandingId = 0;
        overview.lift = 0;
        overview.syncCards();
    }
    function cardWindows(id) {
        const cards = overview.cardsModel || [];
        for (let i = 0; i < cards.length; i++)
            if (cards[i].id === id && cards[i].windows && cards[i].windows.length)
                return cards[i].windows;
        return windowsOn(id);
    }
    function openGroup(id) {
        if (focusRequest.running || overview.expandingId) return;
        const incoming = cardWindows(id);
        if (!incoming.length) {
            console.warn("MOBILE_OPEN empty " + id);
            startupError = "That app is no longer open";
            return;
        }
        const lines = ["dispatch hl.dsp.focus({workspace=1})"];
        const wanted = {};
        incoming.forEach(w => { const address = windowAddress(w); if (address) wanted[address] = true; });
        const slot = incoming[0] && incoming[0].workspace ? incoming[0].workspace.id : id;
        if (slot !== 1) {
            windowsOn(1).forEach(w => {
                const address = windowAddress(w);
                if (address && !wanted[address]) lines.push('dispatch hl.dsp.window.move({window = "address:' + address + '", workspace = ' + slot + ', follow = false})');
            });
            incoming.forEach(w => {
                const address = windowAddress(w);
                if (address) lines.push('dispatch hl.dsp.window.move({window = "address:' + address + '", workspace = 1, follow = false})');
            });
        }
        const first = windowAddress(incoming[0]);
        if (first) lines.push('dispatch hl.dsp.focus({window="address:' + first + '"})');
        lastDispatch = lines.join("; ");
        openLanded = false;
        openingCard = true;
        // Expand first: touching reorders the cards, and a reorder outside an
        // expand rebuilds every card, blanking their pictures mid-animation.
        overview.expandCard(id);
        overview.touchWindows(incoming);
        focusRequest.command = ["hyprctl", "--batch", lastDispatch];
        focusRequest.running = true;
        console.log("MOBILE_OPEN " + id + " " + first);
    }
    function closeGroup(id) {
        cardWindows(id).forEach(w => windowAction(w, "hl.dsp.window.close", ""));
    }
    function tileGroups(source, target) {
        const moving = windowsOn(source);
        const staying = windowsOn(target);
        if (moving.concat(staying).some(isAndroidWindow)) {
            console.log("MOBILE_TILE refused: Android");
            return;
        }
        moving.forEach(w => windowAction(w, "hl.dsp.window.move", "workspace = " + target + ", follow = false"));
        overview.touchWindows(moving.concat(staying));
    }
    // Android apps never share a workspace (October 6). Waydroid sizes its
    // one display from its windows: two Android windows tiled in front shrank
    // it and grew it back, Android hung in the display change (no Android
    // window closed any more), and its watchdog's restart left it with no
    // network. Its hwcomposer now keeps the display's first size
    // (devices/pixel7pro/waydroid/patch-hwc-hotplug.py), so a tiled Android
    // window would only show cut off, and the shell keeps them apart anyway.
    // Waydroid opens an app's window by itself, on the workspace in front,
    // when that app comes to the front of Android: a new Android window stays
    // in front, unless the shell has just launched an app. Since October 7
    // no two windows share a workspace (separateWindows below).
    function windowClass(window) {
        return String((window.wayland && window.wayland.appId)
                      || (window.lastIpcObject && window.lastIpcObject.class)
                      || openedClasses[windowAddress(window)] || "");
    }
    function isAndroidWindow(window) {
        const id = windowClass(window);
        return id.startsWith("waydroid.") && id !== "waydroid.InputMethod";
    }
    property string launchedId: ""
    property double launchedAt: 0
    property var openedClasses: ({})
    property var openedAt: ({})
    function windowOpened(data) {
        // ADDRESS,WORKSPACE,CLASS,TITLE
        const parts = data.split(",");
        if (parts.length < 3) return;
        const address = "0x" + parts[0];
        Object.keys(openedAt).forEach(key => {
            if (Date.now() - openedAt[key] > 60000) { delete openedAt[key]; delete openedClasses[key]; }
        });
        openedClasses[address] = parts[2];
        openedAt[address] = Date.now();
        // Android's blank sleep screen maps out of sight without focus, and
        // Hyprland then focused the window focused before, at home the
        // Android app just parked: its workspace became the active one, and
        // the next app opened there. Workspace 1 stays the foreground.
        if (parts[2] === "waydroid.org.omarchy.mobile.keyboard") dispatch("hl.dsp.focus({workspace = 1})");
        separateCheck.restart();
    }
    Timer {
        id: separateCheck
        // Closed windows' last frames come and go in tens of ms.
        interval: 400
        property int waits: 0
        onTriggered: root.separateWindows()
    }
    // One app on each workspace (October 7): the phone shows one app at a
    // time, and windows put beside another were tiled with it: an app opened
    // over the session's terminal, Calculator and a terminal parked together,
    // an Android app opened into a quarter of the screen (Android then kept
    // that size). Every window that opens or is moved beside another goes to
    // a free workspace of its own; floating windows (dialogs) stay with their
    // app. Tiling is for later (WorkspaceOverview.tiling).
    function isFloating(window) {
        return !!(window.lastIpcObject && window.lastIpcObject.floating);
    }
    function separateWindows() {
        Hyprland.refreshToplevels();
        const used = {};
        Hyprland.toplevels.values.forEach(w => { if (w.workspace) used[w.workspace.id] = true; });
        Object.keys(used).forEach(key => {
            const id = Number(key);
            // Special workspaces (negative) hold windows kept out of sight.
            if (id < 1) return;
            const group = windowsOn(id).filter(w => windowClass(w) !== "waydroid.InputMethod" && !isFloating(w));
            if (group.length < 2) return;
            // Not while a switch or a home move is under way: they move
            // windows themselves.
            if ((focusRequest.running || homeRequest.running || openingCard) && separateCheck.waits < 10) {
                separateCheck.waits++;
                separateCheck.restart();
                return;
            }
            separateCheck.waits = 0;
            const age = w => Date.now() - (openedAt[windowAddress(w)] || 0);
            const lines = [];
            let slot = 1;
            const nextSlot = () => {
                while (++slot <= workspaceLimit) if (!used[slot]) { used[slot] = true; return slot; }
                return 0;
            };
            const place = (windows, target) => windows.forEach(w => {
                const address = windowAddress(w);
                if (address && target)
                    lines.push('dispatch hl.dsp.window.move({window = "address:' + address + '", workspace = ' + target + ', follow = false})');
            });
            // The app just launched, opened beside a parked one (the focus
            // had gone to its workspace): it comes to the front, on 1.
            const arrived = id !== 1 && launchedId && Date.now() - launchedAt < 20000
                ? group.filter(w => windowClass(w) === launchedId) : [];
            if (arrived.length) {
                windowsOn(1).forEach(w => place([w], nextSlot()));
                place(arrived, 1);
                lines.push("dispatch hl.dsp.focus({workspace = 1})");
                const first = windowAddress(arrived[0]);
                if (first) lines.push('dispatch hl.dsp.focus({window="address:' + first + '"})');
                overview.touchWindows(group);
                console.log("MOBILE_SEPARATE front " + id + " " + launchedId);
                Quickshell.execDetached(["hyprctl", "--batch", lines.join("; ")]);
                return;
            }
            // The phone's own apps all have the class org.quickshell: the
            // one launched is the one that opened since. Matched by class
            // only, a Calculator opened over an Android app was moved away,
            // and the Android app stayed in front (October 7).
            const launched = id === 1 && Date.now() - launchedAt < 20000
                ? group.filter(w => windowClass(w) === launchedId
                               || (!launchedId.startsWith("waydroid.") && !isAndroidWindow(w)
                                   && (openedAt[windowAddress(w)] || 0) >= launchedAt)) : [];
            // Android opens a window only for the app in front of it (a
            // notification's action, a link from another app): that one stays.
            const androidNew = id === 1 ? group.filter(w => isAndroidWindow(w) && age(w) <= 3000)
                                                .sort((a, b) => age(a) - age(b)) : [];
            let staying;
            if (launched.length) staying = launched;
            else if (androidNew.length) staying = [androidNew[0]];
            else {
                // In front, a window that has just opened (an app's new
                // window); elsewhere, or with none, the one there first.
                const fresh = id === 1 ? group.filter(w => age(w) <= 3000).sort((a, b) => age(a) - age(b)) : [];
                staying = fresh.length ? [fresh[0]] : [group.slice().sort((a, b) => age(b) - age(a))[0]];
            }
            const moving = group.filter(w => staying.indexOf(w) < 0);
            // Each to a free workspace of its own.
            moving.forEach(w => place([w], nextSlot()));
            if (!lines.length) return;
            if (id === 1) {
                const first = windowAddress(staying[0]);
                if (first) lines.push('dispatch hl.dsp.focus({window="address:' + first + '"})');
            }
            overview.touchWindows(group);
            console.log("MOBILE_SEPARATE " + id + " " + moving.map(windowClass).join(" "));
            Quickshell.execDetached(["hyprctl", "--batch", lines.join("; ")]);
        });
    }
    function showPage(name) {
        shade.close();
        if (page === name && motion.progress > 0) closeDrawer();
        else { page = name; keyboard("hide"); motion.animateTo(1); }
    }
    // The browser and web apps keep one window, whose app ID is their desktop
    // entry's: a second launch brings it forward, as does the browser itself
    // when another app hands it a link (the request FIFO's "focus ID").
    // Android apps too (waydroid.PACKAGE): launching one again through
    // Waydroid left its parked window tiled beside the app in front.
    function focusApp(id) {
        if (!/^(omarchy-mobile-(browser|webapp-[a-z0-9-]+)|waydroid\.[A-Za-z0-9_.]+)$/.test(id)) return false;
        const open = Hyprland.toplevels.values.find(w => (w.lastIpcObject && w.lastIpcObject.class === id)
                                                         || (w.wayland && w.wayland.appId === id));
        if (!open) return false;
        closeDrawer();
        shade.close();
        focusWindow(open);
        return true;
    }
    // Recently opened apps, newest first, for the framed home's strip (after
    // omalauncher's), kept across restarts.
    property var recentIds: []
    function noteRecent(id) {
        recentIds = [id].concat(recentIds.filter(other => other !== id)).slice(0, 8);
        recentStore.setText(JSON.stringify(recentIds) + "\n");
    }
    FileView {
        id: recentStore
        path: (Quickshell.env("XDG_STATE_HOME") || Quickshell.env("HOME") + "/.local/state") + "/omarchy-mobile/recent.json"
        printErrors: false
        atomicWrites: true
        onLoaded: {
            try {
                const ids = JSON.parse(text());
                if (Array.isArray(ids)) root.recentIds = ids.filter(id => typeof id === "string").slice(0, 8);
            } catch (e) {}
        }
    }
    // An Omarchy Mobile app (omarchy-mobile-app launch ID) already open:
    // its window, by the title it names itself with (every app's window is
    // org.quickshell). Launching it again restarted it, and the new window
    // could refuse to start while the old one was closing: a tap on a
    // running app made it go away (October 20).
    function focusOwnApp(app) {
        const command = app.command || [];
        if (command.length !== 3 || String(command[0]).split("/").pop() !== "omarchy-mobile-app" || command[1] !== "launch")
            return false;
        const open = Hyprland.toplevels.values.find(w => w.lastIpcObject && w.lastIpcObject.class === "org.quickshell"
                                                         && w.lastIpcObject.title === app.name);
        if (!open) return false;
        closeDrawer();
        shade.close();
        focusWindow(open);
        return true;
    }
    // App animations (prefs animations, Settings → Display): "normal", as
    // Android opens and closes apps; "fast"; "off", at once. motionMs gives a
    // normal duration at the chosen pace (motionSlow: tests watch them slowed,
    // mobile motionSlow N).
    readonly property string animations: ["fast", "off"].indexOf(prefsData.animations) >= 0 ? prefsData.animations : "normal"
    property real motionSlow: 1
    function motionMs(normal) {
        return animations === "off" ? 0 : Math.round(normal * (animations === "fast" ? 0.55 : 1) * motionSlow);
    }
    // The window of an app that is open: the browser's and web apps' and
    // Android's by their app ID, the phone's own (all org.quickshell) by title.
    function runningWindow(app) {
        if (/^(omarchy-mobile-(browser|webapp-[a-z0-9-]+)|waydroid\.[A-Za-z0-9_.]+)$/.test(app.id))
            return Hyprland.toplevels.values.find(w => (w.lastIpcObject && w.lastIpcObject.class === app.id)
                                                       || (w.wayland && w.wayland.appId === app.id)) || null;
        const command = app.command || [];
        if (command.length === 3 && String(command[0]).split("/").pop() === "omarchy-mobile-app" && command[1] === "launch")
            return Hyprland.toplevels.values.find(w => w.lastIpcObject && w.lastIpcObject.class === "org.quickshell"
                                                       && w.lastIpcObject.title === app.name) || null;
        return null;
    }
    // The app a window is, by the same rules.
    function appForWindow(window) {
        if (!window) return null;
        const id = windowClass(window);
        const title = window.lastIpcObject ? window.lastIpcObject.title : window.title;
        return apps.find(app => app.id === id) || (id === "org.quickshell" ? apps.find(app => app.name === title) : null) || null;
    }
    // A rect of another item, in the morph's place (the home screen's icons
    // are on another surface covering the same area).
    function morphRect(item) {
        const point = item.Window.window === appMorph.Window.window ? item.mapToItem(appMorph, 0, 0)
                                                                    : appMorph.mapFromItem(null, item.mapToItem(null, 0, 0));
        return Qt.rect(point.x, point.y, item.width, item.height);
    }
    // The last picture of each parked app, for opening it again from its
    // icon: its window's part of the switcher's screen copy (overview.warm),
    // copied on the GPU once the app is parked and the copy is still its,
    // into one of six textures (snapshotPool) kept for the most recent
    // windows still open. (Read back as images with grabToImage, each was
    // 2160x4752 and about 250 MB of buffers made and freed, freed in the
    // middle of the next animation, October 21.)
    property var snapshots: ({})
    property var snapshotPending: []
    property int snapshotGeneration: -1
    function noteSnapshots(windows) {
        if (animations === "off" || !overview.warmReady) return;
        const list = [];
        windows.forEach(w => {
            const key = String(w.address), rect = overview.warmRects[key];
            if (rect) list.push({key: key, rect: rect});
        });
        if (!list.length) return;
        snapshotPending = list;
        snapshotGeneration = overview.warmCount;
        snapshotTake.restart();
    }
    Timer {
        id: snapshotTake
        interval: 650
        onTriggered: {
            // After an app's animation, not in it.
            if (root.zooming) { restart(); return; }
            const list = root.snapshotPending, warm = overview.warm;
            root.snapshotPending = [];
            if (!list.length || !warm || overview.warmCount !== root.snapshotGeneration || warm.width < 1) return;
            const ratio = overview.captureScreen && overview.captureScreen.devicePixelRatio ? overview.captureScreen.devicePixelRatio : 3;
            const open = {};
            Hyprland.toplevels.values.forEach(w => { open[String(w.address)] = true; });
            const kept = {};
            Object.keys(root.snapshots).filter(key => open[key])
                .sort((a, b) => root.snapshots[b].at - root.snapshots[a].at)
                .forEach(key => { kept[key] = root.snapshots[key]; });
            list.forEach(item => {
                // Its own slot again, else a free one, else the oldest's.
                const used = Object.keys(kept).filter(key => key !== item.key).map(key => kept[key].slot);
                let slot = kept[item.key] ? kept[item.key].slot : -1;
                for (let i = 0; slot < 0 && i < snapshotPool.count; i++) if (used.indexOf(i) < 0) slot = i;
                if (slot < 0) {
                    const oldest = Object.keys(kept).filter(key => key !== item.key).sort((a, b) => kept[a].at - kept[b].at)[0];
                    slot = kept[oldest].slot;
                    delete kept[oldest];
                }
                const copy = snapshotPool.itemAt(slot);
                copy.sourceItem = warm;
                copy.sourceRect = item.rect;
                copy.textureSize = Qt.size(Math.round(item.rect.width * ratio), Math.round(item.rect.height * ratio));
                copy.scheduleUpdate();
                kept[item.key] = {slot: slot, at: Date.now(), rect: item.rect};
            });
            root.snapshots = kept;
        }
    }
    // An app already open, from its icon: its picture grows out of the icon
    // (AppMorph) and the window comes forward under it once it fills the
    // screen. Without a picture yet, the icon on the app's surface grows.
    property var morphWindow: null
    property bool closingIntoIcon: false
    // Home's widgets run while it is in view. Coming back into view they
    // wait out an app's animation (starting their sources as home came back
    // cost the close its first frames); running, they keep running through
    // one (stopping them cost an open its first frames).
    property bool homeWidgetsRun: false
    readonly property bool homeWidgetsWanted: home.shown && page === "" && screenLit && !shade.opened
    onHomeWidgetsWantedChanged: updateHomeWidgets()
    onZoomingChanged: updateHomeWidgets()
    function updateHomeWidgets() { homeWidgetsRun = homeWidgetsWanted && (homeWidgetsRun || !zooming); }
    property var morphFrames: []
    property double morphFrameAt: 0
    Connections {
        target: appMorph.Window.window
        function onFrameSwapped() {
            if (!appMorph.active) return;
            const now = Date.now();
            if (!root.morphFrameAt) root.morphFrameAt = now;
            root.morphFrames.push([now - root.morphFrameAt, Math.round(appMorph.t * 100), appMorph.holding ? 1 : 0, Math.round(appMorph.fade * 100)]);
        }
    }
    Connections {
        target: appMorph
        function onArmedChanged() { if (appMorph.armed) { root.morphFrames = []; root.morphTicks = []; root.morphFrameAt = 0; root.morphTickAt = Date.now(); } }
    }
    // The GUI thread's animation ticks over the same time: regular ticks with
    // no frames shown mean the window was not drawn, missing ticks a busy
    // GUI thread.
    property var morphTicks: []
    property double morphTickAt: 0
    FrameAnimation {
        running: appMorph.active
        onTriggered: root.morphTicks.push([Date.now() - root.morphTickAt, Math.round(appMorph.t * 100)])
    }
    // Data usage (Settings → Network → Data usage, omarchy-mobile-data):
    // what the network interfaces moved, every 10 minutes while awake;
    // what moves while asleep counts at the next.
    Timer {
        interval: 600000
        running: true
        repeat: true
        triggeredOnStart: true
        onTriggered: Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-data", "sample"])
    }
    Timer { id: swipeHomeEnd; interval: 250; onTriggered: root.edgeReleased(260, 1400, false) }
    Timer { id: testLater; interval: 800; property var action: null; onTriggered: if (action) action() }
    function openRunning(app, window, from) {
        if (focusRequest.running || appMorph.active) return false;
        const shot = snapshots[String(window.address)];
        closeDrawer();
        shade.close();
        keyboard("hide");
        appMorph.iconRect = morphRect(from);
        appMorph.pictureItem = null;
        appMorph.pictureTexture = shot ? snapshotPool.itemAt(shot.slot) : null;
        appMorph.pictureRect = shot ? shot.rect : Qt.rect(0, 0, 1, 1);
        morphWindow = window;
        launchedId = app.id;
        launchedAt = Date.now();
        appMorph.open(motionMs(400));
        console.log("MOBILE_OPEN_MORPH " + app.id + (shot ? " picture" : ""));
        return true;
    }
    function morphGrown() {
        if (morphWindow) focusWindow(morphWindow);
        morphReveal.ticks = 0;
        morphReveal.seen = 0;
        morphReveal.restart();
    }
    // The window shown on 1 for 8 ticks (about 130 ms: a web app hidden in
    // the background draws again; October 21, X came back black or flashed
    // with 3), else at most 1.2 s on: the picture lets it through.
    Timer {
        id: morphReveal
        interval: 16
        repeat: true
        property int ticks: 0
        property int seen: 0
        onTriggered: {
            ticks++;
            const window = root.morphWindow;
            if (window && window.workspace && window.workspace.id === 1) seen++;
            if (seen >= 8 || ticks > 75) {
                stop();
                root.morphWindow = null;
                appMorph.reveal();
            }
        }
    }
    // Home from an app whose icon is on the home page in view: the app
    // shrinks into it from where the finger let it go, its picture the
    // switcher's copy of it.
    function closeIntoIcon(front) {
        if (animations === "off" || appMorph.active || !front.length) return false;
        const app = appForWindow(front[0]);
        const icon = app ? home.iconFor(app.id) : null;
        const face = overview.frontFace;
        if (!icon || !face) return false;
        const key = String(front[0].address), rect = overview.warmRects[key];
        const from = face.mapToItem(appMorph, 0, 0, face.width, face.height);
        appMorph.iconRect = morphRect(icon);
        appMorph.pictureTexture = null;
        appMorph.pictureItem = rect && overview.warmReady ? overview.warm : null;
        appMorph.pictureRect = rect || Qt.rect(0, 0, 1, 1);
        overview.hideFront = true;
        closingIntoIcon = true;
        appMorph.close(Qt.rect(from.x, from.y, from.width, from.height), motionMs(380));
        console.log("MOBILE_CLOSE_MORPH " + app.id);
        return true;
    }
    function launch(app, from, icon) {
        noteRecent(app.id);
        const running = from && animations !== "off" ? runningWindow(app) : null;
        if (running && running.workspace && running.workspace.id !== 1 && openRunning(app, running, from)) return;
        if (focusApp(app.id) || focusOwnApp(app)) return;
        const command = app.runInTerminal ? ["kitty", "--"].concat(app.command) : app.command;
        // From another surface (the home screen's), through scene coordinates:
        // both surfaces cover the same area.
        const origin = !from ? null : from.Window.window === launchZoom.Window.window
            ? from.mapToItem(launchZoom, 0, 0) : launchZoom.mapFromItem(null, from.mapToItem(null, 0, 0));
        closeDrawer();
        if (origin && animations !== "off") launchZoom.beginAt(origin.x, origin.y, from.width, from.height);
        Quickshell.execDetached({ command: command, workingDirectory: app.workingDirectory || Quickshell.env("HOME") });
        launchedId = app.id;
        launchedAt = Date.now();
        if (app.id.startsWith("waydroid.")) androidLaunching.restart();
        console.log("MOBILE_LAUNCH " + app.id);
    }
    // An app opened for another ("over APP [ARG]" on the request FIFO: the
    // browser's file picker opening the camera): it covers the app in front,
    // which is parked as when going home, and that app comes back when the
    // opened one closes itself while in front, as Android returns to the
    // activity that asked. Left any other way (home, the switcher), nothing
    // is brought back.
    property var overReturn: []
    property string overApp: ""
    property string overArgument: ""
    function launchOver(id, argument) {
        if (!/^[a-z0-9][a-z0-9-]*$/.test(id) || argument.length > 200) return;
        closeDrawer();
        shade.close();
        keyboard("hide");
        overApp = id;
        overArgument = argument;
        const park = goHome();
        if (park === "stay") { startupError = "Close an app before opening another"; return; }
        overReturn = park ? parkedAddresses.slice() : [];
        if (park) {
            overPreparation.command = park;
            overPreparation.running = true;
        } else startOver();
    }
    function startOver() {
        Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-app", "launch", overApp]
                                .concat(overArgument ? [overArgument] : []));
        console.log("MOBILE_LAUNCH_OVER " + overApp);
        overWatch.window = "";
        overWatch.inFront = false;
        overWatch.ticks = 0;
        overWatch.restart();
    }
    Process {
        id: overPreparation
        onExited: (code, status) => { if (code === 0) root.startOver(); else root.overReturn = []; }
    }
    Timer {
        id: overWatch
        property string window: ""
        property bool inFront: false
        property int ticks: 0
        interval: 400
        repeat: true
        onTriggered: {
            if (!root.overReturn.length) { stop(); return; }
            if (!window) {
                // Its window: the first on the foreground workspace (20 s at most).
                const opened = root.windowsOn(1)[0];
                if (opened) { window = root.windowAddress(opened); inFront = true; }
                else if (++ticks > 50) { stop(); root.overReturn = []; }
                // A start can come to nothing (quickshell -n while the app's
                // last instance is still closing): once more after 3 s.
                else if (ticks === 8) {
                    Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-app", "launch", root.overApp]
                                            .concat(root.overArgument ? [root.overArgument] : []));
                    console.log("MOBILE_LAUNCH_OVER again " + root.overApp);
                }
                return;
            }
            const still = Hyprland.toplevels.values.find(w => root.windowAddress(w) === window);
            if (still) { inFront = still.workspace && still.workspace.id === 1; return; }
            stop();
            const back = Hyprland.toplevels.values.find(w => root.overReturn.indexOf(root.windowAddress(w)) >= 0);
            root.overReturn = [];
            if (inFront && back && root.windowsOn(1).length === 0) root.focusWindow(back);
        }
    }

    // The call chip and an answered call: bring Phone forward, or start it.
    function openPhone() {
        closeDrawer();
        shade.close();
        keyboard("hide");
        const open = Hyprland.toplevels.values.find(w => w.title === "Phone");
        if (open) { focusWindow(open); return; }
        // A newly launched dialer also needs a free foreground workspace,
        // otherwise answering from another app tiles the call controls.
        const park = goHome();
        if (park === "stay") { startupError = "Close an app before opening Phone"; return; }
        if (park) {
            phoneLaunchPreparation.command = park;
            phoneLaunchPreparation.running = true;
        } else launchPhone();
    }
    function launchPhone() {
        const app = root.apps.find(entry => entry.id === "phone");
        if (app) launch(app);
        else Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-app", "launch", "phone"]);
        phoneFocus.attempts = 0;
        phoneFocus.restart();
    }
    Process {
        id: phoneLaunchPreparation
        onExited: (code, status) => {
            if (code === 0) root.launchPhone();
            else root.startupError = "Could not open Phone";
        }
    }
    Timer {
        id: phoneFocus
        property int attempts: 0
        interval: 100
        onTriggered: {
            const open = Hyprland.toplevels.values.find(w => w.title === "Phone" && w.workspace);
            if (open && !focusRequest.running) { root.focusWindow(open); return; }
            Hyprland.refreshWorkspaces();
            Hyprland.refreshToplevels();
            if (++attempts < 50) restart();
        }
    }
    function terminal(from) {
        const origin = from ? from.mapToItem(launchZoom, 0, 0) : null;
        closeDrawer();
        if (origin) launchZoom.beginAt(origin.x, origin.y, from.width, from.height);
        Quickshell.execDetached(["kitty"]);
        keyboard("hide");
    }
    function selectWorkspace(number) {
        dispatch("hl.dsp.focus({workspace = " + number + "})");
        closeDrawer();
        console.log("MOBILE_WORKSPACE " + number);
    }
    function openSettings(panel, from) {
        const origin = from ? from.mapToItem(launchZoom, 0, 0) : null;
        closeDrawer();
        if (origin) launchZoom.beginAt(origin.x, origin.y, from.width, from.height);
        keyboard("hide");
        const page = panel || "home";
        raiseWantedAt = Date.now();
        Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-settings", page]);
        console.log("MOBILE_SETTINGS " + page);
    }

    Process {
        id: setup
        command: [Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-session"]
        running: true
        stderr: StdioCollector { onStreamFinished: if (this.text.trim()) console.warn(this.text) }
        onExited: (code, status) => {
            if (code === 0) root.keyboard("start");
            else root.startupError = "Display setup needs attention";
        }
    }
    IpcHandler {
        target: "mobile"
        function apps(): void { root.showPage("apps"); }
        // The drawer with a search filled in (for tests, voice and Wisp).
        function search(query: string): void {
            if (root.page !== "apps" || motion.progress === 0) root.showPage("apps");
            root.searchField.text = query;
        }
        // A share request kept by omarchy-mobile-share (its ID).
        function share(id: string): void { shareSheet.show(id); }
        // A widget shared as a link (omalauncher's), over home: the browser
        // hands those links here through omarchy-mobile-owl-store open.
        // An OWL app window's statusBar (owl 11): "false" hides the bar's
        // contents while it's in front.
        function owlStatusBar(pid: string, shown: string): void {
            const next = Object.assign({}, root.owlBarless);
            if (shown === "false") next[pid] = true; else delete next[pid];
            root.owlBarless = next;
        }
        function owlShared(link: string): void {
            const command = root.goHome();
            if (command && command !== "stay" && !homeRequest.running) {
                homeRequest.command = command;
                homeRequest.running = true;
            }
            home.openShared(link);
        }
        function launchApp(id: string): bool {
            const app = root.apps.find(entry => entry.id === id);
            if (!app) return false;
            root.launch(app);
            return true;
        }
        // Tests of the app animations: slowed N times, an app opened as from
        // its home icon, a quick home swipe from the app in front.
        function motionSlow(factor: real): void { root.motionSlow = Math.max(1, Math.min(20, factor)); }
        // The drawer surface's frames while the last app animation ran, as
        // gaps in ms (frameSwapped, as the GUI thread sees them).
        function frameStats(): string { return JSON.stringify(root.morphFrames); }
        // The first frame's time (ms since the epoch), to line them up with
        // other records.
        function frameStart(): string { return String(root.morphFrameAt); }
        function tickStats(): string { return JSON.stringify(root.morphTicks); }
        // Both act 800 ms on: the IPC client (a whole quickshell process
        // connecting to the compositor, then leaving) is gone by then, and
        // does not stall the animation it starts.
        function openFromHome(id: string): bool {
            const app = root.apps.find(entry => entry.id === id);
            const icon = app ? home.iconFor(id) : null;
            if (!icon) return false;
            testLater.action = () => root.launch(app, icon, "");
            testLater.restart();
            return true;
        }
        function swipeHome(): void {
            if (root.atHome) return;
            testLater.action = () => { root.edgeStarted(); swipeHomeEnd.restart(); };
            testLater.restart();
        }
        function spaces(): void { root.showPage("spaces"); }
        function themes(): void { root.openSettings("appearance"); }
        function settings(panel: string): void { root.openSettings(panel || "home"); }
        function dismiss(): void { root.closeDrawer(); shade.close(); }
        function controls(): void { shade.toggle(); }
        // The always-on display (omarchy-mobile-display ambient / on).
        function ambient(on: bool): void { root.ambientRequest(on); }
        // After a minute wake of a phone asleep under the always-on clock.
        function ambientTick(): void { ambientDisplay.tick(); }
        function controlState(): string { return JSON.stringify({open: shade.opened, detail: shade.detail, notifications: shade.notificationCount, wifi: shade.wifi.connected, networks: shade.networks.length}); }
        // The tracked notifications without their text (app, entry, id, age,
        // flags), for checking what the shade, lock screen and clock count.
        function notificationList(): string {
            return JSON.stringify(shade.notificationValues.map(n => ({
                app: n.appName, entry: n.desktopEntry, id: n.id,
                age: Math.round((Date.now() - (shade.arrivedAt[n.id] || 0)) / 1000),
                resident: n.resident, transient: n.transient, urgency: n.urgency,
                hasText: !!(n.summary || n.body)
            })));
        }
        function detail(name: string): void { if (["wifi", "battery", "calendar", "weather", "stats", "clipboard", "speedtest"].indexOf(name) >= 0) shade.showDetail(name); }
        function terminal(): void { root.terminal(); }
        function lock(): void { root.closeDrawer(); shade.close(); lockScreen.lockNow(); }
        // For deploys: an installed file is a new inode, which Quickshell no
        // longer watches, so nothing reloads on its own.
        function reload(): void { Quickshell.reload(false); }
        // The PIN or password page of a locked screen (it does not unlock).
        function lockKeypad(): void { if (lockScreen.locked) lockScreen.bouncer = true; }
        function lockState(): string { return JSON.stringify({locked: lockScreen.locked, credential: lockScreen.credential, service: lockScreen.serviceUp, fingers: lockScreen.fingers.length, auth: lockScreen.authRunning, bouncer: lockScreen.bouncer}); }
        function powerMenu(): void { root.closeDrawer(); shade.close(); systemPowerMenu.show(); }
        function phone(): void { root.openPhone(); }
        // Power and volume keys silence a ringing call, as on Android.
        function callSilence(): bool { const ringing = phoneCalls.ringing; phoneCalls.silence(); return ringing; }
        function callState(): string { return JSON.stringify({calls: phoneCalls.calls, ringing: phoneCalls.ringing}); }
        function keyboard(): void { root.keyboard("toggle"); }
        function volume(action: string): void { root.volumeKey(action); }
        function screenshot(): void { root.screenshot(0); }
        function record(): void { root.toggleRecording(); }
        function crt(action: string, token: string): string { return root.crtRequest(action, token); }
        function screenshotPrivacy(enabled: bool): void { shade.closeDetail(); shade.screenshotPrivacy = enabled; }
        function workspace(number: int): void { if (number > 0 && number < 100) root.selectWorkspace(number); }
        function inputState(): string { return JSON.stringify(root.inputState()); }
        function windows(): string { return JSON.stringify(Hyprland.toplevels.values.map(w => ({address: w.address, title: w.title, workspace: w.workspace ? w.workspace.id : 0}))); }
        function focus(address: string): void {
            const window = Hyprland.toplevels.values.find(w => root.windowAddress(w) === "0x" + address.replace(/^0x/, ""));
            if (window) root.focusWindow(window);
        }
    }
    Variants {
        model: Quickshell.screens
        Wallpaper { required property var modelData; screen: modelData }
    }
    SystemClock { id: clock; precision: SystemClock.Minutes }
    VolumeOsd { id: volumeOsd }
    SliderOsd { id: sliderOsd }
    PowerMenu {
        id: systemPowerMenu
        recording: root.screenRecording
        onOpenedChanged: if (opened) screenStatus.running = true
        // Once the menu has faded, so neither is of the menu.
        onScreenshotRequested: root.screenshot(500)
        onRecordRequested: {
            if (root.screenRecording) root.toggleRecording();
            else recordLater.restart();
        }
    }
    Timer { id: recordLater; interval: 500; onTriggered: root.toggleRecording() }
    ShareSheet { id: shareSheet }
    RotateButton {}
    AmbientDisplay {
        id: ambientDisplay
        notifications: shade.notificationValues
        // The fingerprint sensor's mark, when a finger can unlock from here.
        fingerprint: root.ambientTouch && lockScreen.locked && lockScreen.useFinger
            ? {sensor: lockScreen.sensor, panel: lockScreen.panel} : null
        onFingerDown: (x, y) => lockScreen.ambientFinger(x, y)
        onFingerUp: lockScreen.ambientFingerUp()
        weather: root.ambientWeather ? shade.weather : null
    }
    // The touch chip's own gestures under the always-on clock, where a device
    // senses them in the dark (the OnePlus 13's, with the fingerprint sensor
    // shown there; its touchscreen is closed then): a finger held on the
    // sensor comes as F24, held while it stays, and a double tap as the wake
    // key. Hyprland binds both to these (hypr-mobile.lua).
    GlobalShortcut {
        appid: "omarchy-mobile"
        name: "fingerprint"
        description: "Finger on the fingerprint sensor, screen dark"
        onPressed: if (ambientDisplay.fingerprint !== null) lockScreen.ambientFinger(lockScreen.sensor.x, lockScreen.sensor.y)
        onReleased: lockScreen.ambientFingerUp()
    }
    GlobalShortcut {
        appid: "omarchy-mobile"
        name: "wake"
        description: "Double tap on the dark screen"
        onPressed: if (MobileStatus.ambient) Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-display", "on"])
    }
    // The weather under the always-on clock (prefs ambientWeather): fetched as
    // the screen goes to it (omarchy-mobile-weather keeps 15 minutes), and
    // while the phone sleeps under it once an hour old, at the background
    // check (omarchy-mobile-sleep writes the check file with the network up),
    // never a wake of its own.
    readonly property bool ambientWeather: root.prefsData.ambientWeather === true && root.prefsData.alwaysOn === true
    FileView {
        path: Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile-check"
        watchChanges: true
        printErrors: false
        onFileChanged: {
            if (!root.ambientWeather || root.screenLit) return;
            if (Date.now() / 1000 - (shade.weather.fetched || 0) > 3600) shade.fetchWeather("background", {});
        }
    }
    // The display's requests (omarchy-mobile-display), from IPC or the
    // request FIFO.
    function ambientRequest(on) {
        if (on) { root.closeDrawer(); shade.close(); }
        if (on && root.ambientWeather) shade.fetchWeather("status", {});
        MobileStatus.setAmbient(on);
    }
    function crtRequest(action, token) {
        // The screen going dark locks it (when a PIN or password is set),
        // once the close has played: locking first would show the lock
        // screen for a moment before the close.
        if (action === "off") { root.screenLit = false; root.closeDrawer(); shade.close(); root.lockPending = true; lockFallback.restart(); }
        else if (action === "on" || action === "open") { root.screenLit = true; root.screenDark = false; }
        if (action === "cover") { crtPower.cover(token); return "covered"; }
        if (action === "open") { crtPower.open(token); return "opened"; }
        if (action === "off" || action === "on") { crtPower.play(action, token); return "playing"; }
        return "ignored";
    }
    // omarchy-mobile-display writes its requests here, one line each ("crt
    // MODE TOKEN", "ambient true|false"): quickshell ipc starts a process of
    // its own, about 0.4 s a call on the little cores, which are all that run
    // while the screen is dark. One reader only: a reload does not stop the
    // old generation's, which would take every other request to nowhere, so
    // each reader stops the one before it (its PID in FIFO.reader). It holds
    // the FIFO open for writing too, so it never reads an end of file.
    readonly property string requestFifo: Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile-shell.fifo"
    Process {
        id: requests
        command: ["sh", "-c", "[ -p \"$1\" ] || { rm -f \"$1\"; mkfifo -m 600 \"$1\"; }; "
                  + "old=$(cat \"$1.reader\" 2>/dev/null); [ \"$(cat /proc/$old/comm 2>/dev/null)\" = cat ] && kill \"$old\"; "
                  + "echo $$ > \"$1.reader\"; exec cat <> \"$1\"",
                  "requests", root.requestFifo]
        running: true
        stdout: SplitParser {
            onRead: line => {
                const word = line.trim().split(/\s+/);
                if (word[0] === "crt" && word.length === 3) root.crtRequest(word[1], word[2]);
                else if (word[0] === "ambient" && word.length === 2) root.ambientRequest(word[1] === "true");
                else if (word[0] === "focus" && word.length === 2) root.focusApp(word[1]);
                // The argument comes percent-encoded (it may hold spaces).
                else if (word[0] === "over" && word.length >= 2 && word.length <= 3) {
                    let argument = "";
                    try { argument = decodeURIComponent(word[2] || ""); } catch (e) { return; }
                    root.launchOver(word[1], argument);
                }
                else if (word[0] === "share" && word.length === 2) shareSheet.show(word[1]);
            }
        }
        onExited: requestsRetry.start()
    }
    Timer { id: requestsRetry; interval: 1000; onTriggered: requests.running = true }
    PowerKey {
        lit: root.screenLit
        ambient: MobileStatus.ambient
        alwaysOn: root.prefsData.alwaysOn === true
        cameraGesture: root.prefsData.powerCamera !== false
        onCamera: root.powerCamera()
        ringing: phoneCalls.ringing || alarms.ringing
        onSilence: { if (phoneCalls.ringing) phoneCalls.silence(); else alarms.snooze(); }
        onPowerMenu: { root.closeDrawer(); shade.close(); systemPowerMenu.show(); }
        onVolume: (action, repeat) => root.volumeKey(action, repeat)
        onScreenshot: root.screenshot(0)
    }
    // Two quick presses of the power key (PowerKey): the camera, as on
    // Android, not during a call. Locked, or locking as the screen went off,
    // it opens in its secure mode (apps/camera, OMARCHY_MOBILE_APP_ARG
    // "secure"): above the lock screen (hypr-mobile.lua), showing only the
    // photos taken then and sharing nothing, closed back to the lock. Its
    // marker holds its process ID; unlocked meanwhile, the camera opens
    // as it is, with all photos.
    readonly property string secureCameraMarker: Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile/secure-camera"
    function powerCamera() {
        if (phoneCalls.ongoing !== null || phoneCalls.incoming !== null) return;
        closeDrawer();
        shade.close();
        if (lockScreen.locked || (root.lockPending && lockScreen.enabled)) {
            Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-app", "launch", "camera", "secure"]);
            return;
        }
        const camera = root.apps.find(app => app.id === "camera");
        if (camera) root.launch(camera);
    }
    Connections {
        target: lockScreen
        function onLockedChanged() { if (!lockScreen.locked) secureCameraOpen.running = true; }
    }
    Process {
        id: secureCameraOpen
        command: ["sh", "-c", "pid=$(cat \"$1\" 2>/dev/null) && [ -n \"$pid\" ] && kill -0 \"$pid\" 2>/dev/null",
                  "secure-camera", root.secureCameraMarker]
        onExited: code => { if (code === 0) Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-app", "launch", "camera"]); }
    }
    // A volume key: it silences a ringing call and snoozes a ringing alarm,
    // as on Android; the app in front that claims the keys (AppVolumeKeys: a
    // camera's shutter) gets the press, a held key's repeats going nowhere;
    // else it changes the volume.
    function volumeKey(action, repeat) {
        if (phoneCalls.ringing && action !== "up") phoneCalls.silence();
        else if (alarms.ringing) alarms.snooze();
        else if (action !== "mute" && volumeClaimed()) { if (!repeat) volumeKeyFile.setText(action + " " + Date.now() + "\n"); }
        else volumeOsd.adjust(action);
    }
    // The pid of the app claiming the volume keys (empty: none), and the
    // presses sent to it; both files written in place, so the watches see
    // each change, and made first, as a watch needs the file.
    property string volumeClaim: ""
    function volumeClaimed() {
        if (!volumeClaim || lockScreen.locked || !screenLit || page !== "" || shade.opened
                || phoneCalls.calls.length > 0)
            return false;
        return Hyprland.toplevels.values.some(w => w.workspace && w.workspace.id === 1
            && String((w.lastIpcObject || {}).pid || "") === volumeClaim);
    }
    Process {
        command: ["sh", "-c", "mkdir -p \"$1\" && for f in volume-claim volume-key; do [ -e \"$1/$f\" ] || : > \"$1/$f\"; done"
                  + " && { [ -e \"$1/android-keyboard\" ] || echo hidden > \"$1/android-keyboard\"; }",
                  "omarchy-volume-keys", Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile"]
        running: true
        onExited: {
            volumeClaimFile.path = Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile/volume-claim";
            volumeKeyFile.path = Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile/volume-key";
            androidKeyboardFile.path = Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile/android-keyboard";
        }
    }
    FileView {
        id: volumeClaimFile
        watchChanges: true
        printErrors: false
        onFileChanged: reload()
        onLoaded: root.volumeClaim = text().trim()
    }
    FileView {
        id: volumeKeyFile
        atomicWrites: false
        printErrors: false
    }

    // Lit, as far as the shell knows: the screen animation tells it (crt).
    property bool screenLit: true
    // Dark from the end of a close to the next open: the lock screen draws
    // black then. Not from the close's request, which plays the screen as it
    // was: blanking it first showed black, then the lock screen again in the
    // close.
    property bool screenDark: false
    property bool lockPending: false
    function lockAfterClose() {
        if (!root.lockPending) return;
        root.lockPending = false;
        root.screenDark = true;
        lockScreen.lockNow();
    }
    Connections {
        target: crtPower
        // After the cover has drawn black (a few frames).
        function onFinished(id) { if (root.lockPending) lockAfterCover.restart(); }
    }
    Timer { id: lockAfterCover; interval: 80; onTriggered: root.lockAfterClose() }
    // Locks anyway if the close never reports.
    Timer { id: lockFallback; interval: 1500; onTriggered: root.lockAfterClose() }
    // The fingerprint sensor in the always-on display (Settings → Security,
    // off by default): the touch controller then stays on under the clock
    // (about 20 mW on the Pixel), which the device's display hook reads from
    // this file.
    readonly property bool ambientTouch: root.prefsData.fingerprintAmbient === true && lockScreen.enabled
        && lockScreen.fingers.length > 0
    FileView {
        id: ambientTouchFlag
        path: Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-mobile-ambient-touch"
        printErrors: false
        blockLoading: true
    }
    onAmbientTouchChanged: ambientTouchFlag.setText(root.ambientTouch ? "1\n" : "0\n")
    Component.onCompleted: {
        updateHomeWidgets();
        ambientTouchFlag.setText(root.ambientTouch ? "1\n" : "0\n");
        pullForward.restart();
        // This shell starts lit: a display left dark or always-on by the
        // shell before it (a crash, a restart, a reload) follows.
        Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-display", "resync"]);
    }
    // The alert slider sets the ring group, as on Android: muted in Vibrate
    // and Silent, heard in Ring, with a short buzz on reaching Vibrate. Only
    // movements count; the position the session starts with is left alone.
    property string sliderPosition: ""
    Connections {
        target: MobileStatus
        function onControlsChanged() {
            const position = MobileStatus.controls.slider || "";
            if (!position || position === root.sliderPosition) return;
            const moved = root.sliderPosition !== "";
            root.sliderPosition = position;
            if (!moved) return;
            sliderOsd.show(position);
            root.applySliderMute();
            if (position === "vibrate") MobileStatus.control(["vibrate", "80", "80"]);
        }
    }
    // A move made while the last one is still applying is applied after it.
    function applySliderMute() {
        if (sliderMute.running) return;
        sliderMute.applied = root.sliderPosition;
        sliderMute.command = [Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-volume",
                              "mute", "ring", sliderMute.applied === "ring" ? "off" : "on"];
        sliderMute.running = true;
    }
    Process {
        id: sliderMute
        property string applied: ""
        onExited: {
            if (applied !== root.sliderPosition) root.applySliderMute();
            else MobileStatus.refresh();
        }
    }
    // Every helper the shell keeps running starts through setpriv
    // --pdeathsig TERM: the kernel stops it when the shell goes, however it
    // goes. A shell that died with Hyprland, or was killed, left its helpers
    // running (October 8: eleven sets of the phone, messages and media
    // watchers and their monitors, from one evening's session restarts, used
    // about a tenth of a core all day).
    Process {
        id: clipboardWatch
        command: ["setpriv", "--pdeathsig", "TERM", "wl-paste", "--watch", Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-clipboard", "ingest"]
        running: true
        onExited: clipboardWatchRetry.start()
    }
    Timer { id: clipboardWatchRetry; interval: 10000; onTriggered: clipboardWatch.running = true }
    IncomingCall {
        id: phoneCalls
        readonly property string slider: MobileStatus.controls.slider || "ring"
        quiet: MobileStatus.dnd || slider === "silent"
        vibrateOnly: slider === "vibrate"
        haptics: MobileStatus.controls.haptics !== false
        onArrived: { root.closeDrawer(); shade.close(); root.keyboard("hide"); toast.dismiss(); }
        onBuzz: MobileStatus.control(["vibrate", "600", "90"])
        onOpenPhone: root.openPhone()
    }
    // Calendar reminders (omarchy-mobile-calendar watch): notifications at
    // their times; the sleep policy reads the next one and wakes for it.
    Process {
        id: calendarWatch
        command: ["setpriv", "--pdeathsig", "TERM", Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-calendar", "watch"]
        running: true
        onExited: calendarWatchRetry.start()
    }
    Timer { id: calendarWatchRetry; interval: 5000; onTriggered: calendarWatch.running = true }
    // Alarms and timers (omarchy-mobile-clock): they ring over everything.
    Alarms {
        id: alarms
        inCall: phoneCalls.ongoing !== null || phoneCalls.incoming !== null
        onArrived: { root.closeDrawer(); shade.close(); root.keyboard("hide"); toast.dismiss(); }
        onBuzz: MobileStatus.control(["vibrate", "700", "100"])
    }
    // Where the session's logs go (~/.local/state/omarchy-mobile).
    readonly property string stateHome: (Quickshell.env("XDG_STATE_HOME") || Quickshell.env("HOME") + "/.local/state") + "/omarchy-mobile"
    // Preferences the shell follows as they change (Settings writes them).
    property var prefsData: ({})
    FileView {
        id: prefsFile
        path: (Quickshell.env("XDG_CONFIG_HOME") || Quickshell.env("HOME") + "/.config") + "/omarchy-mobile/prefs.json"
        watchChanges: true
        onFileChanged: reload()
        onLoaded: { try { root.prefsData = JSON.parse(text()); } catch (e) { root.prefsData = {}; } }
        onLoadFailed: root.prefsData = {}
    }
    Timer { interval: 30000; running: true; repeat: true; onTriggered: prefsFile.reload() }
    // Screen timeout (prefs screenTimeout, seconds; 0 is never): that long
    // without input turns the screen off, or to the always-on display, as a
    // power-key press would; never with a call. Apps that inhibit idle (a
    // video) keep it on. The screen lighting without input (a call, a wake)
    // starts the count again.
    readonly property int screenTimeout: [0, 15, 30, 60, 120, 300, 600].indexOf(prefsData.screenTimeout) >= 0
        ? prefsData.screenTimeout : 60
    // IdleMonitor keeps the timeout it started with; a restart takes a new one.
    onScreenTimeoutChanged: { root.idleRestarting = true; idleRestart.restart(); }
    property bool idleRestarting: false
    IdleMonitor {
        id: screenIdle
        enabled: root.screenTimeout > 0 && phoneCalls.calls.length === 0 && !alarms.ringing && !root.idleRestarting
        timeout: root.screenTimeout
        respectInhibitors: true
        onIsIdleChanged: if (isIdle) Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-display",
                                                              "idle", root.prefsData.alwaysOn === true ? "ambient" : "off"])
    }
    Timer { id: idleRestart; interval: 250; onTriggered: root.idleRestarting = false }
    // Sleep while the screen is dark (omarchy-mobile-sleep, through the
    // device's suspend adapter; Settings can turn it off).
    Process {
        id: sleepPolicy
        command: ["setpriv", "--pdeathsig", "TERM", Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-sleep", "run"]
        running: true
        // Always again: 3 is another copy holding the lock, which may end
        // too (October 8: a retry that met the lock stopped the retries, and
        // the phone would not have slept until the shell restarted).
        onExited: (code, status) => {
            sleepPolicyRetry.interval = code === 3 ? 60000 : 10000;
            sleepPolicyRetry.start();
        }
    }
    Timer { id: sleepPolicyRetry; interval: 10000; onTriggered: sleepPolicy.running = true }
    // What Android plays, as an MPRIS player for the media card
    // (omarchy-mobile-android-media; it waits on a file, no wakeups).
    Process {
        id: androidMedia
        command: ["setpriv", "--pdeathsig", "TERM", Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-android-media", "run"]
        running: true
        onExited: androidMediaRetry.start()
    }
    Timer { id: androidMediaRetry; interval: 30000; onTriggered: androidMedia.running = true }
    // The cameras as webcams for the browser and Android apps
    // (omarchy-camera-bridge on the device's v4l2loopback nodes, when it has
    // them): each waits for an app to capture before it turns its camera on.
    Process {
        id: frontCameraBridge
        command: ["setpriv", "--pdeathsig", "TERM", Quickshell.env("HOME") + "/.local/bin/omarchy-camera-bridge", "/dev/video20", "front"]
        running: true
        onExited: frontCameraBridgeRetry.start()
    }
    Timer { id: frontCameraBridgeRetry; interval: 60000; onTriggered: frontCameraBridge.running = true }
    Process {
        id: backCameraBridge
        command: ["setpriv", "--pdeathsig", "TERM", Quickshell.env("HOME") + "/.local/bin/omarchy-camera-bridge", "/dev/video21", "back"]
        running: true
        onExited: backCameraBridgeRetry.start()
    }
    Timer { id: backCameraBridgeRetry; interval: 60000; onTriggered: backCameraBridge.running = true }
    // Texts: the watcher files new texts from the modem and notifies; the
    // unread count is kept for the status bar.
    property int unreadTexts: 0
    Process {
        id: textWatch
        command: ["setpriv", "--pdeathsig", "TERM", Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-messages", "watch"]
        running: true
        stdout: SplitParser {
            onRead: line => {
                try {
                    const data = JSON.parse(line);
                    if (data.ok) root.unreadTexts = data.unread || 0;
                    else console.warn("MOBILE_TEXTS_ERROR " + data.error);
                } catch (e) {}
            }
        }
        // Exit 3: no ModemManager, nothing to follow. Logged: on October 2
        // it was restarted every few seconds for two hours, cause unseen.
        onExited: (code, status) => {
            if (code !== 3) { console.warn("MOBILE_TEXTS_EXIT " + code); textWatchRetry.start(); }
        }
    }
    Timer { id: textWatchRetry; interval: 5000; onTriggered: textWatch.running = true }
    NotificationToast {
        id: toast
        blocked: MobileStatus.dnd || shade.opened || shade.screenshotPrivacy || MobileStatus.ambient
        onActivate: notification => { if (!root.openNotification(notification)) shade.open(); }
        onReplyRequested: notification => shade.startReply(notification)
    }

    NotificationShade {
        id: shade
        topInset: statusBar.height
        onOpening: { root.closeDrawer(); root.keyboard("hide"); toast.dismiss(); }
        onArrived: notification => {
            toast.offer(notification);
            phoneLink.offer(notification);
            // A buzz as on Android: not in Do Not Disturb or Silent, and not
            // for low-urgency notifications. Two full pulses, as Android's
            // default: one 150 ms pulse at 70 % went unnoticed in a pocket
            // (owner, October 22).
            const why = MobileStatus.dnd ? "dnd" : MobileStatus.controls.haptics !== true ? "no-motor"
                : root.sliderPosition === "silent" ? "silent" : notification.urgency === NotificationUrgency.Low ? "low" : "";
            if (why === "")
                MobileStatus.control(["vibrate", "220,140,220", "100"]);
            // Which notifications buzzed (never their text), to trace a miss.
            Quickshell.execDetached(["sh", "-c", 'printf "%s %s urgency=%s %s\\n" "$(date +%FT%T)" "$2" "$3" "$4" >> "$1"',
                "notification-log", root.stateHome + "/notifications.log",
                String(notification.desktopEntry || notification.appName || "?").replace(/\s+/g, "_"),
                String(notification.urgency), why === "" ? "buzz" : "quiet:" + why]);
        }
        onKeyboardRequested: action => root.keyboard(action)
        onVolumeRequested: action => { volumeOsd.adjust(action); MobileStatus.refresh(); }
        onSettingsRequested: panel => { shade.close(); root.openSettings(panel); }
        onAppRequested: entry => {
            const app = root.apps.find(item => item.id === entry || item.id === entry + ".desktop");
            if (app) root.launch(app);
        }
        onNotificationOpened: notification => root.openNotification(notification)
        onAndroidReplyRequested: (notification, text) => root.androidReply(notification, text)
    }
    // An OWL face in view on home (HomeScreen.faceInView): the bar wears its
    // background (the wallpaper when it has none), and with statusBar: false
    // its contents go. The strip itself stays, mapped and reserved, so no
    // window is resized for it, and a swipe down on it still opens the shade.
    readonly property Item homeFace: atHome && page === "" && !shade.opened ? home.faceInView : null
    // OWL apps (apps/owl) that hide the bar (owl 11's statusBar: false), by
    // process id, as they tell it (IPC owlStatusBar): while one is in front
    // the bar's contents go as for a face; the strip stays.
    property var owlBarless: ({})
    readonly property bool owlAppBarless: page === "" && !shade.opened && Hyprland.toplevels.values.some(w => {
        const info = w.lastIpcObject || {};
        return w.workspace && w.workspace.id === 1 && info.pid !== undefined && root.owlBarless[String(info.pid)] === true;
    })
    readonly property bool statusHidden: (homeFace !== null && !homeFace.statusBarShown) || owlAppBarless
    PanelWindow {
        id: statusBar
        anchors { top: true; left: true; right: true }
        implicitHeight: 36
        color: root.homeFace ? (root.homeFace.barColor || "transparent") : MobileTheme.background
        WlrLayershell.namespace: "omarchy-mobile-status"
        WlrLayershell.keyboardFocus: WlrKeyboardFocus.None
        RowLayout {
            anchors.fill: parent; anchors.leftMargin: 16; anchors.rightMargin: 16
            opacity: root.statusHidden ? 0 : 1
            enabled: !root.statusHidden
            Behavior on opacity { NumberAnimation { duration: 180 } }
            Text { font.family: MobileTheme.fontFamily; text: "omarchy"; color: MobileTheme.accent; font.pixelSize: 17; font.bold: true }
            // Unread texts while their notification is still in the shade,
            // as Android's status bar goes with its notifications: swiping
            // them away cleared nothing here, the count stayed for days
            // (owner, October 19). The threads stay unread in Messages.
            // Tap for Messages.
            Text {
                visible: root.unreadTexts > 0 && shade.notificationValues.some(n => n.appName === "Messages")
                font.family: MobileTheme.fontFamily
                text: "\u{F0369} " + root.unreadTexts
                color: MobileTheme.accent
                font.pixelSize: 14
                TapHandler { onTapped: Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-app", "launch", "messages"]) }
            }
            // A call in progress: tap to return to it.
            Rectangle {
                visible: phoneCalls.ongoing !== null
                implicitWidth: callChip.implicitWidth + 18
                implicitHeight: 24
                radius: MobileTheme.radius(12)
                color: MobileTheme.success
                Text { id: callChip; anchors.centerIn: parent; font.family: MobileTheme.fontFamily; text: "\u{F03F2} " + phoneCalls.elapsed; color: MobileTheme.background; font.pixelSize: 13; font.bold: true }
                TapHandler { onTapped: root.openPhone() }
            }
            // A screen recording in progress: tap to stop it.
            Rectangle {
                visible: root.screenRecording
                implicitWidth: recordChip.implicitWidth + 18
                implicitHeight: 24
                radius: MobileTheme.radius(12)
                color: MobileTheme.danger
                Text { id: recordChip; anchors.centerIn: parent; font.family: MobileTheme.fontFamily; text: "\u{F044A} REC"; color: MobileTheme.background; font.pixelSize: 13; font.bold: true }
                TapHandler { onTapped: root.toggleRecording() }
            }
            // Only problems show here: the workspace number sat behind the
            // OnePlus 13's camera hole and told the owner nothing.
            Text { font.family: MobileTheme.fontFamily; text: root.keyboardError || root.startupError; color: MobileTheme.secondary; font.pixelSize: 13; Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter }
            WifiStatus { TapHandler { onTapped: shade.showDetail("wifi") } }
            BatteryStatus { TapHandler { onTapped: shade.showDetail("battery") } }
            Text { font.family: MobileTheme.fontFamily; text: Qt.formatDateTime(clock.date, "h:mm"); color: MobileTheme.foreground; font.pixelSize: 16; TapHandler { onTapped: shade.showDetail("calendar") } }
        }
        DragHandler {
            id: topPull
            target: null; xAxis.enabled: false
            property bool tracking: false
            onActiveChanged: {
                if (active) tracking = false;
                else if (tracking) { tracking = false; shade.release(); }
            }
            onActiveTranslationChanged: {
                if (!active) return;
                if (!tracking && activeTranslation.y > 8) { tracking = true; shade.begin(); }
                if (tracking) shade.move(activeTranslation.y, centroid.velocity.y);
            }
            onCanceled: { if (tracking) { tracking = false; shade.cancel(); } }
        }
    }

    // Keep navigation above the on-screen keyboard without reserving a band.
    Connections {
        target: Hyprland
        function onRawEvent(event) {
            if (event.name === "openwindow") root.windowOpened(event.data);
            else if (event.name === "movewindowv2") separateCheck.restart();
            if ((event.name === "openlayer" || event.name === "closelayer")
                    && (event.data === "wvkbd" || event.data === "omarchy-mobile-keyboard")) {
                if (event.name === "openlayer") {
                    navigation.visible = false;
                    raiseNavigation.restart();
                }
                keyboardGeometryRefresh.restart();
            }
        }
    }
    Timer { id: raiseNavigation; interval: 50; onTriggered: navigation.visible = true }
    Timer {
        id: keyboardGeometryRefresh; interval: 70
        onTriggered: { if (keyboardGeometry.running) restart(); else keyboardGeometry.running = true; }
    }
    Process {
        id: keyboardGeometry
        command: ["hyprctl", "-j", "layers"]
        running: true
        stdout: StdioCollector {}
        onExited: (code, status) => {
            if (code !== 0) return;
            try {
                const monitors = JSON.parse(stdout.text);
                let found = null;
                for (const monitor of Object.values(monitors))
                    for (const level of Object.values(monitor.levels))
                        for (const layer of level)
                            if (layer.namespace === "wvkbd" || layer.namespace === "omarchy-mobile-keyboard") found = layer;
                root.keyboardLayer = found;
            } catch (e) { console.warn("MOBILE_KEYBOARD_GEOMETRY " + e); }
        }
    }
    PanelWindow {
        id: keyboardHandle
        visible: root.keyboardLayer !== null
        anchors.bottom: true
        margins.bottom: root.keyboardLayer ? root.keyboardLayer.h : 0
        implicitWidth: 144; implicitHeight: 24
        exclusionMode: ExclusionMode.Ignore
        exclusiveZone: 0
        color: "transparent"
        WlrLayershell.namespace: "omarchy-mobile-keyboard-handle"
        WlrLayershell.layer: WlrLayer.Overlay
        WlrLayershell.keyboardFocus: WlrKeyboardFocus.None
        Rectangle {
            anchors.fill: parent; anchors.margins: 2; radius: MobileTheme.radius(10)
            color: MobileTheme.background; opacity: 0.95
            Rectangle { anchors.centerIn: parent; width: 54; height: 3; radius: 2; color: MobileTheme.foreground; opacity: 0.6 }
        }
        KeyboardDismiss {
            anchors.fill: parent
            onDismissed: {
                if (shade.keyboardOwned) shade.releaseKeyboard();
                // Android's input method closes on Back, and the phone's
                // keyboard follows it (androidWantsKeyboard). Hidden alone,
                // it left Android's keyboard space empty under the app, and a
                // tap on the same field did not bring the keys back.
                else if (root.androidWantsKeyboard) {
                    root.androidBack();
                    console.log("MOBILE_KEYBOARD_DISMISS android");
                } else root.keyboard("hide");
            }
        }
    }
    // Back from either side edge, as on Android. At home Back has nothing to
    // do, and the edges belong to page swipes, unless an OWL widget's screen
    // is open over it or the keyboard is up (a terminal tile, a field): Back
    // puts it away, at home and over the drawer's search alike. The strips
    // end above the keyboard, so a swipe typed from a key at the edge (q, a,
    // p, l) stays a word.
    readonly property bool zooming: launchZoom.t > 0.01 || appMorph.active
    readonly property bool backEnabled: !shade.opened && !zooming
        && (page === "" ? (!atHome || home.backWanted || keyboardLayer !== null) : page === "apps" && keyboardLayer !== null)
    readonly property real backStripHeight: keyboardLayer ? Math.max(0, keyboardLayer.y) : -1
    PanelWindow {
        id: backEdge
        anchors { left: true; top: true; bottom: true }
        implicitWidth: 200
        color: "transparent"
        exclusionMode: ExclusionMode.Ignore
        exclusiveZone: 0
        WlrLayershell.namespace: "omarchy-mobile-back"
        WlrLayershell.layer: WlrLayer.Overlay
        WlrLayershell.keyboardFocus: WlrKeyboardFocus.None
        // Only the left strip is touchable until the swipe starts. The region
        // then opens up so the finger can travel inward without the gesture dying.
        // On the phone's Hyprland (patch 0003) the strip is where a back swipe
        // may start, as on Android: a touch there goes to the app under it,
        // and comes here only once it moves inward like a swipe (the app gets
        // a touch cancel), so taps and scrolls at the edge reach the app. A
        // compositor without the patch gives the strip every touch in it.
        mask: Region {
            // The region widens as the finger lands (LeftBack.down), before a
            // drag is even recognized, so the resting strip is only the edge:
            // at 64 px it took taps meant for apps (a calendar's Sundays).
            width: root.backEnabled ? ((backSwipe.down || backSwipe.pressed || backSwipe.tracking) ? backEdge.width : 40) : 0
            height: root.backStripHeight >= 0 ? Math.min(backEdge.height, root.backStripHeight) : backEdge.height
        }
        LeftBack {
            id: backSwipe
            anchors.fill: parent
            pill: MobileTheme.surface
            ink: MobileTheme.foreground
            enabled: root.backEnabled
            onCommitted: root.requestBack()
        }
    }
    // The same from the right edge (layer omarchy-mobile-back-right, which
    // Hyprland patch 0003 knows too).
    PanelWindow {
        id: backEdgeRight
        anchors { right: true; top: true; bottom: true }
        implicitWidth: 200
        color: "transparent"
        exclusionMode: ExclusionMode.Ignore
        exclusiveZone: 0
        WlrLayershell.namespace: "omarchy-mobile-back-right"
        WlrLayershell.layer: WlrLayer.Overlay
        WlrLayershell.keyboardFocus: WlrKeyboardFocus.None
        mask: Region {
            readonly property real strip: root.backEnabled
                ? ((backSwipeRight.down || backSwipeRight.pressed || backSwipeRight.tracking) ? backEdgeRight.width : 40) : 0
            x: backEdgeRight.width - strip
            width: strip
            height: root.backStripHeight >= 0 ? Math.min(backEdgeRight.height, root.backStripHeight) : backEdgeRight.height
        }
        LeftBack {
            id: backSwipeRight
            fromRight: true
            anchors.fill: parent
            pill: MobileTheme.surface
            ink: MobileTheme.foreground
            enabled: root.backEnabled
            onCommitted: root.requestBack()
        }
    }
    PanelWindow {
        id: navigation
        anchors { bottom: true; left: true; right: true }
        exclusionMode: ExclusionMode.Ignore
        exclusiveZone: 0
        // 40, as the back strips: a case's lip kept swipes from starting in
        // the last 24 (owner, October 19). Touches that do not swipe up go
        // to the app below (Hyprland patch 0003), so the strip takes no taps.
        implicitHeight: 40
        color: "transparent"
        // Keep drawer swipes but let the keyboard's Enter corner receive taps.
        mask: Region { width: root.keyboardLayer ? navigation.width * 2 / 3 : navigation.width; height: navigation.height }
        WlrLayershell.namespace: "omarchy-mobile-navigation"
        WlrLayershell.layer: WlrLayer.Overlay
        WlrLayershell.keyboardFocus: WlrKeyboardFocus.None
        EdgeGestures {
            id: navEdge
            handleColor: MobileTheme.foreground
            anchors.fill: parent
            // Without Hyprland patch 0003 only: with it, taps on the strip go
            // to the app below (the shade's Keyboard tile shows the keyboard).
            onTapped: if (root.page === "" && !root.atHome) root.keyboard("show")
            onStarted: root.edgeStarted()
            onMoved: (distance, velocity) => { if (!root.gestureClosesScreen) motion.update(distance, velocity); }
            onHeld: root.edgeHeld()
            onReleased: (distance, velocity, held) => root.edgeReleased(distance, velocity, held)
            onCanceled: if (motion.dragging) motion.cancel()
        }
    }

    // The home screen (HomeScreen.qml) on its own surface on the Bottom
    // layer: over the wallpaper, under the controls shade and the drawer at
    // every step of their motion. It is gone while an app is in front, and
    // takes touches only at home. (It shared the drawer's surface first, above
    // the shade, which then opened behind the widgets.)
    PanelWindow {
        id: homeLayer
        // Kept mapped, as the drawer: a surface mapped again comes back as a
        // small buffer until it is configured.
        visible: true
        anchors { top: true; left: true; right: true; bottom: true }
        // Under the status bar, but not out of the keyboard's way: its
        // reserved space resized home and the drawer each time it came or
        // went, and home's tiles jumped about behind the drawer as it opened
        // and closed (owner, October 19). OWL faces make room for the
        // keyboard themselves (keyboardHeight), the drawer too (below).
        exclusionMode: ExclusionMode.Ignore
        margins.top: statusBar.height
        exclusiveZone: 0
        color: "transparent"
        mask: Region {
            readonly property bool open: (root.atHome && root.page === "" && !shade.opened) || homeDrag.active
            width: open ? homeLayer.width : 0
            height: open ? homeLayer.height : 0
        }
        WlrLayershell.namespace: "omarchy-mobile-home"
        WlrLayershell.layer: WlrLayer.Bottom
        // Keys only while a field on home has them (an OWL one, a folder's
        // name: HomeScreen.wantsKeys).
        WlrLayershell.keyboardFocus: home.wantsKeys ? WlrKeyboardFocus.OnDemand : WlrKeyboardFocus.None
        HomeScreen {
            id: home
            anchors.fill: parent
            apps: root.apps
            agents: root.agents
            agent: root.agent
            shown: root.atHome && (root.page === "" || root.page === "apps" || root.closingIntoIcon)
            // Kept built, clear and untouchable, under the switcher a swipe
            // from an app opens: hidden there, it was rebuilt as the app
            // closed into it, and its widgets' first frames back stalled the
            // close (October 21, 160-190 ms on the GUI thread).
            visible: shown || (root.page === "spaces" && root.gestureFromApp)
            enabled: shown
            opacity: !shown ? 0 : root.page === "apps" ? 1 - motion.progress : 1
            scale: root.page === "apps" ? 1 - 0.06 * motion.progress : 1
            active: root.homeWidgetsRun
            weather: shade.weather
            onLaunchApp: (app, from, icon) => root.launch(app, from, icon)
            onWeatherWanted: if (Date.now() / 1000 - (shade.weather.fetched || 0) > 1800) shade.fetchWeather("status", {})
            onWeatherOpened: shade.showDetail("weather")
            onSearchWanted: root.startSearch()
            onAskWanted: text => root.askAgent(text)
            recent: root.recentIds
            notifications: shade.notificationValues
            notificationTimes: shade.arrivedAt
            nextAlarm: alarms.nextAlarm
            navigationInset: navigation.height
            keyboardHeight: root.keyboardLayer ? root.keyboardLayer.h : 0
            onKeyboardRequested: action => root.keyboard(action)
            onNotificationAction: (command, key) => root.owlNotification(command, key)
        }
        // Up opens the drawer, down the controls shade. Not over a widget's
        // full screen (as over an app): its drags are its own, the shade
        // still comes from the status bar and Back closes it.
        DragHandler {
            id: homeDrag
            target: null
            enabled: homeDrag.active || (root.atHome && root.page === "" && !root.zooming && !shade.opened && !home.editing
                                         && home.openScreens.length === 0)
            xAxis.enabled: false
            yAxis.enabled: true
            property string mode: ""
            onActiveChanged: {
                if (active) { mode = ""; return; }
                if (mode === "up") motion.finish();
                else if (mode === "down") shade.release();
                mode = "";
            }
            onActiveTranslationChanged: {
                if (!active) return;
                const dy = activeTranslation.y;
                if (mode === "" && Math.abs(dy) < 24) return;
                if (mode === "") {
                    if (shade.opened) return;
                    if (dy < 0) { mode = "up"; root.beginDrawer("apps"); }
                    else { mode = "down"; shade.begin(); }
                }
                if (mode === "up") motion.update(-dy, -centroid.velocity.y);
                else shade.move(dy, centroid.velocity.y);
            }
            onCanceled: {
                if (mode === "up") motion.cancel();
                else if (mode === "down") shade.cancel();
                mode = "";
            }
        }
    }

    PanelWindow {
        id: drawer
        // Keep the surface mapped. Hiding it lets the next open come back as a
        // tiny top-left buffer before the layer is configured to full screen.
        visible: true
        mask: Region {
            // Home's own touches go to the home surface below (homeLayer).
            width: root.page !== "" || root.zooming || homeDrag.active || root.clearing ? drawer.width : 0
            height: root.page !== "" || root.zooming || homeDrag.active || root.clearing ? drawer.height : 0
        }
        anchors { top: true; left: true; right: true; bottom: true }
        // As home's: under the status bar, its size kept when the keyboard
        // comes; the list makes room for it.
        exclusionMode: ExclusionMode.Ignore
        margins.top: statusBar.height
        exclusiveZone: 0
        color: "transparent"
        WlrLayershell.namespace: "omarchy-mobile-drawer"
        WlrLayershell.layer: WlrLayer.Top
        // Keys only while the search is being typed in.
        WlrLayershell.keyboardFocus: root.appSearching ? WlrKeyboardFocus.OnDemand : WlrKeyboardFocus.None
        Rectangle { anchors.fill: parent; color: "black"; opacity: root.closingIntoIcon ? 0 : root.page === "spaces" ? motion.progress * 0.45 : motion.progress * 0.28 }
        TapHandler {
            enabled: root.page === "apps"
            onTapped: point => { if (point.position.y < sheet.y) root.closeDrawer(); }
        }
        Rectangle {
            id: sheet
            visible: root.page !== ""
            width: parent.width; height: parent.height
            y: root.page === "spaces" ? 0 : (1 - motion.progress) * height
            radius: root.page === "spaces" ? 0 : (motion.progress > 0.98 ? 0 : 24)
            color: root.page === "apps" ? MobileTheme.background : "transparent"
            clip: root.page !== "spaces"
            Rectangle {
                anchors.fill: parent
                visible: root.page === "spaces"
                color: "black"
                opacity: 0.32 * Math.min(1, overview.present)
            }
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: root.page === "spaces" ? 0 : 24
                // The keyboard's room, which the window no longer gives up.
                anchors.bottomMargin: root.page === "spaces" ? 0 : 24 + root.drawerKeyboardRoom
                spacing: root.page === "spaces" ? 0 : 24
                Item {
                    id: drawerHeader
                    visible: root.page === "apps"
                    Layout.fillWidth: true
                    implicitHeight: visible ? (MobileTheme.framed || root.drawerPanelActive ? 52 : 88) : 0
                    Item {
                        visible: !MobileTheme.framed && !root.drawerPanelActive
                        anchors.fill: parent
                        Text { font.family: MobileTheme.fontFamily; y: 0; text: "EXPLORE"; color: MobileTheme.accent; font.pixelSize: 11; font.letterSpacing: 2.4; font.bold: true }
                        Text { font.family: MobileTheme.fontFamily; y: 23; text: "Applications"; color: MobileTheme.foreground; font.pixelSize: 34; font.bold: true }
                        TouchButton { anchors.right: parent.right; y: 21; implicitWidth: 48; implicitHeight: 48; radius: MobileTheme.radius(24); label: "×"; textSize: 26; onClicked: root.closeDrawer() }
                    }
                    // Framed: omalauncher's drawer, a search bar with the
                    // terminal and settings beside it.
                    RowLayout {
                        visible: MobileTheme.framed || root.drawerPanelActive
                        anchors.fill: parent
                        spacing: 8
                        TouchTextField {
                            id: headerSearch
                            Layout.fillWidth: true; Layout.fillHeight: true
                            font.family: MobileTheme.fontFamily
                            placeholderText: root.agent ? "search apps · ask " + root.agent.name.toLowerCase() : "search apps"
                            color: MobileTheme.foreground; placeholderTextColor: MobileTheme.secondary
                            background: Rectangle {
                                radius: MobileTheme.radius(10)
                                color: MobileTheme.glass
                                border.width: 2
                                border.color: root.appSearching ? MobileTheme.accent : MobileTheme.outline
                            }
                            editing: root.appSearching
                            onEditingRequested: {
                                root.appSearching = true;
                                headerSearch.forceActiveFocus(Qt.MouseFocusReason);
                                root.keyboard("show");
                            }
                            onTextChanged: if (MobileTheme.framed || root.drawerPanelActive) root.appQuery = text
                            onAccepted: root.searchAccepted()
                        }
                        TouchButton { id: headerTerminal; implicitWidth: 52; Layout.fillHeight: true; radius: MobileTheme.radius(10); label: ">_"; onClicked: root.terminal(headerTerminal) }
                        TouchButton { id: headerSettings; implicitWidth: 52; Layout.fillHeight: true; radius: MobileTheme.radius(10); label: "\u{F0493}"; textSize: 22; onClicked: root.openSettings("home", headerSettings) }
                    }
                }
                WorkspaceOverview {
                    id: overview
                    enabled: root.page === "spaces" && motion.progress > 0.35
                    visible: root.page === "spaces"
                    active: visible
                    openness: motion.progress
                    captureScreen: drawer.screen
                    warmPaused: root.page !== "" || shade.opened || root.zooming || crtPower.playing || crtPower.mode === "parked"
                    Layout.fillWidth: true
                    Layout.fillHeight: visible
                    onOpenGroup: id => root.openGroup(id)
                    onCovered: root.tryReveal()
                    onMinimized: root.finishHome()
                    onPreviewReady: root.schedulePark()
                    onCloseGroup: id => root.closeGroup(id)
                    onTileGroups: (source, target) => root.tileGroups(source, target)
                    onDismissed: root.closeDrawer()
                }
                // The picked panel, in the list's place.
                Item {
                    id: panelArea
                    visible: root.page === "apps" && root.drawerPanelActive
                    Layout.fillWidth: true; Layout.fillHeight: visible
                    clip: true
                    Loader {
                        id: panelLoader
                        anchors.fill: parent
                        active: root.drawerPanelPath !== ""
                        sourceComponent: Item {
                            readonly property alias runtime: panelRuntime
                            Owl.OwlRuntime {
                                id: panelRuntime
                                file: root.drawerPanelPath
                                // The home screen (its apps, open(), ask), named through root:
                                // "home: home" here would be the runtime's own property.
                                home: root.homeScreen
                                status: MobileStatus
                                active: root.page === "apps" && motion.progress > 0
                                fullView: true
                                cols: 6
                                rows: Math.max(1, Math.round(6 * panelView.height / Math.max(1, panelView.width)))
                                tileWidth: panelView.width
                                tileHeight: panelView.height
                                screenWidth: panelView.width
                                screenHeight: panelView.height
                                query: root.appQuery
                                onFrame: panelView.frame()
                            }
                            Owl.OwlView {
                                id: panelView
                                anchors.fill: parent
                                enabled: motion.settledOpen
                                tree: panelRuntime.tree
                                bridge: ({
                                    dispatch: (id, args) => panelRuntime.dispatch(id, args),
                                    draw: (key, w, h) => panelRuntime.draw(key, w, h),
                                    image: src => panelRuntime.image(src),
                                    action: (name, args) => panelRuntime.userAction(name, args),
                                    report: message => panelRuntime.report(message)
                                })
                                host: home
                                overlay: panelArea
                                longPresses: true
                                colors: panelRuntime.viewColors
                                fontFamily: MobileTheme.fontFamily
                                iconFamily: MobileTheme.fontFamily
                                corners: MobileTheme.square ? 0 : 1
                            }
                        }
                    }
                }
                Flickable {
                    id: appList
                    enabled: motion.settledOpen
                    visible: root.page === "apps" && !root.drawerPanelActive
                    Layout.fillWidth: true; Layout.fillHeight: visible
                    clip: true; contentHeight: contents.height
                    // Android 12's stretch at the ends. A drag past an end
                    // stretches the list away from it: the content stays at
                    // the bound and verticalOvershoot reports the pull. A
                    // fling that reaches an end stretches it by the speed
                    // left at the bound, and the list springs back.
                    boundsBehavior: Flickable.DragOverBounds; boundsMovement: Flickable.StopAtBounds
                    property real absorb: 0
                    property real absorbPeak: 0
                    property bool absorbAtTop: false
                    readonly property real stretch: Math.max(absorb, 0.08 * (1 - Math.exp(-Math.abs(verticalOvershoot) / 250)))
                    // Each fling in the log (speed, distance, time) for tuning.
                    property real flickFrom: 0
                    property real flickSpeed: 0
                    property double flickAt: 0
                    onFlickStarted: { flickFrom = contentY; flickSpeed = verticalVelocity; flickAt = Date.now(); console.log("MOBILE_FLICK start v=" + Math.round(verticalVelocity) + " y=" + Math.round(contentY) + " of " + Math.round(contentHeight - height)); }
                    onFlickEnded: {
                        console.log("MOBILE_FLICK end moved=" + Math.round(contentY - flickFrom) + " ms=" + (Date.now() - flickAt) + " y=" + Math.round(contentY));
                        // Constant deceleration: v² - 2·a·distance is left at the bound.
                        const speed = Math.min(Math.abs(flickSpeed), maximumFlickVelocity);
                        const left = speed * speed - 2 * flickDeceleration * Math.abs(contentY - flickFrom);
                        if (left > 0 && (atYBeginning || atYEnd)) {
                            absorbAtTop = flickSpeed < 0;
                            absorbPeak = 0.06 * Math.min(1, Math.sqrt(left) / 6000);
                            absorbAnimation.restart();
                        }
                    }
                    SequentialAnimation {
                        id: absorbAnimation
                        NumberAnimation { target: appList; property: "absorb"; to: appList.absorbPeak; duration: 90; easing.type: Easing.OutQuad }
                        NumberAnimation { target: appList; property: "absorb"; to: 0; duration: 380; easing.type: Easing.OutCubic }
                    }
                    Column {
                        id: contents; width: parent.width; spacing: 22
                        transform: Scale {
                            origin.y: (appList.absorb > 0 ? appList.absorbAtTop : appList.verticalOvershoot < 0) ? 0 : contents.height
                            yScale: 1 + appList.stretch
                        }
                        TouchTextField {
                            id: appSearch
                            visible: root.page === "apps" && !MobileTheme.framed; width: parent.width; implicitHeight: 50
                            font.family: MobileTheme.fontFamily
                            placeholderText: "search apps"
                            color: MobileTheme.foreground; placeholderTextColor: MobileTheme.secondary
                            background: Rectangle {
                                radius: MobileTheme.radius(10)
                                color: MobileTheme.framed ? MobileTheme.glass : MobileTheme.surface
                                border.width: MobileTheme.framed ? 2 : 1
                                border.color: root.appSearching ? MobileTheme.accent : (MobileTheme.framed ? MobileTheme.outline : MobileTheme.muted)
                            }
                            editing: root.appSearching
                            onEditingRequested: {
                                root.appSearching = true;
                                appSearch.forceActiveFocus(Qt.MouseFocusReason);
                                root.keyboard("show");
                            }
                            onTextChanged: if (!MobileTheme.framed) root.appQuery = text
                            onAccepted: root.searchAccepted()
                        }
                        // What was typed, as a question for the agent.
                        Rectangle {
                            visible: root.page === "apps" && root.agent !== null && root.appQuery.trim().length > 0
                            width: parent.width; height: 48
                            radius: MobileTheme.radius(10)
                            color: askTap.pressed ? MobileTheme.muted : (MobileTheme.framed ? MobileTheme.glass : MobileTheme.surface)
                            border.width: MobileTheme.framed ? 2 : 1
                            border.color: askTap.pressed ? MobileTheme.accent : (MobileTheme.framed ? MobileTheme.outline : MobileTheme.muted)
                            Text {
                                id: askLabel
                                anchors.left: parent.left; anchors.leftMargin: 14; anchors.verticalCenter: parent.verticalCenter
                                text: "ask " + (root.agent ? root.agent.name.toLowerCase() : "") + " ›"; color: MobileTheme.accent
                                font.family: MobileTheme.fontFamily; font.pixelSize: 14; font.bold: true
                            }
                            Text {
                                anchors.left: askLabel.right; anchors.leftMargin: 10; anchors.right: parent.right; anchors.rightMargin: 14
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.appQuery.trim(); textFormat: Text.PlainText; elide: Text.ElideRight
                                color: MobileTheme.foreground; font.family: MobileTheme.fontFamily; font.pixelSize: 14
                            }
                            TapHandler { id: askTap; onTapped: root.askAgent(root.appQuery) }
                        }
                        RowLayout {
                            visible: root.page === "apps" && root.appQuery.length === 0 && !MobileTheme.framed; width: parent.width; spacing: 12
                            TouchButton { id: terminalButton; Layout.fillWidth: true; label: ">_  Terminal"; selected: true; onClicked: root.terminal(terminalButton) }
                            TouchButton { id: settingsButton; Layout.fillWidth: true; label: "Settings"; onClicked: root.openSettings("home", settingsButton) }
                        }
                        // One grid in the classic style; the framed one has
                        // omalauncher's denser grid in sections.
                        Repeater {
                            model: MobileTheme.framed
                                ? [{ title: "linux", apps: root.shownLinuxApps }, { title: "android", apps: root.shownAndroidApps }]
                                    .filter(section => section.apps.length > 0)
                                : [{ title: "", apps: root.shownApps }]
                            Column {
                                id: section
                                required property var modelData
                                width: contents.width; spacing: 10
                                Text {
                                    visible: MobileTheme.framed
                                    text: section.modelData.title; color: MobileTheme.secondary
                                    font.family: MobileTheme.fontFamily; font.pixelSize: 12
                                }
                                GridLayout {
                                    // Framed: its own width, so a section shorter than a
                                    // row keeps the grid's spacing (two Android apps were
                                    // spread across the whole row, October 19).
                                    width: MobileTheme.framed ? implicitWidth : parent.width
                                    columns: MobileTheme.framed ? 5 : 3
                                    columnSpacing: MobileTheme.framed ? 6 : 12; rowSpacing: MobileTheme.framed ? 12 : 24
                                    Repeater {
                                        model: section.modelData.apps
                                        Item {
                                            required property var modelData
                                            // Framed: fixed cells, so a short search result
                                            // keeps the grid's spacing.
                                            Layout.fillWidth: !MobileTheme.framed
                                            Layout.preferredWidth: MobileTheme.framed ? (contents.width - 4 * 6) / 5 : 1
                                            implicitHeight: MobileTheme.framed ? 88 : 116
                                            AppIcon {
                                                id: appTile
                                                anchors.horizontalCenter: parent.horizontalCenter
                                                width: MobileTheme.framed ? 54 : 66; height: width
                                                icon: modelData.icon || ""; name: modelData.name || ""; pressed: appTap.pressed
                                                framed: MobileTheme.framed; mono: MobileTheme.monoIcons
                                            }
                                            Text {
                                                font.family: MobileTheme.fontFamily
                                                anchors { top: parent.top; topMargin: appTile.height + (MobileTheme.framed ? 6 : 14); left: parent.left; right: parent.right }
                                                text: modelData.name; textFormat: Text.PlainText; color: MobileTheme.foreground
                                                font.pixelSize: MobileTheme.framed ? 11 : 13
                                                horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap; maximumLineCount: 2; elide: Text.ElideRight
                                            }
                                            // A long press puts the app on the home screen.
                                            TapHandler {
                                                id: appTap
                                                longPressThreshold: 0.5
                                                onTapped: root.launch(modelData, appTile, appTile.found ? appTile.source : "")
                                                onLongPressed: { home.addApp(modelData.id); root.closeDrawer(); }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            DrawerPull {
                anchors.fill: parent
                available: root.page === "apps" && motion.progress > 0.05 && !motion.dragging
                atTop: root.page === "spaces" || appList.atYBeginning
                headerBottom: 24 + drawerHeader.implicitHeight
                claimAtTop: 7
                blocked: root.page === "spaces" && overview.heldId !== 0
                onStarted: motion.begin()
                onMoved: (distance, velocity) => motion.update(-Math.max(0, distance), -velocity)
                onReleased: motion.finishClose()
                onCanceled: if (motion.dragging) motion.cancel()
            }
            Text {
                visible: root.page === "spaces" && root.startupError !== ""
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 40
                z: 2
                text: root.startupError
                textFormat: Text.PlainText
                color: MobileTheme.foreground
                font.family: MobileTheme.fontFamily
                font.pixelSize: 15
            }
        }
        // The snapshots' textures (root.snapshots), in the morph's window,
        // which samples them. Nearly clear and a pixel big, so each copies
        // as it is taken (in a hidden item it would wait for the morph, and
        // copy whatever the screen copy shows by then).
        Item {
            width: 1
            height: 1
            opacity: 0.004
            Repeater {
                id: snapshotPool
                model: 6
                ShaderEffectSource {
                    width: 1
                    height: 1
                    live: false
                    smooth: true
                    mipmap: true
                }
            }
        }
        AppMorph {
            id: appMorph
            anchors.fill: parent
            z: 5
            windowRect: Qt.rect(launchZoom.tileX, launchZoom.tileY, launchZoom.tileW, launchZoom.tileH)
            windowRadius: MobileTheme.radius(8)
            onGrown: root.morphGrown()
            onShrunk: {
                if (root.closingIntoIcon) {
                    root.closingIntoIcon = false;
                    root.finishHome();
                }
                overview.hideFront = false;
            }
        }
        Item {
            id: launchZoom
            anchors.fill: parent
            z: 4
            visible: growAnim.running || fadeAnim.running || t > 0.01
            property real t: 0
            property real fade: 1
            property real ix: 0
            property real iy: 0
            property real iw: 70
            property real ih: 70
            property var startedAddresses: []
            readonly property real tileX: overview.tileGap
            readonly property real tileY: overview.tileGap
            readonly property real tileW: Math.max(1, width - overview.tileGap * 2)
            readonly property real tileH: Math.max(1, height - overview.tileGap * 2)
            // A plain surface growing out of the icon (no icon of its own:
            // one in its middle looked off, October 21).
            function beginAt(x, y, w, h) {
                growAnim.duration = Math.max(1, root.motionMs(400));
                const tops = Hyprland.toplevels.values;
                const found = [];
                for (let i = 0; i < tops.length; i++) found.push(String(tops[i].address));
                startedAddresses = found;
                ix = x; iy = y; iw = Math.max(1, w); ih = Math.max(1, h);
                launchZoom.fade = 1;
                launchZoom.t = 0;
                fadeAnim.stop();
                revealApp.stop();
                growAnim.restart();
                giveUp.restart();
            }
            function newcomerReady() {
                const tops = Hyprland.toplevels.values;
                for (let i = 0; i < tops.length; i++) {
                    const window = tops[i];
                    if (startedAddresses.indexOf(String(window.address)) >= 0) continue;
                    const info = window.lastIpcObject;
                    if (info && info.mapped === false) continue;
                    const size = info && info.size;
                    if (!size || size[0] < 200 || size[1] < 200) continue;
                    if (!window.workspace || window.workspace.id !== 1) continue;
                    return true;
                }
                return false;
            }
            function finish() {
                if (fadeAnim.running || t < 0.05) return;
                fadeAnim.start();
            }
            // Android's emphasized curve (as AppMorph's), at the chosen pace.
            NumberAnimation { id: growAnim; target: launchZoom; property: "t"; to: 1; duration: 400; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.2, 0, 0, 1, 1, 1] }
            NumberAnimation { id: fadeAnim; target: launchZoom; property: "fade"; to: 0; duration: 80; easing.type: Easing.OutCubic; onFinished: launchZoom.t = 0 }
            // The new window exists before it has painted. Hold the cover
            // until that first picture is up, then let it show through.
            Timer {
                id: readyHold
                interval: 40
                repeat: true
                running: launchZoom.t > 0.05 && !fadeAnim.running && !revealApp.running
                onTriggered: if (launchZoom.newcomerReady()) revealApp.restart()
            }
            Timer { id: revealApp; interval: 420; onTriggered: launchZoom.finish() }
            // An app that never shows a new window here (one that hands its
            // request to a running copy, or fails to start) would otherwise
            // leave the cover up for good, over every app, taking the touches.
            Timer { id: giveUp; interval: 6000; onTriggered: launchZoom.finish() }
            Timer { id: launchWait; interval: 1800; running: launchZoom.t > 0.05 && !fadeAnim.running; onTriggered: launchZoom.finish() }
            Rectangle {
                x: launchZoom.ix + (launchZoom.tileX - launchZoom.ix) * launchZoom.t
                y: launchZoom.iy + (launchZoom.tileY - launchZoom.iy) * launchZoom.t
                width: launchZoom.iw + (launchZoom.tileW - launchZoom.iw) * launchZoom.t
                height: launchZoom.ih + (launchZoom.tileH - launchZoom.ih) * launchZoom.t
                radius: MobileTheme.radius(launchZoom.iw * 0.16) + (MobileTheme.radius(8) - MobileTheme.radius(launchZoom.iw * 0.16)) * launchZoom.t
                // Clear at the icon, so it starts as the home icon itself.
                color: Qt.rgba(MobileTheme.surface.r, MobileTheme.surface.g, MobileTheme.surface.b, Math.min(1, launchZoom.t * 4))
                opacity: launchZoom.fade
            }
        }
    }
    // Black under the session lock while it comes up. From the request to
    // lock until the lock surface has drawn, Hyprland draws the desktop
    // without the layers let above the lock, so the CRT's parked black
    // vanished for a few frames and the wallpaper showed through (a flash
    // after the close). This cover is not above the lock, so it is drawn
    // then; clear while the CRT plays, black once it is parked.
    PanelWindow {
        id: crtCover
        visible: crtPower.mode !== ""
        anchors { top: true; bottom: true; left: true; right: true }
        exclusionMode: ExclusionMode.Ignore
        exclusiveZone: 0
        color: crtPower.mode === "parked" ? "black" : "transparent"
        mask: Region {}
        WlrLayershell.namespace: "omarchy-mobile-crt-cover"
        WlrLayershell.layer: WlrLayer.Overlay
        WlrLayershell.keyboardFocus: WlrKeyboardFocus.None
    }
    CrtPower {
        id: crtPower
        onOpened: { root.idleRestarting = true; idleRestart.restart(); }
    }
    // Touches held by something that shows nothing: the launch cover faded
    // out but not reset, a drawer page at rest closed, or a drag whose lift
    // was lost. Each leaves the open app untouchable or the home swipe dead
    // (October 4: the terminal in front, "stuck behind", cleared only by a
    // reload). Two checks a second apart in that state log it and clear it.
    Timer {
        id: stuckCheck
        interval: 1000
        repeat: true
        running: true
        property int strikes: 0
        onTriggered: {
            const cover = launchZoom.t > 0.01 && launchZoom.fade < 0.05 && !growAnim.running && !fadeAnim.running;
            const page = root.page !== "" && motion.progress < 0.01 && !motion.moving && !navEdge.dragActive && !homeDrag.active;
            const clearingLeft = root.clearing && !clearFrame.running;
            // A home-screen drag with an app in front, or an edge drag still for
            // 10 s: a finger whose lift never came. The home drag also opens
            // the drawer's touch area over the whole screen. Qt keeps such a
            // drag active even when its handler is disabled; a reload, which
            // cleared it on October 4, makes new handlers.
            const home = homeDrag.active && !root.atHome && !motion.moving;
            const edge = navEdge.dragActive && Date.now() - navEdge.lastMove > 10000;
            if (!cover && !page && !clearingLeft && !home && !edge) { strikes = 0; return; }
            if (++strikes < 2) return;
            strikes = 0;
            console.warn("MOBILE_STUCK " + JSON.stringify(root.inputState()));
            if (cover) { fadeAnim.stop(); growAnim.stop(); launchZoom.t = 0; launchZoom.fade = 1; }
            if (page) root.closeDrawer();
            if (clearingLeft) root.clearing = false;
            if (home || edge) Quickshell.reload(false);
        }
    }
    // The link to a paired computer: notifications, texts, ringing, theme.
    // New children go at the end: the shell's reload pairs them by position.
    LinkAdapter {
        id: phoneLink
        notifications: shade.notificationValues
    }
    // Screenshots and screen recordings (omarchy-mobile-screen): Power +
    // Volume Down (PowerKey) and the power menu take them.
    property bool screenRecording: false
    function screenshot(delay) {
        Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-screen", "shot", String(delay || 0)]);
        if (!MobileStatus.dnd && MobileStatus.controls.haptics === true)
            MobileStatus.control(["vibrate", "40", "60"]);
    }
    function toggleRecording() {
        Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-screen", "record", "toggle"]);
        screenStatusLater.restart();
    }
    Timer { id: screenStatusLater; interval: 1500; onTriggered: screenStatus.running = true }
    // A recording also ends from its notification's Stop or its time limit.
    Timer { interval: 3000; repeat: true; running: root.screenRecording; onTriggered: screenStatus.running = true }
    Process {
        id: screenStatus
        command: [Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-screen", "record", "status"]
        stdout: StdioCollector {
            onStreamFinished: { try { root.screenRecording = JSON.parse(this.text).recording === true; } catch (e) {} }
        }
    }
    // A car connecting picks the music up again (CarResume.qml).
    CarResume {}
}
