import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Io
// Quickshell only knows the QML types of folders something imports, so the
// OWL renderer's folder is imported even though its widget is loaded by URL.
import "owl" as Owl
import "owl/OwlShared.js" as OwlShared

// The home screen: pages of app icons and widgets, under the drawer, shown
// only while no app is in front. It belongs to the phone shell alone, so a
// docked desktop session never has it. The layout is
// ~/.config/omarchy-mobile/home.json; widgets are plugins, each a folder in
// ~/.local/share/omarchy-mobile/widgets/ with manifest.json and Widget.qml
// (widgets/README.md), or omalauncher's OWL widgets: .owl files in
// ~/.config/omalauncher/widgets/ and the ones the shell ships
// (owl/README.md). OWL faces (`face "name" { }` files in the same folders)
// are whole pages left of the first, nearest first; home opens on the first
// page of tiles.
//
// Long-press anywhere to edit: drag icons and widgets (to a screen edge for
// the next page), remove them, add apps, widgets and pages, and pick the grid
// and the page transition. A long press on a tile lifts it, and the same
// finger carries it (as on Android); an app let go over the middle of another
// app makes a folder of the two, over a folder joins it. A tap on a widget
// while editing selects it: its handles resize it in whole cells. A face
// isn't edited here: a long press on one that its nodes don't take edits the
// pages of tiles.
Item {
    id: home

    // Set by the shell.
    property var apps: []
    // App IDs, newest first: the framed style shows the latest above its bar.
    property var recent: []
    readonly property var recentEntries: MobileTheme.framed
        ? recent.map(id => apps.find(app => app.id === id)).filter(entry => !!entry).slice(0, 5) : []
    property bool shown: false
    // Shown with the screen on: widgets on the current page may update.
    property bool active: false
    property var weather: ({})
    signal launchApp(var app, Item from, string icon)
    // App tiles, for an app closing into its icon (shell.qml closeIntoIcon):
    // the icon on the page in view, if the app has one there.
    property var appTiles: []
    function noteTile(tile, present) {
        const list = appTiles.filter(other => other !== tile);
        if (present) list.push(tile);
        appTiles = list;
    }
    function iconFor(appId) {
        if (editing) return null;
        // Its own conditions, not visible: that reads false while home itself
        // is hidden, as under the switcher an app closes from.
        const tile = appTiles.find(t => t.isApp && t.entry && t.entry.id === appId && t.pageCurrent);
        return tile ? tile.iconItem : null;
    }
    signal weatherWanted()
    signal weatherOpened()
    signal searchWanted()
    // An OWL widget's ask(text): the prompt bar's agent answers it.
    signal askWanted(string text)
    // For OWL widgets and faces, from the shell: its notifications (the
    // notification server's, oldest first) and when each arrived (ms by id),
    // the Clock's next alarm (Unix seconds, or null), and what the
    // navigation strip and the keyboard cover of the bottom.
    property var notifications: []
    property var notificationTimes: ({})
    property var nextAlarm: null
    property real navigationInset: 24
    property real keyboardHeight: 0
    // notification("open" | "dismiss", key) from a widget.
    signal notificationAction(string command, string key)
    // The on-screen keyboard, for a field on home that has the keys.
    signal keyboardRequested(string action)

    property bool editing: false
    // "" | apps | widgets | layout: the sheet open over the edited home.
    property string sheet: ""
    readonly property var transitions: [
        { id: "slide", label: "Slide" }, { id: "depth", label: "Depth" },
        { id: "cube", label: "Cube" }, { id: "stack", label: "Stack" },
        { id: "fade", label: "Fade" }, { id: "carousel", label: "Carousel" }
    ]
    readonly property string widgetRoot: (Quickshell.env("XDG_DATA_HOME") || Quickshell.env("HOME") + "/.local/share")
                                         + "/omarchy-mobile/widgets"
    // OWL widgets: the ones the shell ships, and omalauncher's own folder,
    // so a file made for omalauncher copies over as it is (and wins over a
    // shipped one of the same name).
    readonly property string owlShipped: (Quickshell.env("XDG_DATA_HOME") || Quickshell.env("HOME") + "/.local/share")
                                         + "/omarchy-mobile/owl-widgets"
    readonly property string owlRoot: (Quickshell.env("XDG_CONFIG_HOME") || Quickshell.env("HOME") + "/.config")
                                      + "/omalauncher/widgets"
    // Installed widgets by id: {dir, name, description, sizes: [[w, h]...]};
    // an OWL widget ("owl:<file>") has {owl, file, size, minSize} instead
    // of a folder and sizes.
    property var pluginWidgets: ({})
    readonly property var widgets: {
        const out = {};
        for (const id in pluginWidgets) out[id] = pluginWidgets[id];
        for (const id in owlCatalog.widgets) out[id] = owlCatalog.widgets[id];
        return out;
    }
    // The OWL files of both folders: widgets, faces and the drawer's apps.
    Owl.OwlCatalog {
        id: owlCatalog
        shipped: home.owlShipped
        root: home.owlRoot
        accent: String(MobileTheme.accent)
    }
    readonly property var faces: owlCatalog.faces
    readonly property int faceCount: faces.length

    property var layout: defaultLayout()
    // Who the bar's sentences go to: the shell's agents that can answer here
    // (Wisp once installed, the web ones once the browser is), and the one
    // chosen in Layout, or the first.
    property var agents: []
    property var agent: null
    // The layout's pages and items by uid.
    readonly property var byUid: {
        const out = {};
        layout.pages.forEach(page => {
            out[page.uid] = page;
            page.items.forEach(item => out[item.uid] = item);
        });
        return out;
    }
    readonly property int columns: layout.columns
    readonly property int rows: layout.rows
    readonly property int pageCount: layout.pages.length
    // The page in view, fractional while swiping: 0 is the first page of
    // tiles, the faces -1, -2, ... left of it.
    property real position: 0
    // The page of tiles in view (the first while a face is).
    readonly property int current: Math.max(0, Math.min(pageCount - 1, Math.round(position)))
    // How far paging can go left: the leftmost face (while editing, the
    // first page of tiles).
    readonly property int firstPage: editing ? 0 : -faceCount
    // 0 on the pages of tiles, 1 a page into the faces: the prompt bar and
    // the recent apps slide away with the tile pages.
    readonly property real intoFaces: Math.max(0, Math.min(1, -position))
    // The face in view, for the shell's status bar (its statusBar and
    // background); null on the pages of tiles.
    property Item faceInView: null

    // The grid's place on a page: above the page dots and the navigation
    // strip (the drawer surface itself starts below the status bar).
    readonly property real sidePad: 12
    readonly property real topPad: 12
    // The framed style keeps a prompt bar above the page dots.
    readonly property real bottomPad: MobileTheme.framed ? (recentEntries.length ? 166 : 112) : 58
    readonly property real cellW: (width - 2 * sidePad) / columns
    readonly property real cellH: (height - topPad - bottomPad) / rows
    // An app's name under its icon takes this much of the cell.
    readonly property real labelRoom: layout.labels ? 20 : 0
    // Icons nearly fill their cells (the cell's smaller side, less the name),
    // leaving a gap so neighbours never touch: Large fills the most.
    readonly property real iconFill: layout.iconScale === 0.85 ? 0.66 : layout.iconScale === 1.15 ? 0.86 : 0.76
    readonly property real iconSize: Math.floor(Math.max(28, Math.min(160, Math.min(cellW, cellH - labelRoom) * iconFill)))

    onShownChanged: if (!shown) { editing = false; closeFolder(); }
    onEditingChanged: {
        if (editing) { scan.running = true; owlCatalog.rescan(); }
        else { sheet = ""; selected = ""; cancelDrag(); tidy(); }
    }
    onPageCountChanged: if (position > pageCount - 1) goToPage(pageCount - 1)
    onFaceCountChanged: if (position < firstPage) goToPage(firstPage)

    // OWL screens open over home, newest last: the phone's Back (the shell
    // asks back()) closes the top one.
    property var openScreens: []
    readonly property bool backWanted: openScreens.length > 0 || folderOpen !== ""
    function screenShown(screen, on) {
        const rest = openScreens.filter(item => item !== screen);
        openScreens = on ? rest.concat([screen]) : rest;
    }
    function back() {
        if (folderOpen !== "") { closeFolder(); return true; }
        if (!openScreens.length) return false;
        openScreens[openScreens.length - 1].close();
        return true;
    }
    // OWL views with a field that has the keys: while there's one, home's
    // surface takes keys (shell.qml) and the on-screen keyboard shows.
    property var typingViews: []
    readonly property bool typing: typingViews.length > 0
    // Home's surface takes keys on demand (shell.qml) while a field has
    // them, and while a folder is open: the compositor gives an on-demand
    // surface the keys at a touch on it, so the tap on the folder's name
    // has to land on a surface that already asks for them.
    readonly property bool wantsKeys: typing || folderOpen !== ""
    function owlTyping(view, on) {
        const rest = typingViews.filter(item => item !== view);
        typingViews = on ? rest.concat([view]) : rest;
        keyboardRequested(typing ? keyboardMode() : "hide");
    }
    function owlKeyboard() { keyboardRequested(keyboardMode()); }
    // A terminal tile gets the keyboard with the terminal keys above it
    // (omalauncher's extra keys); another field without them.
    function keyboardMode() {
        return typingViews.some(v => v.focusedInput && v.focusedInput.objectName === "owl-terminal")
            ? "show-terminal" : "show-text";
    }
    // Home's height without the keyboard: a face whose field has the keys
    // keeps it, as on omalauncher (the keyboard covers its bottom and
    // screenInset says how much), while the surface itself gets shorter.
    property real restingHeight: 0
    onHeightChanged: if (!typing) restingHeight = height
    onTypingChanged: if (!typing) restingHeight = height
    // A long press on a face that none of its nodes took: the pages of
    // tiles, edited.
    function editFromFace() {
        editing = true;
        goToPage(0);
    }

    // ---- layout ----
    function defaultLayout() {
        const items = [{ uid: "clock", type: "widget", widget: "clock", col: 0, row: 0, w: 4, h: 2 }];
        // The framed style starts as omalauncher's home does, with the
        // system at a glance under the clock.
        if (MobileTheme.framed) items.push({ uid: "system", type: "widget", widget: "system", col: 0, row: 2, w: 4, h: 2 });
        // Version 2 adds folders ({type: "folder", name, apps: [app ids]});
        // version 1 files load as they are.
        return { version: 2, columns: 4, rows: 6, transition: "slide", labels: true, iconScale: 1,
                 agent: "wisp", pages: [{ uid: "p0", items: items }] };
    }
    function newUid() { return "i" + Date.now().toString(36) + Math.floor(Math.random() * 1e6).toString(36); }
    function whole(value, low, high, fallback) {
        return Number.isInteger(value) ? Math.max(low, Math.min(high, value)) : fallback;
    }
    // One item of home.json as this screen keeps it, or null. Apps and
    // folders take one cell; a folder holds apps only, and one with a single
    // app left is that app again.
    function cleanItem(item, seen) {
        if (!item || typeof item !== "object") return null;
        let clean = null;
        if (item.type === "app" && typeof item.app === "string") clean = { type: "app", app: item.app };
        else if (item.type === "widget" && typeof item.widget === "string") clean = { type: "widget", widget: item.widget };
        else if (item.type === "folder" && Array.isArray(item.apps)) {
            const apps = item.apps.filter((id, k, all) => typeof id === "string" && id !== "" && all.indexOf(id) === k).slice(0, 48);
            if (!apps.length) return null;
            clean = apps.length === 1 ? { type: "app", app: apps[0] }
                : { type: "folder", name: typeof item.name === "string" ? item.name.slice(0, 40) : "", apps: apps };
        }
        if (!clean) return null;
        const uid = typeof item.uid === "string" && item.uid && !seen[item.uid] ? item.uid : newUid();
        seen[uid] = true;
        clean.uid = uid;
        clean.col = whole(item.col, 0, 9, 0);
        clean.row = whole(item.row, 0, 9, 0);
        clean.w = clean.type === "widget" ? whole(item.w, 1, 6, 1) : 1;
        clean.h = clean.type === "widget" ? whole(item.h, 1, 10, 1) : 1;
        return clean;
    }
    function sanitize(raw) {
        const out = defaultLayout();
        if (!raw || typeof raw !== "object") return out;
        out.columns = whole(raw.columns, 3, 6, 4);
        out.rows = whole(raw.rows, 4, 10, 6);
        out.transition = transitions.some(t => t.id === raw.transition) ? raw.transition : "slide";
        out.labels = raw.labels !== false;
        out.iconScale = [0.85, 1, 1.15].indexOf(raw.iconScale) >= 0 ? raw.iconScale : 1;
        out.agent = typeof raw.agent === "string" && /^[a-z0-9-]{1,32}$/.test(raw.agent) ? raw.agent : "wisp";
        if (Array.isArray(raw.pages) && raw.pages.length) {
            const seen = {};
            out.pages = raw.pages.slice(0, 12).map(page => ({
                // Pages keep an id too, so the page views survive edits.
                uid: page && typeof page.uid === "string" && page.uid && !seen[page.uid] ? (seen[page.uid] = true, page.uid) : newUid(),
                items: (page && Array.isArray(page.items) ? page.items : []).map(item => cleanItem(item, seen)).filter(item => item !== null)
            }));
        }
        reflow(out);
        return out;
    }
    // Whether an item of w x h fits at col, row among items (skip: an item
    // that is moving).
    function fits(next, items, col, row, w, h, skip) {
        if (col < 0 || row < 0 || col + w > next.columns || row + h > next.rows) return false;
        return !items.some(other => other.uid !== skip && col < other.col + other.w && other.col < col + w
                                    && row < other.row + other.h && other.row < row + h);
    }
    function freeSpot(next, items, w, h) {
        for (let row = 0; row + h <= next.rows; row++)
            for (let col = 0; col + w <= next.columns; col++)
                if (fits(next, items, col, row, w, h, "")) return { col: col, row: row };
        return null;
    }
    // Puts item on the first page from start with room, or a new page.
    function placeItem(next, item, start) {
        item.w = Math.min(item.w, next.columns);
        item.h = Math.min(item.h, next.rows);
        for (let k = 0; k < next.pages.length; k++) {
            const page = (start + k) % next.pages.length;
            const spot = freeSpot(next, next.pages[page].items, item.w, item.h);
            if (spot) {
                item.col = spot.col; item.row = spot.row;
                next.pages[page].items.push(item);
                return page;
            }
        }
        item.col = 0; item.row = 0;
        next.pages.push({ uid: newUid(), items: [item] });
        return next.pages.length - 1;
    }
    // After the grid changes, items that no longer fit move to free room.
    function reflow(next) {
        const homeless = [];
        next.pages.forEach((page, index) => {
            const kept = [];
            page.items.forEach(item => {
                item.w = Math.min(item.w, next.columns);
                item.h = Math.min(item.h, next.rows);
                if (fits(next, kept, item.col, item.row, item.w, item.h, item.uid)) kept.push(item);
                else homeless.push({ item: item, page: index });
            });
            page.items = kept;
        });
        homeless.forEach(entry => placeItem(next, entry.item, entry.page));
    }
    function edit(change) {
        const next = JSON.parse(JSON.stringify(layout));
        const result = change(next);
        layout = next;
        saved = JSON.stringify(next, null, 1) + "\n";
        store.setText(saved);
        return result;
    }
    // Drops empty pages (keeping one), as editing ends.
    function tidy() {
        if (!layout.pages.some(page => !page.items.length) || layout.pages.length < 2) return;
        const keep = Math.round(position);
        edit(next => {
            next.pages = next.pages.filter(page => page.items.length);
            if (!next.pages.length) next.pages = [{ uid: newUid(), items: [] }];
        });
        position = Math.min(keep, pageCount - 1);
    }
    // The page an app is on (on its own or in a folder), or -1.
    function onHome(appId) {
        for (let p = 0; p < layout.pages.length; p++)
            if (layout.pages[p].items.some(item => (item.type === "app" && item.app === appId)
                                                   || (item.type === "folder" && item.apps.indexOf(appId) >= 0))) return p;
        return -1;
    }
    // An item of a layout by uid: {page, item}, or null.
    function findIn(next, uid) {
        for (const page of next.pages) {
            const item = page.items.find(entry => entry.uid === uid);
            if (item) return { page: page, item: item };
        }
        return null;
    }
    // From the drawer (a long press on an app) or the apps sheet.
    function addApp(appId) {
        const already = onHome(appId);
        if (already >= 0) { goToPage(already); return; }
        const page = edit(next => placeItem(next, { uid: newUid(), type: "app", app: appId, w: 1, h: 1 }, current));
        goToPage(page);
    }
    function addWidget(widgetId, w, h) {
        const page = edit(next => placeItem(next, { uid: newUid(), type: "widget", widget: widgetId, w: w, h: h }, current));
        goToPage(page);
        sheet = "";
    }
    // omalauncher's store (owl/OwlStore.qml), from the widget sheet and
    // launcher("store"). A widget it installs goes on the page in view once
    // the catalog has read its file, at its own size, as omalauncher's does.
    function openStore(kind) {
        sheet = "";
        owlStore.open(kind || "widget");
    }
    property string pendingWidget: ""
    function storeInstalled(kind, file, size, update) {
        owlCatalog.rescan();
        if (kind === "widget" && !update) pendingWidget = "owl:" + file;
    }
    function storeAddTerminal() { addOwlWidget("owl:45-terminal.owl"); }
    // A widget someone shared as a link (owl/OwlSharedPage.qml).
    function openShared(link) { owlShared.open(link); }
    function addOwlWidget(widgetId) {
        const info = widgets[widgetId];
        if (!info) { pendingWidget = widgetId; owlCatalog.rescan(); return; }
        pendingWidget = "";
        const size = widgetSizes(info)[0] || [columns, 3];
        addWidget(widgetId, size[0], size[1]);
    }
    onWidgetsChanged: if (pendingWidget && widgets[pendingWidget]) addOwlWidget(pendingWidget)
    // Edit mode's "edit" on an OWL widget, as omalauncher's: a coding agent
    // in a terminal in the widgets folder, told the file, the language
    // (README.md there) and owl-check, which draws it with live data. The
    // installed agent the user picked (omalauncher/agent) or the first of
    // omalauncher's list. A shipped widget is copied into the folder first:
    // the copy there is the one home shows.
    function editOwlWidget(widgetId) {
        const info = widgets[widgetId];
        if (!info || !info.owl) return;
        const fileName = String(info.file).split("/").pop();
        const prompt = OwlShared.editPrompt("home-screen widget", info.name, fileName);
        Quickshell.execDetached(OwlShared.agentLaunch(owlRoot, prompt, false, "edit " + fileName, String(info.file)));
        editing = false;
    }
    // The panel the swipe up opens instead of the shell's drawer (owl 11,
    // omalauncher's gestures.swipe-up), as the shell reads it, and picking one.
    property string drawerPanel: ""
    function pickDrawerPanel(name) {
        Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-owl-store", "swipe-up", name || "none"]);
    }
    // Edit mode's "share": a share link holding the widget's file, through
    // the share sheet, as omalauncher's (its QR code: the link).
    function shareOwlWidget(widgetId) {
        const info = widgets[widgetId];
        if (!info || !info.owl) return;
        const home_ = Quickshell.env("HOME");
        Quickshell.execDetached(["sh", "-c",
            'link=$("$1" link "$2" | python3 -c \'import json, sys; print(json.load(sys.stdin).get("link", ""))\') && [ -n "$link" ] && exec "$3" --text "$link"',
            "owl-share", home_ + "/.local/bin/omarchy-mobile-owl-store", String(info.file), home_ + "/.local/bin/omarchy-mobile-share"]);
    }
    function removeItem(uid) {
        edit(next => next.pages.forEach(page => page.items = page.items.filter(item => item.uid !== uid)));
    }
    // The sizes a widget comes in, on this grid. An OWL widget's are cells
    // of omalauncher's 6-column grid, mapped onto ours.
    function widgetSizes(info) {
        if (!info) return [];
        if (info.owl) return OwlShared.sizesFor(info.size, info.minSize, columns, rows, cellW, cellH);
        return pluginSizes(info);
    }
    // A plugin's sizes are cells of the 4-column grid it was made for (the
    // home's first): on a wider grid the same shapes come scaled up too, so
    // a 4 x 2 widget can still fill the width of 6 columns.
    function pluginSizes(info) {
        const listed = (info.sizes || []).filter(size => size[0] <= columns && size[1] <= rows);
        const out = listed.slice();
        if (columns > 4)
            (info.sizes || []).forEach(size => {
                const w = Math.min(columns, Math.round(size[0] * columns / 4));
                const h = Math.min(rows, Math.max(1, Math.round(size[1] * columns / 4)));
                if (!out.some(other => other[0] === w && other[1] === h)) out.push([w, h]);
            });
        return out;
    }
    // The sheet's order: the plugins, then OWL widgets by name.
    function widgetIds() {
        return Object.keys(widgets).sort((a, b) => {
            const owlA = !!widgets[a].owl, owlB = !!widgets[b].owl;
            if (owlA !== owlB) return owlA ? 1 : -1;
            return owlA ? widgets[a].name.localeCompare(widgets[b].name) : a.localeCompare(b);
        });
    }
    // ---- resizing a widget while editing ----
    // The widget selected (a tap while editing): its handles show.
    property string selected: ""
    readonly property var selectedItem: {
        if (!selected) return null;
        const page = layout.pages[current];
        return page ? page.items.find(item => item.uid === selected) || null : null;
    }
    // Its frame while a handle is held: {uid, page, col, row, w, h, start,
    // limits}; the tile follows it, home.json gets it on release.
    property var resizing: null
    // A handle is pressed: a long press there doesn't lift the tile.
    property bool gripHeld: false
    // The handles: edges and corners (top left is the remove button's).
    readonly property var grips: [{ t: true }, { b: true }, { l: true }, { r: true },
                                  { t: true, r: true }, { b: true, l: true }, { b: true, r: true }]
    // How a widget may be sized on this grid: {min: [w, h], sizes} with
    // sizes null when any size from min up will do (an OWL widget, from its
    // minSize, as omalauncher's; a plugin whose manifest gives minSize), or
    // the plugin's own list; null when it comes in one size only.
    function resizeLimits(widgetId) {
        const info = widgets[widgetId];
        if (!info) return null;
        if (info.owl) return { min: OwlShared.mapSize(info.minSize || [1, 1], columns, rows, cellW, cellH), sizes: null };
        if (Array.isArray(info.minSize))
            return { min: [Math.min(columns, info.minSize[0]), Math.min(rows, info.minSize[1])], sizes: null };
        const sizes = pluginSizes(info);
        if (sizes.length < 2) return null;
        return { min: [Math.min.apply(null, sizes.map(size => size[0])), Math.min.apply(null, sizes.map(size => size[1]))],
                 sizes: sizes };
    }
    function beginResize(item, pageIndex) {
        const limits = resizeLimits(item.widget);
        if (!limits || resizing) return;
        const start = { col: item.col, row: item.row, w: item.w, h: item.h };
        resizing = { uid: item.uid, page: pageIndex, col: item.col, row: item.row, w: item.w, h: item.h, start: start, limits: limits };
    }
    // A handle at scenePoint, holding the edges `grip` names: the frame
    // snaps to the nearest grid lines, never under the widget's least size,
    // never off the grid and never over another tile (it stops short).
    function moveResize(grip, scenePoint) {
        const r = resizing;
        const page = r ? pageAt(r.page) : null;
        if (!page) return;
        const p = page.grid.mapFromItem(null, scenePoint.x, scenePoint.y);
        const s = r.start, least = r.limits.min;
        const colLine = Math.max(0, Math.min(columns, Math.round(p.x / cellW)));
        const rowLine = Math.max(0, Math.min(rows, Math.round(p.y / cellH)));
        let x0 = s.col, x1 = s.col + s.w, y0 = s.row, y1 = s.row + s.h;
        if (grip.l) x0 = Math.min(colLine, x1 - least[0]);
        if (grip.r) x1 = Math.max(colLine, x0 + least[0]);
        if (grip.t) y0 = Math.min(rowLine, y1 - least[1]);
        if (grip.b) y1 = Math.max(rowLine, y0 + least[1]);
        const items = (layout.pages[r.page] || { items: [] }).items;
        const room = c => fits(layout, items, c.col, c.row, c.w, c.h, r.uid);
        let next = { col: x0, row: y0, w: x1 - x0, h: y1 - y0 };
        if (r.limits.sizes) {
            // Only the sizes it comes in: the nearest with room, from the
            // edges held still.
            let best = null, score = 1e9;
            for (const size of r.limits.sizes) {
                const c = { col: grip.l ? x1 - size[0] : x0, row: grip.t ? y1 - size[1] : y0, w: size[0], h: size[1] };
                const d = Math.abs(size[0] - next.w) + Math.abs(size[1] - next.h);
                if (d < score && room(c)) { best = c; score = d; }
            }
            next = best;
        }
        // Growing into another tile is refused (the frame stops short), and
        // the bar under the page says so.
        const wanted = { col: x0, row: y0, w: x1 - x0, h: y1 - y0 };
        resizeBlocked = !r.limits.sizes ? !room(wanted) : (!next || next.w !== wanted.w || next.h !== wanted.h) && !room(wanted);
        if (!next || !room(next)) return;
        if (next.col === r.col && next.row === r.row && next.w === r.w && next.h === r.h) return;
        resizing = { uid: r.uid, page: r.page, col: next.col, row: next.row, w: next.w, h: next.h, start: s, limits: r.limits };
    }
    property bool resizeBlocked: false
    // What the bar under the page says of the selected widget's sizes.
    function sizeHint(item) {
        if (!item || item.type !== "widget") return "";
        if (resizing && resizeBlocked) return "No room there: move what's in the way first";
        const limits = resizeLimits(item.widget);
        if (!limits) return widgets[item.widget] ? "It comes in one size" : "";
        if (limits.sizes) return "Drag a handle · its sizes: " + limits.sizes.map(size => size[0] + "×" + size[1]).join(", ");
        return "Drag a handle · at least " + limits.min[0] + "×" + limits.min[1];
    }
    function endResize() {
        resizeBlocked = false;
        const r = resizing;
        if (!r) return;
        const s = r.start;
        // Saved before the frame lets go, so the tile doesn't spring back.
        if (r.col !== s.col || r.row !== s.row || r.w !== s.w || r.h !== s.h)
            edit(next => {
                const found = findIn(next, r.uid);
                if (!found) return;
                found.item.col = r.col; found.item.row = r.row;
                found.item.w = r.w; found.item.h = r.h;
            });
        resizing = null;
    }

    // ---- folders ----
    // The folder open over home (its uid), and that folder in the layout.
    property string folderOpen: ""
    readonly property var openedFolder: {
        if (!folderOpen) return null;
        const found = findIn(layout, folderOpen);
        return found && found.item.type === "folder" ? found.item : null;
    }
    onOpenedFolderChanged: if (folderOpen && !openedFolder && !dragging) folderOpen = ""
    function openFolder(uid) {
        selected = "";
        folderOpen = uid;
    }
    function closeFolder() {
        if (folderView) folderView.finishNaming();
        folderOpen = "";
    }
    function renameFolder(uid, name) {
        const clean = String(name).trim().slice(0, 40);
        const found = findIn(layout, uid);
        if (!found || found.item.type !== "folder" || found.item.name === clean) return;
        edit(next => {
            const target = findIn(next, uid);
            if (target && target.item.type === "folder") target.item.name = clean;
        });
    }
    // A folder that lost an app: with one left it's that app again (in the
    // folder's cell, under the folder's uid), with none it goes.
    function settleFolder(page, folder) {
        if (folder.apps.length > 1) return;
        if (folder.apps.length === 1) {
            folder.type = "app";
            folder.app = folder.apps[0];
            delete folder.apps;
            delete folder.name;
        } else page.items = page.items.filter(item => item.uid !== folder.uid);
    }
    function addPage() {
        edit(next => next.pages.push({ uid: newUid(), items: [] }));
        goToPage(pageCount - 1);
    }
    function setOption(name, value) {
        edit(next => {
            next[name] = value;
            if (name === "columns" || name === "rows") reflow(next);
        });
    }
    function entryFor(appId) {
        return apps.find(app => app.id === appId) || DesktopEntries.byId(appId);
    }
    function open(appId, from) {
        const entry = entryFor(appId);
        if (entry) launchApp(entry, from || home, entry.icon ? Quickshell.iconPath(entry.icon, true) : "");
    }
    function widgetSource(widgetId) {
        const info = widgets[widgetId];
        if (!info) return "";
        return info.owl ? Qt.resolvedUrl("owl/OwlWidget.qml") : "file://" + info.dir + "/Widget.qml";
    }

    // What this screen last wrote, so its own write is not applied again.
    property string saved: ""
    FileView {
        id: store
        path: (Quickshell.env("XDG_CONFIG_HOME") || Quickshell.env("HOME") + "/.config") + "/omarchy-mobile/home.json"
        blockLoading: true
        printErrors: false
        atomicWrites: true
        // Edited elsewhere (by hand, or restored): applied at once.
        watchChanges: true
        onFileChanged: reload()
        onLoaded: {
            if (text() === home.saved) return;
            try { home.layout = home.sanitize(JSON.parse(text())); }
            catch (e) { console.warn("MOBILE_HOME_LAYOUT_INVALID " + e); }
        }
    }
    // Installed widget plugins: each folder's manifest.json, one line each.
    // (The OWL files are the catalog's.)
    Process {
        id: scan
        running: true
        command: ["sh", "-c", "for f in \"$1\"/*/manifest.json; do [ -f \"$f\" ] && printf '%s\\t' \"${f%/manifest.json}\" && tr -d '\\n' < \"$f\" && echo; done",
                  "scan", home.widgetRoot]
        property var found: ({})
        onStarted: found = {}
        stdout: SplitParser {
            onRead: line => {
                const tab = line.indexOf("\t");
                if (tab < 0) return;
                try {
                    const manifest = JSON.parse(line.slice(tab + 1));
                    const id = manifest.id || line.slice(0, tab).split("/").pop();
                    const sizes = (Array.isArray(manifest.sizes) ? manifest.sizes : [[2, 2]])
                        .filter(size => Array.isArray(size) && size.length === 2);
                    // minSize: any size from it up suits the widget
                    // (resized freely); without it, only its sizes.
                    const least = Array.isArray(manifest.minSize) && manifest.minSize.length === 2
                        && manifest.minSize.every(n => Number.isInteger(n) && n > 0) ? manifest.minSize : null;
                    scan.found[id] = { dir: line.slice(0, tab), name: manifest.name || id,
                                       description: manifest.description || "", sizes: sizes.length ? sizes : [[2, 2]],
                                       minSize: least };
                } catch (e) { console.warn("MOBILE_HOME_WIDGET_INVALID " + line.slice(0, tab)); }
            }
        }
        onExited: home.pluginWidgets = found
    }

    // ---- pages ----
    NumberAnimation {
        id: settle
        target: home; property: "position"
        duration: 320; easing.type: Easing.OutCubic
    }
    function goToPage(page) {
        settle.stop();
        settle.from = position;
        settle.to = Math.max(firstPage, Math.min(pageCount - 1, page));
        settle.start();
    }
    function pageAt(index) { return pages.itemAt(index); }

    // Sideways between pages; the drawer's own handler keeps the vertical.
    DragHandler {
        id: swipe
        target: null
        xAxis.enabled: true
        yAxis.enabled: false
        // While editing, a finger on a tile carries the tile, never the
        // page under it.
        enabled: home.shown && home.sheet === "" && !home.dragging && home.folderOpen === ""
                 && !(home.editing && (home.tilesHeld > 0 || home.gripHeld))
        property real from: 0
        onActiveChanged: {
            if (active) { settle.stop(); from = home.position; return; }
            const base = Math.round(from);
            const speed = centroid.velocity.x;
            home.goToPage(speed < -350 ? base + 1 : speed > 350 ? base - 1 : Math.round(home.position));
        }
        onActiveTranslationChanged: {
            if (!active) return;
            let next = from - activeTranslation.x / home.width;
            const first = home.firstPage, last = home.pageCount - 1;
            if (next < first) next = first + (next - first) * 0.3;
            else if (next > last) next = last + (next - last) * 0.3;
            home.position = next;
        }
    }
    // A long press anywhere edits; a tap on empty space ends editing. (The
    // tiles' own handlers see the same touches, so a tap on one is told
    // apart by where it fell.) A face's long presses are its own (OwlFace).
    TapHandler {
        enabled: home.shown && home.sheet === "" && home.position > -0.5 && home.folderOpen === ""
        longPressThreshold: 0.45
        onLongPressed: home.editing = true
        onTapped: point => {
            if (Date.now() - home.handledAt < 300) return;
            if (home.editing && !home.tileAt(point.position) && point.position.y > 56
                    && point.position.y < home.height - 100) {
                // The first tap off a selected widget lets it go.
                if (home.selected !== "") home.selected = "";
                else home.editing = false;
            }
        }
    }
    // When a tile or its badge last handled a tap: the background's handler
    // sees the same tap afterwards (after a removal its cell is empty).
    property double handledAt: 0
    function handled() { handledAt = Date.now(); }
    // Whether a point (in home's coordinates) falls on an icon or widget of
    // the page in view.
    function tileAt(point) {
        const page = pageAt(current);
        if (!page) return false;
        const local = page.grid.mapFromItem(home, point.x, point.y);
        const col = Math.floor(local.x / cellW), row = Math.floor(local.y / cellH);
        return (layout.pages[current] || { items: [] }).items.some(item => col >= item.col && col < item.col + item.w
                                                                    && row >= item.row && row < item.row + item.h);
    }

    Item {
        id: pager
        anchors.fill: parent
        // Editing shows the whole page smaller, with room for the tools.
        scale: home.editing ? 0.82 : 1
        Behavior on scale { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }

        // The pages and their tiles are models of uids, each delegate looking
        // its item up: Quickshell 0.3.1's ScriptModel matched objects by
        // objectProp only until the first changed one, then handed the rest
        // of the list to the delegates in order, so after a drop, a removal
        // or a new folder every tile after it took another item's place
        // (widgets started over, and slid across from their old cells).
        // Strings it diffs properly: a delegate stays with its item.
        Repeater {
            id: pages
            model: ScriptModel { values: home.layout.pages.map(page => page.uid) }
            PageSlot {
                id: page
                required property string modelData
                required property int index
                readonly property var pageData: home.byUid[modelData] || ({ uid: modelData, items: [] })
                readonly property alias grid: grid
                d: index - home.position
                // The edited page's outline.
                Rectangle {
                    anchors.fill: parent
                    anchors.topMargin: home.topPad - 8
                    anchors.bottomMargin: home.bottomPad - 22
                    radius: MobileTheme.radius(28)
                    color: "transparent"
                    border.color: MobileTheme.muted
                    border.width: 2
                    opacity: home.editing ? 0.9 : 0
                    Behavior on opacity { NumberAnimation { duration: 180 } }
                }
                Item {
                    id: grid
                    x: home.sidePad
                    y: home.topPad
                    width: home.cellW * home.columns
                    height: home.cellH * home.rows
                    // Cell guides while editing.
                    Repeater {
                        model: home.editing && page.index === home.current ? home.columns * home.rows : 0
                        Rectangle {
                            required property int index
                            x: (index % home.columns) * home.cellW + 4
                            y: Math.floor(index / home.columns) * home.cellH + 4
                            width: home.cellW - 8
                            height: home.cellH - 8
                            radius: MobileTheme.radius(16)
                            color: MobileTheme.foreground
                            opacity: 0.06
                        }
                    }
                    // Where the carried tile lands if let go now (the tiles
                    // themselves stay put while it's carried).
                    Rectangle {
                        readonly property var at: home.dropAt
                        visible: at !== null && at.page === page.index && (at.action === "move" || at.action === "swap")
                        x: at ? at.col * home.cellW + 3 : 0
                        y: at ? at.row * home.cellH + 3 : 0
                        width: home.dragged ? home.dragged.w * home.cellW - 6 : 0
                        height: home.dragged ? home.dragged.h * home.cellH - 6 : 0
                        radius: MobileTheme.radius(16)
                        color: Qt.rgba(MobileTheme.accent.r, MobileTheme.accent.g, MobileTheme.accent.b, 0.16)
                        border.color: MobileTheme.accent
                        border.width: 2
                    }
                    Repeater {
                        model: ScriptModel { values: page.pageData.items.map(item => item.uid) }
                        Tile { pageIndex: page.index; pageCurrent: Math.abs(page.d) < 0.5 }
                    }
                }
            }
        }
        // The faces, left of the first page of tiles, nearest first.
        Repeater {
            model: ScriptModel { values: home.faces; objectProp: "file" }
            PageSlot {
                id: facePage
                required property var modelData
                required property int index
                readonly property bool inView: Math.abs(d) < 0.5
                d: -(index + 1) - home.position
                // While one of its fields has the keys the page keeps its
                // height, its bottom under the keyboard.
                height: face.typing ? Math.max(pager.height, home.restingHeight) : pager.height
                onInViewChanged: {
                    if (inView) home.faceInView = face;
                    else if (home.faceInView === face) home.faceInView = null;
                }
                Component.onDestruction: if (home.faceInView === face) home.faceInView = null
                Owl.OwlFace {
                    id: face
                    anchors.fill: parent
                    host: home
                    file: facePage.modelData.file
                    active: home.active && facePage.inView
                    inset: face.typing ? Math.max(home.keyboardHeight, home.restingHeight - home.height) : home.navigationInset
                }
            }
        }
    }

    // The framed style's prompt bar, as omalauncher's: one bar to find an app
    // or ask the agent (Layout → Ask: Wisp, the phone's own assistant, or a
    // web one). A tap opens the drawer typing; the microphone opens Wisp.
    Rectangle {
        id: promptBar
        visible: MobileTheme.framed && !home.editing
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.leftMargin: home.sidePad + 4
        anchors.rightMargin: home.sidePad + 4
        anchors.bottomMargin: 52
        height: 46
        // It goes with the first page of tiles as a face comes in.
        transform: Translate { x: home.intoFaces * home.width }
        radius: MobileTheme.radius(10)
        color: MobileTheme.glass
        border.width: 2
        border.color: promptTap.pressed ? MobileTheme.accent : MobileTheme.outline
        Text {
            anchors.left: parent.left
            anchors.leftMargin: 14
            anchors.verticalCenter: parent.verticalCenter
            text: home.agent ? "search apps · ask " + home.agent.name.toLowerCase() : "search apps"
            color: MobileTheme.secondary
            opacity: 0.8
            font.family: MobileTheme.fontFamily
            font.pixelSize: 14
        }
        TapHandler {
            id: promptTap
            // Both handlers see a tap on the microphone.
            onTapped: point => { if (!micArea.visible || point.position.x < micArea.x) home.searchWanted(); }
        }
        Item {
            id: micArea
            visible: home.agent !== null && home.agent.id === "wisp"
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 48
            Text {
                anchors.centerIn: parent
                text: "\u{F036C}"
                color: micTap.pressed ? MobileTheme.foreground : MobileTheme.accent
                font.family: MobileTheme.fontFamily
                font.pixelSize: 20
            }
            TapHandler {
                id: micTap
                onTapped: home.open("wisp", promptBar)
            }
        }
    }

    // The apps opened last, above the bar, as omalauncher has them.
    Row {
        visible: MobileTheme.framed && !home.editing && home.recentEntries.length > 0
        anchors.left: promptBar.left
        anchors.bottom: promptBar.top
        anchors.bottomMargin: 10
        spacing: 8
        transform: Translate { x: home.intoFaces * home.width }
        Repeater {
            model: home.recentEntries
            AppIcon {
                id: recentIcon
                required property var modelData
                width: 44; height: 44
                icon: modelData.icon || ""; name: modelData.name || ""; pressed: recentTap.pressed
                framed: true; mono: MobileTheme.monoIcons
                TapHandler {
                    id: recentTap
                    onTapped: home.launchApp(recentIcon.modelData, recentIcon, recentIcon.found ? recentIcon.source : "")
                }
            }
        }
    }

    // Page dots, above the navigation strip: the faces as rings, left of
    // the pages of tiles (not while editing, which stays on those). A face
    // has the whole screen, so they fade on one.
    Row {
        id: dots
        readonly property int faces: home.editing ? 0 : home.faceCount
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 34
        spacing: 8
        visible: dots.faces + home.pageCount > 1 || home.editing
        opacity: 1 - home.intoFaces
        Repeater {
            model: dots.faces + home.pageCount
            Rectangle {
                required property int index
                readonly property int page: index - dots.faces
                readonly property bool here: page === Math.max(home.firstPage, Math.min(home.pageCount - 1, Math.round(home.position)))
                readonly property bool ring: page < 0 && !here
                width: here ? 18 : 7
                height: 7
                radius: MobileTheme.radius(4)
                color: ring ? "transparent" : here ? MobileTheme.accent : MobileTheme.foreground
                border.width: ring ? 1.5 : 0
                border.color: MobileTheme.foreground
                opacity: here ? 1 : 0.45
                Behavior on width { NumberAnimation { duration: 160 } }
            }
        }
    }

    // ---- moving an item ----
    // Fingers on tiles (each tile's PointHandler counts its own).
    property int tilesHeld: 0
    // The item a finger carries: {uid, type, app, widget, apps, name, w, h,
    // page (the page it's lifted from), folder (the folder an app comes out
    // of), fx, fy (where the finger holds it, as fractions of its size),
    // moved, tile (its tile, drawn under the finger), fresh (lifted outside
    // edit mode: the drop ends editing, as on Android)}. Nothing in the
    // layout changes until it's let go: only the carried tile moves, and the
    // cell it would land in lights up.
    property var dragged: null
    readonly property bool dragging: dragged !== null
    property point dragPoint: Qt.point(0, 0)
    property point dragStart: Qt.point(0, 0)
    // Where it lands if let go now: {page, col, row, action: move | swap |
    // folder | none, other: the uid it trades places with or joins}.
    property var dropAt: null
    // The tile just let go takes its new cell at once rather than sliding
    // there from where it was lifted.
    property string landed: ""
    Timer { id: landing; interval: 150; onTriggered: home.landed = "" }

    // point: where the finger first held it, in home's coordinates.
    function beginDrag(item, pageIndex, tile, point, fresh) {
        if (dragged) return;
        const corner = tile.mapToItem(home, 0, 0);
        const far = tile.mapToItem(home, tile.width, tile.height);
        selected = "";
        dragged = { uid: item.uid, type: item.type, app: item.app || "", widget: item.widget || "",
                    apps: item.apps || [], name: item.name || "", w: item.w, h: item.h, page: pageIndex, folder: "",
                    fx: far.x > corner.x ? Math.max(0, Math.min(1, (point.x - corner.x) / (far.x - corner.x))) : 0.5,
                    fy: far.y > corner.y ? Math.max(0, Math.min(1, (point.y - corner.y) / (far.y - corner.y))) : 0.5,
                    moved: false, tile: tile, fresh: !!fresh };
        dragStart = point;
        dragPoint = point;
        dropAt = null;
    }
    // A long press on a tile: editing starts (if it hadn't) and the same
    // finger carries the tile.
    function lift(item, pageIndex, tile, point) {
        if (dragged || gripHeld) return;
        const fresh = !editing;
        editing = true;
        beginDrag(item, pageIndex, tile, point, fresh);
    }
    // A long press on an app in the open folder: it comes out, carried.
    function liftFromFolder(folderUid, appId, point) {
        if (dragged) return;
        const fresh = !editing;
        editing = true;
        selected = "";
        dragged = { uid: newUid(), type: "app", app: appId, widget: "", apps: [], name: "", w: 1, h: 1, page: current,
                    folder: folderUid, out: false, fx: 0.5, fy: 0.5, moved: false, tile: null, fresh: fresh };
        dragStart = point;
        dragPoint = point;
        dropAt = null;
    }
    function moveDrag(point) {
        if (!dragged) return;
        dragPoint = point;
        if (!dragged.moved && Math.abs(point.x - dragStart.x) + Math.abs(point.y - dragStart.y) > 14)
            dragged = Object.assign({}, dragged, { moved: true });
        // An app lifted in its folder stays in it while the finger stays
        // over the folder; leaving it closes the folder, as on Android.
        if (dragged.folder && !dragged.out) {
            const inside = folderPanel.mapFromItem(home, point.x, point.y);
            if (folderPanel.contains(inside)) return;
            dragged = Object.assign({}, dragged, { out: true });
        }
        if (!dragged.moved) return;
        const target = dropTarget(point);
        if (JSON.stringify(target) !== JSON.stringify(dropAt)) dropAt = target;
        const edge = 28;
        if (point.x < edge || point.x > width - edge) { if (!flip.running) flip.start(); }
        else flip.stop();
    }
    // The carried tile's page went away mid-drag: nothing moves.
    function cancelDrag() {
        flip.stop();
        dragged = null;
        dropAt = null;
    }
    // Where the carried item would land with the finger at point, on the
    // page in view.
    function dropTarget(point) {
        const moving = dragged;
        const page = pageAt(current);
        if (!moving || !page) return null;
        const items = (layout.pages[current] || { items: [] }).items;
        const across = moving.w * cellW * pager.scale, down = moving.h * cellH * pager.scale;
        const left = point.x - moving.fx * across, top = point.y - moving.fy * down;
        // An app held over the middle of another app or a folder joins it.
        if (moving.type === "app") {
            const middle = page.grid.mapFromItem(home, left + across / 2, top + down / 2);
            const mc = middle.x / cellW, mr = middle.y / cellH;
            const under = items.find(other => other.uid !== moving.uid && (other.type === "app" || other.type === "folder")
                                     && other.col === Math.floor(mc) && other.row === Math.floor(mr));
            if (under && Math.abs(mc - under.col - 0.5) < 0.3 && Math.abs(mr - under.row - 0.5) < 0.3
                    && under.uid !== moving.folder && !(under.type === "app" && under.app === moving.app))
                return { page: current, col: under.col, row: under.row, action: "folder", other: under.uid };
        }
        // Otherwise the cell its top-left corner is nearest.
        const corner = page.grid.mapFromItem(home, left, top);
        const col = Math.max(0, Math.min(columns - moving.w, Math.round(corner.x / cellW)));
        const row = Math.max(0, Math.min(rows - moving.h, Math.round(corner.y / cellH)));
        if (fits(layout, items, col, row, moving.w, moving.h, moving.uid))
            return { page: current, col: col, row: row, action: "move", other: "" };
        // Onto an item of its size on its own page: they trade places.
        const other = items.find(entry => entry.uid !== moving.uid && entry.col === col && entry.row === row
                                           && entry.w === moving.w && entry.h === moving.h);
        if (other && moving.page === current && !moving.folder)
            return { page: current, col: col, row: row, action: "swap", other: other.uid };
        return { page: current, col: col, row: row, action: "none", other: "" };
    }
    function endDrag() {
        flip.stop();
        const moving = dragged;
        if (!moving) return;
        // The release that ends it isn't a tap for anything else.
        handled();
        const target = moving.moved ? dropTarget(dragPoint) : null;
        dragged = null;
        dropAt = null;
        // Lifted and let go where it was: a widget is selected (its handles
        // show); an app from a folder (let go over the folder) stays in it.
        if (moving.folder && !moving.out) {
            if (moving.fresh) editing = false;
            return;
        }
        if (!moving.moved) {
            if (moving.type === "widget") selected = moving.uid;
            return;
        }
        if (moving.folder) folderOpen = "";
        if (target && (target.action !== "none" || moving.folder)) {
            landed = moving.uid;
            landing.restart();
            edit(next => dropInto(next, moving, target));
        }
        // Lifted outside edit mode: the drop ends it, as on Android.
        if (moving.fresh) editing = false;
    }
    // The drop, on a copy of the layout. Items keep their order (and their
    // tiles) when they move on their page.
    function dropInto(next, moving, target) {
        const there = next.pages[target.page];
        if (!there) return;
        let item = null, from = null;
        if (moving.folder) {
            const source = findIn(next, moving.folder);
            if (!source || source.item.type !== "folder") return;
            source.item.apps = source.item.apps.filter(id => id !== moving.app);
            settleFolder(source.page, source.item);
            item = { uid: moving.uid, type: "app", app: moving.app, col: 0, row: 0, w: 1, h: 1 };
        } else {
            const found = findIn(next, moving.uid);
            if (!found) return;
            item = found.item;
            from = found.page;
        }
        if (target.action === "folder") {
            const under = there.items.find(entry => entry.uid === target.other);
            if (!under || item.type !== "app") return;
            if (from) from.items = from.items.filter(entry => entry.uid !== item.uid);
            if (under.type === "folder") {
                if (under.apps.indexOf(item.app) < 0) under.apps.push(item.app);
            } else {
                // Two apps make a folder, in the cell (and under the uid) of
                // the one dropped on.
                under.type = "folder";
                under.name = "";
                under.apps = [under.app, item.app];
                delete under.app;
            }
            return;
        }
        if (target.action === "swap") {
            const other = there.items.find(entry => entry.uid === target.other);
            if (!other || from !== there) return;
            other.col = item.col;
            other.row = item.row;
            item.col = target.col;
            item.row = target.row;
            return;
        }
        if (target.action === "move" && (from === there || fits(next, there.items, target.col, target.row, item.w, item.h, item.uid))) {
            item.col = target.col;
            item.row = target.row;
            if (from !== there) {
                if (from) from.items = from.items.filter(entry => entry.uid !== item.uid);
                there.items.push(item);
            }
            return;
        }
        // An app out of a folder with no room where it was let go: the
        // first free cell.
        if (moving.folder) placeItem(next, item, target.page);
    }
    // Held at a screen edge, a moved item turns the page; past the last page
    // it makes a new one.
    Timer {
        id: flip
        interval: 550
        repeat: true
        onTriggered: {
            if (!home.dragging) { stop(); return; }
            if (home.dragPoint.x < 40) home.goToPage(home.current - 1);
            else if (home.current < home.pageCount - 1) home.goToPage(home.current + 1);
            // One new page past the last, not one more for each moment held.
            else if (home.layout.pages[home.current].items.length) home.addPage();
            home.dropAt = null;
        }
    }
    // What follows the finger: the tile itself (its cell stays empty), or
    // an app out of a folder, which has no tile.
    Item {
        id: carried
        visible: home.dragging
        z: 50
        readonly property real across: home.dragged ? home.dragged.w * home.cellW * pager.scale : 0
        readonly property real down: home.dragged ? home.dragged.h * home.cellH * pager.scale : 0
        x: home.dragPoint.x - (home.dragged ? home.dragged.fx * across : 0)
        y: home.dragPoint.y - (home.dragged ? home.dragged.fy * down : 0)
        width: across
        height: down
        // Lifted a little off the page.
        scale: home.dragging ? 1.06 : 1
        Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
        ShaderEffectSource {
            anchors.fill: parent
            sourceItem: home.dragged && home.dragged.tile ? home.dragged.tile : null
            visible: sourceItem !== null
            hideSource: true
            live: true
            smooth: true
        }
        AppIcon {
            readonly property var entry: home.dragged && !home.dragged.tile && home.dragged.app ? home.entryFor(home.dragged.app) : null
            visible: entry !== null
            anchors.centerIn: parent
            width: home.iconSize * pager.scale
            height: width
            icon: entry && entry.icon ? entry.icon : ""
            name: entry ? (entry.name || "") : ""
            framed: MobileTheme.framed
            mono: MobileTheme.monoIcons
        }
    }

    // ---- editing tools ----
    RowLayout {
        visible: home.editing && home.sheet === ""
        anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 14; rightMargin: 14; topMargin: 6 }
        spacing: 8
        TouchButton { Layout.fillWidth: true; implicitHeight: 42; textSize: 14; label: "Apps"; onClicked: home.sheet = "apps" }
        TouchButton { Layout.fillWidth: true; implicitHeight: 42; textSize: 14; label: "Widgets"; onClicked: { scan.running = true; home.sheet = "widgets"; } }
        TouchButton { Layout.fillWidth: true; implicitHeight: 42; textSize: 14; label: "Layout"; onClicked: home.sheet = "layout" }
        TouchButton { Layout.fillWidth: true; implicitHeight: 42; textSize: 14; label: "Done"; selected: true; onClicked: home.editing = false }
    }
    // Under the page: a new page, or what a selected widget can do (its
    // handles resize it), as omalauncher's action bar, and its sizes.
    Text {
        visible: home.editing && home.sheet === "" && !home.dragging && text !== ""
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 98
        width: parent.width - 32
        horizontalAlignment: Text.AlignHCenter
        text: home.sizeHint(home.selectedItem)
        color: home.resizeBlocked ? MobileTheme.danger : MobileTheme.secondary
        font.family: MobileTheme.fontFamily
        font.pixelSize: 13
        elide: Text.ElideRight
        style: Text.Raised
        styleColor: Qt.rgba(0, 0, 0, 0.6)
    }
    Row {
        readonly property var picked: home.selectedItem
        readonly property bool owl: picked !== null && String(picked.widget).indexOf("owl:") === 0 && !!home.widgets[picked.widget]
        visible: home.editing && home.sheet === "" && !home.dragging
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 52
        spacing: 10
        TouchButton { visible: parent.picked === null; implicitWidth: 132; implicitHeight: 40; textSize: 13; label: "+ Page"; onClicked: home.addPage() }
        TouchButton {
            visible: parent.picked !== null
            implicitWidth: 100; implicitHeight: 40; textSize: 13; label: "Remove"
            onClicked: { const uid = home.selected; home.selected = ""; home.removeItem(uid); }
        }
        TouchButton { visible: parent.owl; implicitWidth: 100; implicitHeight: 40; textSize: 13; label: "Edit"; onClicked: home.editOwlWidget(parent.picked.widget) }
        TouchButton { visible: parent.owl; implicitWidth: 100; implicitHeight: 40; textSize: 13; label: "Share"; onClicked: home.shareOwlWidget(parent.picked.widget) }
    }

    // A sheet over the edited home: the apps to add, the widgets, the layout.
    Rectangle {
        id: sheetView
        visible: home.sheet !== ""
        z: 60
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom; top: parent.top; topMargin: 6 }
        color: MobileTheme.background
        radius: MobileTheme.radius(24)
        border.color: MobileTheme.muted
        border.width: 1
        // Touches stay in the sheet.
        TapHandler {}
        DragHandler { target: null; xAxis.enabled: true; yAxis.enabled: false }
        RowLayout {
            id: sheetHeader
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 20 }
            Text {
                Layout.fillWidth: true
                text: home.sheet === "apps" ? "Add apps" : home.sheet === "widgets" ? "Add a widget" : "Home layout"
                color: MobileTheme.foreground
                font.family: MobileTheme.fontFamily
                font.pixelSize: 24
                font.bold: true
            }
            TouchButton {
                visible: home.sheet === "widgets"
                implicitWidth: 92; implicitHeight: 42; textSize: 14; label: "Store"
                onClicked: home.openStore("widget")
            }
            TouchButton { implicitWidth: 92; implicitHeight: 42; textSize: 14; label: "Done"; selected: true; onClicked: home.sheet = "" }
        }
        Flickable {
            anchors { left: parent.left; right: parent.right; top: sheetHeader.bottom; bottom: parent.bottom; margins: 20; topMargin: 16 }
            clip: true
            contentHeight: sheetBody.implicitHeight + 40
            boundsBehavior: Flickable.StopAtBounds
            ColumnLayout {
                id: sheetBody
                width: parent.width
                spacing: 16

                // Apps: tap to add (a tick for those on home already).
                GridLayout {
                    visible: home.sheet === "apps"
                    Layout.fillWidth: true
                    columns: 4
                    rowSpacing: 18
                    columnSpacing: 8
                    Repeater {
                        model: home.sheet === "apps" ? home.apps : []
                        Item {
                            id: pick
                            required property var modelData
                            readonly property bool added: home.onHome(modelData.id) >= 0
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            implicitHeight: 96
                            AppIcon {
                                id: pickTile
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 58; height: 58
                                icon: pick.modelData.icon || ""
                                name: pick.modelData.name || ""
                                pressed: pickTap.pressed
                                opacity: pick.added ? 0.55 : 1
                                // On the home screen already.
                                Rectangle {
                                    visible: pick.added
                                    anchors { right: parent.right; top: parent.top; margins: -6 }
                                    width: 22; height: 22
                                    radius: MobileTheme.radius(11)
                                    color: MobileTheme.accent
                                    Text { anchors.centerIn: parent; text: "✓"; color: MobileTheme.background; font.pixelSize: 13; font.bold: true }
                                }
                            }
                            Text {
                                anchors { top: pickTile.bottom; topMargin: 6; left: parent.left; right: parent.right }
                                text: pick.modelData.name
                                textFormat: Text.PlainText
                                color: MobileTheme.foreground
                                font.family: MobileTheme.fontFamily; font.pixelSize: 11
                                horizontalAlignment: Text.AlignHCenter
                                elide: Text.ElideRight
                            }
                            TapHandler { id: pickTap; onTapped: home.addApp(pick.modelData.id) }
                        }
                    }
                }

                // Widgets: one row each, a button for each size it comes in.
                Repeater {
                    model: home.sheet === "widgets" ? home.widgetIds() : []
                    Rectangle {
                        id: widgetRow
                        required property string modelData
                        readonly property var info: home.widgets[modelData]
                        Layout.fillWidth: true
                        implicitHeight: widgetColumn.implicitHeight + 28
                        radius: MobileTheme.radius(18)
                        color: MobileTheme.surface
                        ColumnLayout {
                            id: widgetColumn
                            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 14 }
                            spacing: 8
                            Text {
                                text: widgetRow.info.name
                                color: MobileTheme.foreground
                                font.family: MobileTheme.fontFamily; font.pixelSize: 17; font.bold: true
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: text !== ""
                                text: widgetRow.info.description
                                color: MobileTheme.secondary
                                font.family: MobileTheme.fontFamily; font.pixelSize: 13
                                wrapMode: Text.WordWrap
                            }
                            Flow {
                                Layout.fillWidth: true
                                spacing: 8
                                Repeater {
                                    model: home.widgetSizes(widgetRow.info)
                                    TouchButton {
                                        required property var modelData
                                        implicitWidth: 76; implicitHeight: 40; textSize: 14
                                        label: modelData[0] + " × " + modelData[1]
                                        onClicked: home.addWidget(widgetRow.modelData, modelData[0], modelData[1])
                                    }
                                }
                            }
                        }
                    }
                }
                Text {
                    visible: home.sheet === "widgets" && Object.keys(home.widgets).length === 0
                    text: "No widgets are installed."
                    color: MobileTheme.secondary
                    font.family: MobileTheme.fontFamily; font.pixelSize: 14
                }

                // Layout: the grid, icons, labels, the page transition and
                // who the bar's sentences go to.
                Stepper { visible: home.sheet === "layout"; label: "Columns"; value: home.columns; minimum: 3; maximum: 6; onPicked: v => home.setOption("columns", v) }
                Stepper { visible: home.sheet === "layout"; label: "Rows"; value: home.rows; minimum: 4; maximum: 10; onPicked: v => home.setOption("rows", v) }
                Text {
                    visible: home.sheet === "layout"
                    text: "Icon size"
                    color: MobileTheme.secondary; font.family: MobileTheme.fontFamily; font.pixelSize: 15
                }
                RowLayout {
                    visible: home.sheet === "layout"
                    Layout.fillWidth: true
                    spacing: 8
                    Repeater {
                        model: [{ label: "Small", value: 0.85 }, { label: "Medium", value: 1 }, { label: "Large", value: 1.15 }]
                        TouchButton {
                            required property var modelData
                            Layout.fillWidth: true; implicitHeight: 44; textSize: 14
                            label: modelData.label
                            selected: (home.layout.iconScale || 1) === modelData.value
                            onClicked: home.setOption("iconScale", modelData.value)
                        }
                    }
                }
                RowLayout {
                    visible: home.sheet === "layout"
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: "App names under icons"
                        color: MobileTheme.secondary; font.family: MobileTheme.fontFamily; font.pixelSize: 15
                    }
                    TouchButton {
                        implicitWidth: 84; implicitHeight: 44; textSize: 14
                        label: home.layout.labels ? "On" : "Off"
                        selected: home.layout.labels
                        onClicked: home.setOption("labels", !home.layout.labels)
                    }
                }
                Text {
                    visible: home.sheet === "layout" && home.agents.length > 1
                    text: "Ask"
                    color: MobileTheme.secondary; font.family: MobileTheme.fontFamily; font.pixelSize: 15
                }
                GridLayout {
                    visible: home.sheet === "layout" && home.agents.length > 1
                    Layout.fillWidth: true
                    columns: 3
                    rowSpacing: 8
                    columnSpacing: 8
                    Repeater {
                        model: home.agents
                        TouchButton {
                            required property var modelData
                            Layout.fillWidth: true; implicitHeight: 44; textSize: 14
                            label: modelData.name
                            selected: home.agent !== null && home.agent.id === modelData.id
                            onClicked: home.setOption("agent", modelData.id)
                        }
                    }
                }
                Text {
                    visible: home.sheet === "layout"
                    text: "App drawer"
                    color: MobileTheme.secondary; font.family: MobileTheme.fontFamily; font.pixelSize: 15
                }
                RowLayout {
                    visible: home.sheet === "layout"
                    Layout.fillWidth: true
                    spacing: 8
                    // The shell's own, or omalauncher's drawer.owl: an OWL
                    // panel anyone (or an agent) can change.
                    Repeater {
                        model: [{ label: "Omarchy", file: "" }, { label: "omalauncher", file: "drawer.owl" }]
                        TouchButton {
                            required property var modelData
                            Layout.fillWidth: true; implicitHeight: 44; textSize: 14
                            label: modelData.label
                            selected: home.drawerPanel === modelData.file
                            onClicked: home.pickDrawerPanel(modelData.file)
                        }
                    }
                }
                Text {
                    visible: home.sheet === "layout"
                    text: "Page transition"
                    color: MobileTheme.secondary; font.family: MobileTheme.fontFamily; font.pixelSize: 15
                }
                GridLayout {
                    visible: home.sheet === "layout"
                    Layout.fillWidth: true
                    columns: 3
                    rowSpacing: 8
                    columnSpacing: 8
                    Repeater {
                        model: home.transitions
                        TouchButton {
                            required property var modelData
                            Layout.fillWidth: true; implicitHeight: 44; textSize: 14
                            label: modelData.label
                            selected: home.layout.transition === modelData.id
                            onClicked: {
                                home.setOption("transition", modelData.id);
                                // Show it off when there is a page to go to.
                                if (home.pageCount > 1) home.goToPage(home.current === home.pageCount - 1 ? home.current - 1 : home.current + 1);
                            }
                        }
                    }
                }
            }
        }
    }

    // ---- one page's place ----
    // Where a page sits while paging, d pages from the one in view, and how
    // it turns for the chosen transition.
    component PageSlot: Item {
        id: slot
        property real d: 0
        readonly property string kind: home.layout.transition
        width: pager.width
        height: pager.height
        visible: Math.abs(d) < 0.999
        z: kind === "stack" ? (d > 0 ? 1 : 0) : kind === "depth" ? (d < 0 ? 1 : 0) : 0
        x: kind === "fade" ? 0 : kind === "depth" ? (d < 0 ? d * width : 0)
           : kind === "stack" ? (d > 0 ? d * width : 0) : d * width
        opacity: kind === "fade" ? 1 - Math.abs(d) : kind === "depth" && d > 0 ? 1 - d : 1
        scale: kind === "depth" && d > 0 ? 0.75 + 0.25 * (1 - d) : kind === "stack" && d < 0 ? 1 + d * 0.1 : 1
        transform: [
            Rotation {
                // The cube turns about the edge the two pages share.
                origin.x: slot.d < 0 ? slot.width : 0
                origin.y: slot.height / 2
                axis { x: 0; y: 1; z: 0 }
                angle: slot.kind === "cube" ? slot.d * 70 : 0
            },
            Rotation {
                // The carousel swings about a point below the screen.
                origin.x: slot.width / 2
                origin.y: slot.height * 1.6
                angle: slot.kind === "carousel" ? slot.d * 22 : 0
            }
        ]
        // The page behind a stacked page dims.
        Rectangle {
            anchors.fill: parent
            color: "black"
            opacity: slot.kind === "stack" && slot.d < 0 ? -slot.d * 0.35 : 0
            visible: opacity > 0
            z: 2
        }
    }

    // ---- one icon, folder or widget ----
    component Tile: Item {
        id: tile
        // The item's uid; the item itself comes from the layout.
        required property string modelData
        readonly property var item: home.byUid[modelData] || ({ uid: modelData, type: "", col: 0, row: 0, w: 1, h: 1 })
        property int pageIndex: 0
        property bool pageCurrent: false
        readonly property bool isApp: item.type === "app"
        readonly property bool isFolder: item.type === "folder"
        readonly property bool isWidget: item.type === "widget"
        readonly property bool isOwl: isWidget && String(item.widget).indexOf("owl:") === 0
        readonly property var entry: isApp ? home.entryFor(item.app) : null
        readonly property Item iconItem: iconTile
        Component.onCompleted: home.noteTile(tile, true)
        readonly property bool moving: home.dragging && home.dragged.uid === modelData
        readonly property bool picked: home.editing && home.selected === modelData
        readonly property bool resized: home.resizing !== null && home.resizing.uid === modelData
        // An app carried over it, about to make a folder with it (or join it).
        readonly property bool joining: home.dropAt !== null && home.dropAt.action === "folder" && home.dropAt.other === modelData
        // Its cells: the layout's, or the frame while a handle is held.
        readonly property var cell: resized ? home.resizing : item
        x: cell.col * home.cellW
        y: cell.row * home.cellH
        width: cell.w * home.cellW
        height: cell.h * home.cellH
        // The selected widget's handles reach over its neighbours.
        z: picked ? 2 : 0
        visible: item.type !== "" && (!isApp || entry !== null)
        // Tiles slide when the grid or a trade moves them; the one just let
        // go, or being resized, takes its place at once.
        Behavior on x { enabled: home.editing && !tile.resized && home.landed !== tile.modelData; NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
        Behavior on y { enabled: home.editing && !tile.resized && home.landed !== tile.modelData; NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }

        // Under an app or folder that an app is carried over: a folder's
        // backing grows in.
        Rectangle {
            anchors.centerIn: iconTile
            width: home.iconSize * 1.22
            height: width
            radius: MobileTheme.radius(width * 0.24)
            color: Qt.rgba(MobileTheme.accent.r, MobileTheme.accent.g, MobileTheme.accent.b, 0.28)
            border.color: MobileTheme.accent
            border.width: 2
            opacity: tile.joining ? 1 : 0
            scale: tile.joining ? 1 : 0.7
            visible: opacity > 0
            Behavior on opacity { NumberAnimation { duration: 140 } }
            Behavior on scale { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        }
        // An app: its icon, full size, its name under it.
        AppIcon {
            id: iconTile
            visible: tile.isApp
            anchors.horizontalCenter: parent.horizontalCenter
            y: Math.max(2, (parent.height - height - home.labelRoom) / 2)
            width: home.iconSize
            height: home.iconSize
            icon: tile.entry && tile.entry.icon ? tile.entry.icon : ""
            name: tile.entry ? (tile.entry.name || "") : ""
            pressed: tap.pressed && !home.editing
            framed: MobileTheme.framed
            mono: MobileTheme.monoIcons
        }
        // A folder: its first apps, small, in the icon's place.
        FolderFace {
            visible: tile.isFolder
            x: iconTile.x
            y: iconTile.y
            width: home.iconSize
            height: home.iconSize
            apps: tile.isFolder ? tile.item.apps : []
            pressed: tap.pressed && !home.editing
        }
        Text {
            visible: !tile.isWidget && home.layout.labels
            anchors { top: iconTile.bottom; topMargin: 3; left: parent.left; right: parent.right; leftMargin: 2; rightMargin: 2 }
            text: tile.isFolder ? (tile.item.name || "Folder") : tile.entry ? tile.entry.name : ""
            textFormat: Text.PlainText
            color: MobileTheme.foreground
            font.family: MobileTheme.fontFamily
            font.pixelSize: 12
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            // Legible over any wallpaper.
            style: MobileTheme.framed ? Text.Normal : Text.Raised
            styleColor: Qt.rgba(0, 0, 0, 0.55)
        }

        // In the framed style every widget sits on a glass panel.
        Rectangle {
            visible: MobileTheme.framed && tile.isWidget
            anchors.fill: parent
            anchors.margins: 4
            radius: MobileTheme.radius(10)
            color: MobileTheme.glass
            border.width: 2
            border.color: MobileTheme.outline
        }
        // A widget: the plugin's Widget.qml.
        Loader {
            id: widget
            anchors.fill: parent
            anchors.margins: MobileTheme.framed ? 10 : 6
            active: tile.isWidget && home.widgetSource(tile.item.widget) !== ""
            source: home.widgetSource(tile.item.widget)
            enabled: !home.editing
            asynchronous: true
        }
        Binding { target: widget.item; property: "host"; value: home; when: widget.status === Loader.Ready }
        Binding { target: widget.item; property: "active"; value: home.active && tile.pageCurrent; when: widget.status === Loader.Ready }
        Binding { target: widget.item; property: "spanX"; value: tile.cell.w; when: widget.status === Loader.Ready }
        Binding { target: widget.item; property: "spanY"; value: tile.cell.h; when: widget.status === Loader.Ready }
        // An OWL widget also gets its file.
        Binding { target: widget.item; property: "file"; value: (home.widgets[tile.item.widget] || {}).file || ""; when: widget.status === Loader.Ready && tile.isOwl }
        // A widget not installed (any more): a placeholder that can be removed.
        Rectangle {
            anchors.fill: parent
            anchors.margins: 6
            visible: tile.isWidget && !widget.active
            radius: MobileTheme.radius(20)
            color: "transparent"
            border.color: MobileTheme.muted
            border.width: home.editing ? 1 : 0
            Text {
                anchors.centerIn: parent
                visible: home.editing
                text: tile.item.widget || ""
                color: MobileTheme.secondary
                font.family: MobileTheme.fontFamily; font.pixelSize: 13
            }
        }
        // While editing, a widget shows its frame; the selected one solid.
        Rectangle {
            anchors.fill: parent
            anchors.margins: 4
            visible: tile.isWidget && home.editing
            radius: MobileTheme.radius(22)
            color: "transparent"
            border.color: MobileTheme.accent
            border.width: tile.picked ? 3 : 2
            opacity: tile.picked ? 1 : 0.6
        }

        TapHandler {
            id: tap
            longPressThreshold: 0.45
            gesturePolicy: TapHandler.DragThreshold
            onTapped: {
                home.handled();
                if (tile.isFolder) home.openFolder(tile.item.uid);
                else if (home.editing) home.selected = tile.isWidget && home.selected !== tile.item.uid ? tile.item.uid : "";
                else if (tile.isApp && tile.entry) home.launchApp(tile.entry, iconTile, iconTile.found ? iconTile.source : "");
            }
            onLongPressed: home.lift(tile.item, tile.pageIndex, tile, home.mapFromItem(null, tap.point.scenePosition.x, tap.point.scenePosition.y))
        }
        // While editing a drag carries the tile at once; it also keeps the
        // touch from paging or opening the drawer.
        DragHandler {
            id: move
            target: null
            enabled: home.editing && home.sheet === "" && !tile.resized && !home.gripHeld
            onActiveChanged: {
                if (!active || home.dragging) return;
                home.beginDrag(tile.item, tile.pageIndex, tile,
                               home.mapFromItem(null, centroid.scenePressPosition.x, centroid.scenePressPosition.y), false);
                home.moveDrag(home.mapFromItem(null, centroid.scenePosition.x, centroid.scenePosition.y));
            }
        }
        // The finger carrying it, however the carry began (the long press,
        // or the drag): it never takes the touch, it only follows it.
        PointHandler {
            id: follow
            onPointChanged: if (active && tile.moving) home.moveDrag(home.mapFromItem(null, point.scenePosition.x, point.scenePosition.y))
            onActiveChanged: {
                home.tilesHeld = Math.max(0, home.tilesHeld + (active ? 1 : -1));
                if (!active && tile.moving) home.endDrag();
            }
        }
        Component.onDestruction: {
            home.noteTile(tile, false);
            if (follow.active) home.tilesHeld = Math.max(0, home.tilesHeld - 1);
            if (home.dragging && home.dragged.uid === modelData) home.cancelDrag();
        }

        // Remove (top left), on the icon's corner. It takes touches a little
        // around itself, never as far as the icon's middle: a tap there
        // opens a folder or picks a widget (with the big icons a 56 px
        // area reached it, and a tap on a folder removed it).
        Item {
            readonly property real reach: tile.isWidget ? 24 : Math.max(12, Math.min(20, home.iconSize * 0.28))
            visible: home.editing && !tile.moving
            z: 3
            x: (tile.isWidget ? 10 : iconTile.x + 3) - reach
            y: (tile.isWidget ? 10 : iconTile.y + 3) - reach
            width: reach * 2; height: reach * 2
            Rectangle {
                anchors.centerIn: parent
                width: 28; height: 28
                radius: MobileTheme.radius(14)
                color: MobileTheme.danger
                Text {
                    anchors.centerIn: parent
                    text: "−"
                    color: MobileTheme.background
                    font.pixelSize: 20; font.bold: true
                }
            }
            TapHandler { onTapped: { home.handled(); home.removeItem(tile.item.uid); } }
        }
        // The selected widget's handles, on its edges and corners: drag one
        // to resize it in whole cells.
        Repeater {
            model: tile.picked && tile.isWidget && home.resizeLimits(tile.item.widget) !== null ? home.grips : []
            Item {
                id: grip
                required property var modelData
                z: 4
                // Half outside the tile: its own count keeps the page from
                // swiping (and the tile from moving) under it.
                width: 64; height: 64
                x: (modelData.l ? 4 : modelData.r ? tile.width - 4 : tile.width / 2) - width / 2
                y: (modelData.t ? 4 : modelData.b ? tile.height - 4 : tile.height / 2) - height / 2
                Rectangle {
                    anchors.centerIn: parent
                    width: gripDrag.active ? 24 : 18
                    height: width
                    radius: width / 2
                    color: MobileTheme.accent
                    border.color: MobileTheme.background
                    border.width: 3
                }
                // A tap here isn't one on the page (which would let the
                // widget go).
                TapHandler { onTapped: home.handled() }
                PointHandler { onActiveChanged: home.gripHeld = active }
                DragHandler {
                    id: gripDrag
                    target: null
                    onActiveChanged: {
                        if (!active) { home.endResize(); return; }
                        home.beginResize(tile.item, tile.pageIndex);
                        // The move that started it counts too.
                        home.moveResize(grip.modelData, centroid.scenePosition);
                    }
                    onCentroidChanged: if (active) home.moveResize(grip.modelData, centroid.scenePosition)
                }
            }
        }
        // Inside the tile, along its bottom's middle: the corners are its
        // own remove, and its neighbours'. (Selected, the bar under the page
        // has them.)
        Row {
            anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: -4 }
            z: 3
            spacing: -12
            OwlAction {
                tileItem: tile
                glyph: "\u{F03EB}"
                onPicked: home.editOwlWidget(tile.item.widget)
            }
            OwlAction {
                tileItem: tile
                glyph: "\u{F0497}"
                onPicked: home.shareOwlWidget(tile.item.widget)
            }
        }
    }

    // A folder's icon: its first four apps, small, on a tile.
    component FolderFace: Item {
        id: face
        property var apps: []
        property bool pressed: false
        scale: pressed ? 0.9 : 1
        Behavior on scale { NumberAnimation { duration: 90; easing.type: Easing.OutQuad } }
        Rectangle {
            anchors.fill: parent
            radius: MobileTheme.radius(face.width * 0.22)
            color: MobileTheme.framed ? MobileTheme.glass : Qt.rgba(MobileTheme.surface.r, MobileTheme.surface.g, MobileTheme.surface.b, 0.82)
            border.width: Math.max(1, Math.round(face.width / 36))
            border.color: face.pressed ? MobileTheme.accent : MobileTheme.outline
        }
        Grid {
            anchors.centerIn: parent
            columns: 2
            spacing: face.width * 0.07
            Repeater {
                model: face.apps.slice(0, 4)
                AppIcon {
                    required property string modelData
                    readonly property var entry: home.entryFor(modelData)
                    width: face.width * 0.33
                    height: width
                    icon: entry && entry.icon ? entry.icon : ""
                    name: entry ? (entry.name || "") : modelData
                    mono: MobileTheme.monoIcons
                }
            }
        }
    }

    // An OWL widget's edit (a coding agent on its file) and share (a link to
    // it) in edit mode, as omalauncher's edit bar.
    component OwlAction: Item {
        id: action
        required property var tileItem
        property string glyph: ""
        signal picked()
        visible: home.editing && tileItem.isOwl && !tileItem.moving && !tileItem.picked && !!home.widgets[tileItem.item.widget]
        z: 3
        width: 56; height: 56
        Rectangle {
            anchors.centerIn: parent
            width: 34; height: 34
            radius: MobileTheme.radius(17)
            color: MobileTheme.surface
            border.color: MobileTheme.accent
            Text {
                anchors.centerIn: parent
                text: action.glyph
                color: MobileTheme.accent
                font.family: MobileTheme.fontFamily
                font.pixelSize: 17
            }
        }
        TapHandler { onTapped: { home.handled(); action.picked(); } }
    }

    component Stepper: RowLayout {
        id: stepper
        property string label: ""
        property int value: 0
        property int minimum: 0
        property int maximum: 10
        signal picked(int value)
        Layout.fillWidth: true
        spacing: 10
        Text {
            Layout.fillWidth: true
            text: stepper.label
            color: MobileTheme.secondary; font.family: MobileTheme.fontFamily; font.pixelSize: 15
        }
        TouchButton { implicitWidth: 48; implicitHeight: 44; label: "−"; enabled: stepper.value > stepper.minimum; onClicked: stepper.picked(stepper.value - 1) }
        Text {
            Layout.preferredWidth: 44
            horizontalAlignment: Text.AlignHCenter
            text: stepper.value
            color: MobileTheme.foreground; font.family: MobileTheme.fontFamily; font.pixelSize: 18
        }
        TouchButton { implicitWidth: 48; implicitHeight: 44; label: "+"; enabled: stepper.value < stepper.maximum; onClicked: stepper.picked(stepper.value + 1) }
    }

    // ---- the open folder ----
    // Over home, dimmed around it: its name (a tap types a new one) and its
    // apps (a tap opens one, a long press carries it out to the page). Back
    // or a tap outside closes it.
    Item {
        id: folderView
        readonly property var folder: home.openedFolder
        // An app carried out of it: the folder fades, the page shows.
        readonly property bool carrying: home.dragging && home.dragged.folder !== "" && home.dragged.folder === home.folderOpen
                                         && home.dragged.out === true
        readonly property int count: folder ? folder.apps.length : 0
        readonly property int across: count <= 4 ? 2 : count <= 9 ? 3 : 4
        readonly property real cellW: 96
        readonly property real cellH: home.layout.labels ? 104 : 88
        anchors.fill: parent
        z: 40
        visible: folder !== null
        opacity: carrying ? 0 : 1
        Behavior on opacity { NumberAnimation { duration: 140 } }
        onFolderChanged: if (!folder) finishNaming()

        // The name being typed: the keys come to home while it is.
        property bool naming: false
        readonly property var focusedInput: null
        function startNaming() {
            if (!folder) return;
            naming = true;
            nameInput.text = folder.name || "";
            nameInput.forceActiveFocus();
            nameInput.selectAll();
            home.owlTyping(folderView, true);
        }
        function finishNaming() {
            if (!naming) return;
            naming = false;
            if (folder) home.renameFolder(home.folderOpen, nameInput.text);
            nameInput.focus = false;
            home.owlTyping(folderView, false);
        }

        Rectangle {
            anchors.fill: parent
            color: "black"
            opacity: 0.5
        }
        // Every touch stops here: this takes each one (an exclusive grab on
        // the press), so nothing under the folder (a terminal tile that
        // would take the keys, a widget, the page's swipe, the drawer's
        // pull) sees it, while the panel's own handlers, above, watch theirs
        // as before. A tap outside the panel closes it.
        TapHandler {
            gesturePolicy: TapHandler.WithinBounds
            grabPermissions: PointerHandler.TakeOverForbidden
            onTapped: point => {
                // Not the end of an app carried out (it's let go here too).
                if (home.dragging || Date.now() - home.handledAt < 300) return;
                const inside = folderView.mapToItem(folderPanel, point.position.x, point.position.y);
                if (folderPanel.contains(inside)) return;
                home.handled();
                home.closeFolder();
            }
        }
        WheelHandler { onWheel: event => event.accepted = true }

        Rectangle {
            id: folderPanel
            width: folderView.across * folderView.cellW + 32
            height: 66 + Math.ceil(folderView.count / folderView.across) * folderView.cellH + 16
            x: (parent.width - width) / 2
            y: Math.max(24, Math.min((parent.height - height) / 2 - 40, parent.height * 0.42 - height / 2))
            radius: MobileTheme.radius(24)
            color: MobileTheme.framed ? MobileTheme.glass : MobileTheme.background
            border.color: MobileTheme.framed ? MobileTheme.outline : MobileTheme.muted
            border.width: MobileTheme.framed ? 2 : 1
            // A tap in the panel off the name ends typing it (the name's own
            // tap, which starts it, comes here too).
            TapHandler {
                onTapped: point => {
                    home.handled();
                    if (!nameRow.contains(nameRow.mapFromItem(folderPanel, point.position.x, point.position.y))) folderView.finishNaming();
                }
            }

            // The name: a tap types a new one.
            Item {
                id: nameRow
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 16 }
                height: 42
                Rectangle {
                    anchors.fill: parent
                    visible: folderView.naming
                    radius: MobileTheme.radius(12)
                    color: MobileTheme.surface
                    border.color: MobileTheme.accent
                    border.width: 1
                }
                Text {
                    anchors.fill: parent
                    visible: !folderView.naming
                    text: folderView.folder && folderView.folder.name ? folderView.folder.name : "Folder"
                    color: MobileTheme.foreground
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 20
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
                TextInput {
                    id: nameInput
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    visible: folderView.naming
                    color: MobileTheme.foreground
                    selectionColor: MobileTheme.selection
                    selectedTextColor: MobileTheme.foreground
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 20
                    font.bold: true
                    horizontalAlignment: TextInput.AlignHCenter
                    verticalAlignment: TextInput.AlignVCenter
                    maximumLength: 40
                    clip: true
                    onAccepted: folderView.finishNaming()
                }
                TapHandler {
                    enabled: !folderView.naming
                    onTapped: { home.handled(); folderView.startNaming(); }
                }
            }
            Grid {
                anchors { top: nameRow.bottom; topMargin: 8; horizontalCenter: parent.horizontalCenter }
                columns: folderView.across
                Repeater {
                    // By value: a rename (a new layout) keeps these delegates.
                    model: ScriptModel { values: folderView.folder ? folderView.folder.apps : [] }
                    Item {
                        id: folderApp
                        required property string modelData
                        readonly property var entry: home.entryFor(modelData)
                        readonly property bool carried: home.dragging && home.dragged.folder !== "" && home.dragged.app === modelData
                        width: folderView.cellW
                        height: folderView.cellH
                        AppIcon {
                            id: folderIcon
                            anchors.horizontalCenter: parent.horizontalCenter
                            y: 6
                            width: 64
                            height: 64
                            icon: folderApp.entry && folderApp.entry.icon ? folderApp.entry.icon : ""
                            name: folderApp.entry ? (folderApp.entry.name || "") : folderApp.modelData
                            pressed: folderTap.pressed
                            framed: MobileTheme.framed
                            mono: MobileTheme.monoIcons
                        }
                        Text {
                            visible: home.layout.labels
                            anchors { top: folderIcon.bottom; topMargin: 5; left: parent.left; right: parent.right; leftMargin: 4; rightMargin: 4 }
                            text: folderApp.entry ? folderApp.entry.name : folderApp.modelData
                            textFormat: Text.PlainText
                            color: MobileTheme.foreground
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 12
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                        }
                        TapHandler {
                            id: folderTap
                            longPressThreshold: 0.45
                            gesturePolicy: TapHandler.DragThreshold
                            onTapped: {
                                home.handled();
                                const entry = folderApp.entry;
                                if (!entry) return;
                                // Launched as from a tile on the page (its icon
                                // the launch grows from), then closed: closing
                                // takes this delegate away.
                                home.launchApp(entry, folderIcon, folderIcon.found ? folderIcon.source : "");
                                home.closeFolder();
                            }
                            onLongPressed: {
                                folderView.finishNaming();
                                home.liftFromFolder(home.folderOpen, folderApp.modelData,
                                                    home.mapFromItem(null, folderTap.point.scenePosition.x, folderTap.point.scenePosition.y));
                            }
                        }
                        // The finger carrying it out, as a tile's.
                        PointHandler {
                            onPointChanged: if (active && folderApp.carried) home.moveDrag(home.mapFromItem(null, point.scenePosition.x, point.scenePosition.y))
                            onActiveChanged: if (!active && folderApp.carried) home.endDrag()
                        }
                    }
                }
            }
        }
    }

    Owl.OwlStore {
        id: owlStore
        anchors.fill: parent
        host: home
        page: home.current + 1
    }
    Owl.OwlSharedPage {
        id: owlShared
        anchors.fill: parent
        host: home
        pageNumber: home.current + 1
    }
}
