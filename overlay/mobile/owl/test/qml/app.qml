// The app harness (app.sh): the real OWL app window (apps/owl/shell.qml), made inside this one in an offscreen
// Quickshell, for the .owl app in OMARCHY_MOBILE_APP_ARG (as `omarchy-mobile-app launch owl FILE` starts it). It
// checks the app compiles and draws, its title, edge and Back (`back` and `onBack`), a field taking the keys, and
// saves a picture. One app per run; app.sh runs each. Exits 1 on a failure.
import QtQuick
import Quickshell
// Quickshell knows the types of a folder only once something imports it: the window, made by URL, needs these.
import OmarchyMobile as Kit
import "owl"

ShellRoot {
    id: harness
    readonly property string shots: Quickshell.env("OWL_SHOTS") || ""
    readonly property string file: Quickshell.env("OMARCHY_MOBILE_APP_ARG") || ""
    readonly property string base: file.slice(file.lastIndexOf("/") + 1).replace(/\.owl$/, "")
    property var app: null
    property var log: []
    property int failed: 0
    property int passed: 0

    function fail(what) { failed++; log.push("FAIL " + base + ": " + what); }
    function check(condition, what) {
        if (condition) { passed++; log.push("ok " + base + ": " + what); }
        else fail(what);
    }
    function find(item, pred) {
        if (!item) return null;
        if (pred(item)) return item;
        for (let i = 0; i < item.children.length; i++) {
            const hit = find(item.children[i], pred);
            if (hit) return hit;
        }
        return null;
    }
    // The app's window, its page (the window's one child item) and its OwlView.
    property var win: null
    readonly property var pageItem: win ? win.contentItem.children[0] : null
    readonly property var view: pageItem ? find(pageItem, item => item.nodeCount !== undefined && item.bridge !== undefined) : null
    function handler(type, text) {
        let found = null;
        (function walk(n) {
            if (found || !n) return;
            if (n.type === type && n.props && n.props.text === text && n.handlers && n.handlers.onTap) found = n.handlers.onTap;
            (n.children || []).forEach(walk);
        })(app.tree);
        return found;
    }
    function tap(type, text) {
        const id = handler(type, text);
        if (!id) { fail("no " + type + " \"" + text + "\""); return; }
        view.bridge.dispatch(id, [4, 4]);
    }
    function shot(name, done) {
        if (!shots || !pageItem) { done(); return; }
        pageItem.grabToImage(result => { result.saveToFile(shots + "/" + name + ".png"); done(); });
    }

    property var steps: []
    property int waited: 0
    function then(delay, fn) { steps.push({ delay: delay, fn: fn }); }
    Timer { id: tick; interval: 100; onTriggered: harness.step() }
    Timer { interval: 30000; running: true; onTriggered: { harness.fail("timed out"); harness.finish(); } }
    function step() {
        if (!steps.length) { finish(); return; }
        const s = steps.shift();
        const more = s.fn();
        if (more === true) { steps.unshift(s); tick.interval = 100; tick.restart(); return; }
        tick.interval = steps.length ? steps[0].delay : 10;
        tick.restart();
    }

    Component.onCompleted: {
        const made = Qt.createComponent(Qt.resolvedUrl("shell.qml"));
        // Quickshell takes an exit only once the config has loaded.
        if (made.status !== Component.Ready) { fail(made.errorString()); return; }
        app = made.createObject(harness);
        win = app.window;
        then(100, () => {
            if (!app.tree && app.tree !== undefined && ++waited < 50) return true;
            check(!!app.tree, "compiles and renders");
            if (!app.tree) return;
            check(!!view && view.nodeCount > 1, "draws " + (view ? view.nodeCount : 0) + " items");
            check(win.title === app.name && app.name !== "", "the window is titled by the app's name: " + win.title);
            check(app.tree.props.title !== undefined, "its own title: " + app.tree.props.title);
        });
        then(600, () => { shot(base, () => {}); });
        if (base === "app-recipes") {
            then(200, () => {
                check(!app.canGoBack, "no way back on its first view");
                tap("Text", "soup");
            });
            then(300, () => {
                check(app.canGoBack && app.tree.props.title === "soup", "a view inside it: back holds, titled soup");
                shot("app-recipes-soup", () => {});
            });
            then(200, () => { app.goBack(); });
            then(300, () => { check(!app.canGoBack && app.tree.props.title === "recipes", "Back runs onBack, up a level"); });
        }
        if (base === "app-probe") {
            then(200, () => {
                check(app.edge === true && view.height === pageItem.height - 56, "edge: true runs it under the navigation strip");
                check(handler("Button", "one") !== null && JSON.stringify(app.tree).indexOf("inset 24") >= 0, "screenInset is the strip's: 24");
                tap("Button", "one");
            });
            then(400, () => {
                check(app.canGoBack && app.tree.props.title === "one", "back holds in a view");
                check(app.typing, "a field with focus: true takes the keys in an app");
                shot("app-probe-one", () => {});
            });
            then(200, () => { app.goBack(); });
            then(300, () => {
                check(!app.canGoBack && app.tree.props.title === "probe", "Back goes up a level");
                check(!app.typing, "and the field let go with its view");
            });
        }
        if (base === "app-notes") {
            then(300, () => { check(app.typing, "its focused field asks for the keyboard"); });
        }
        if (base === "app-photos") {
            then(100, () => { check(app.edge && view.height === pageItem.height - 56, "edge: true, to the screen's bottom"); });
        }
        if (base === "app-recipes" || base === "app-flags" || base === "app-kitchen-timer" || base === "app-todo") {
            then(100, () => { check(!app.edge && view.height === pageItem.height - 56 - app.navigationInset, "ends above the navigation strip"); });
        }
    }

    property bool finished: false
    function finish() {
        if (finished) return;
        finished = true;
        console.log(log.join("\n"));
        console.log("OWL app " + base + ": " + passed + " passed, " + failed + " failed");
        Qt.exit(failed > 0 ? 1 : 0);
    }
    Timer { interval: 300; running: true; onTriggered: harness.step() }
}
