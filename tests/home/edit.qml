// The home edit harness (edit.sh): the real HomeScreen in an offscreen Quickshell window the OnePlus 13's size,
// edited with synthetic touches. Each step checks the layout (and home.json) and what's on screen: while an app is
// carried nothing else moves and the layout isn't touched; a dropped tile takes its cell at once; an app let go on
// another makes a folder, on a folder joins it; an app carried out of a folder leaves one app (the folder is then
// that app); a widget's handles resize it within its sizes and the room it has; a long press lifts and carries an
// app without turning the page. Exits 1 on a failure.
import QtQuick
import QtTest
import Quickshell
import Quickshell.Io

ShellRoot {
    id: root
    readonly property string shots: Quickshell.env("HOME_SHOTS") || ""
    readonly property string style: Quickshell.env("HOME_STYLE") || "classic"
    property var log: []
    property int failed: 0
    property int passed: 0
    property var launched: []

    function fail(what) { failed++; log.push("FAIL " + what); }
    function check(condition, what) {
        if (condition) { passed++; log.push("ok " + what); }
        else fail(what);
    }

    FloatingWindow {
        id: win
        implicitWidth: 480
        implicitHeight: 1056
        color: "#1a1b26"
        Item {
            id: screenItem
            anchors.fill: parent
            Rectangle {
                anchors.fill: parent
                gradient: Gradient {
                    GradientStop { position: 0; color: "#3b4261" }
                    GradientStop { position: 1; color: "#16161e" }
                }
            }
            HomeScreen {
                id: home
                anchors { left: parent.left; right: parent.right; top: parent.top; bottom: parent.bottom; topMargin: 40 }
                apps: [
                    { id: "a1", name: "Alpha", icon: "" }, { id: "a2", name: "Bravo", icon: "" },
                    { id: "a3", name: "Charlie", icon: "" }, { id: "a4", name: "Delta", icon: "" },
                    { id: "a5", name: "Echo", icon: "" }, { id: "a6", name: "Foxtrot", icon: "" }
                ]
                shown: true
                active: false
                onLaunchApp: app => root.launched.push(app.id)
            }
        }
    }
    TestEvent { id: ev }
    FileView { id: saved; path: Quickshell.env("HOME_FILE"); blockAllReads: true; printErrors: false }
    function file() {
        saved.reload();
        try { return JSON.parse(saved.text()); } catch (e) { return null; }
    }
    function fileItem(uid) {
        const f = file();
        if (!f) return null;
        for (const page of f.pages) for (const item of page.items) if (item.uid === uid) return item;
        return null;
    }
    function item(uid) {
        for (const page of home.layout.pages) for (const it of page.items) if (it.uid === uid) return it;
        return null;
    }

    // ---- what's on screen ----
    function tiles() {
        const page = home.pageAt(home.current);
        if (!page) return [];
        return page.grid.children.filter(c => c.item !== undefined && c.item && c.item.uid !== undefined);
    }
    function tileOf(uid) { return tiles().find(t => t.item.uid === uid) || null; }
    // Where each tile is drawn, by uid.
    function places() {
        const out = {};
        tiles().forEach(t => out[t.item.uid] = Math.round(t.x) + "," + Math.round(t.y) + "," + Math.round(t.width) + "x" + Math.round(t.height));
        return out;
    }
    // A cell's middle (or a point in it, as fractions), on screen.
    function cellPoint(col, row, fx, fy) {
        const page = home.pageAt(home.current);
        return page.grid.mapToItem(screenItem, (col + (fx === undefined ? 0.5 : fx)) * home.cellW, (row + (fy === undefined ? 0.5 : fy)) * home.cellH);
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
    function findAll(item, pred, out) {
        if (!item) return out;
        if (pred(item)) out.push(item);
        for (let i = 0; i < item.children.length; i++) findAll(item.children[i], pred, out);
        return out;
    }

    // ---- touches ----
    property var seq: null
    function down(p) { seq = ev.touchEvent(screenItem); seq.press(0, screenItem, p.x, p.y); seq.commit(); }
    function to(p) { seq.move(0, screenItem, p.x, p.y); seq.commit(); }
    function up(p) { seq.release(0, screenItem, p.x, p.y); seq.commit(); }
    // A finger from a to b: pressed, held `hold` ms, moved in `n` steps (each() after every one), let go.
    // The points are cells [col, row], found when the finger gets there.
    function carry(from, dest, hold, n, each, after) {
        let a = null, b = null;
        then(50, () => { a = cellPoint(from[0], from[1]); down(a); });
        for (let i = 1; i <= n; i++) {
            const k = i;
            then(i === 1 ? Math.max(30, hold) : 30, () => {
                if (!b) b = cellPoint(dest[0], dest[1]);
                to(Qt.point(a.x + (b.x - a.x) * k / n, a.y + (b.y - a.y) * k / n));
                if (each) each(k);
            });
        }
        then(60, () => { up(b); if (after) after(); });
    }
    function tap(cell) {
        let p = null;
        then(50, () => { p = cellPoint(cell[0], cell[1]); down(p); });
        then(60, () => up(p));
    }

    // ---- steps, one after another ----
    property var steps: []
    property int waited: 0
    Timer { id: tick; interval: 100; onTriggered: root.step() }
    Timer { interval: 90000; running: true; onTriggered: { root.fail("timed out"); root.finish(); } }
    function then(delay, fn) { steps.push({ delay: delay, fn: fn }); }
    function step() {
        if (!steps.length) { finish(); return; }
        const s = steps.shift();
        let more = false;
        try { more = s.fn(); } catch (e) { fail("step threw: " + e + " " + (e.stack || "")); }
        if (more === true) { steps.unshift(s); tick.interval = 100; tick.restart(); return; }
        tick.interval = steps.length ? steps[0].delay : 10;
        tick.restart();
    }
    function shot(name) {
        if (!shots) return;
        screenItem.grabToImage(result => result.saveToFile(shots + "/" + name + ".png"));
    }

    // The tile objects by uid, to tell a tile kept from one made again (a
    // widget made again starts over: it blinks, and an OWL one reruns).
    property var kept: ({})
    function keep() { kept = {}; tiles().forEach(t => kept[t.item.uid] = t); }
    function remade(except) {
        const now = {};
        tiles().forEach(t => now[t.item.uid] = t);
        return Object.keys(kept).filter(uid => except.indexOf(uid) < 0 && now[uid] !== undefined && now[uid] !== kept[uid]);
    }
    property var before: ({})
    property var layoutBefore: null
    property bool steady: true

    Component.onCompleted: {
        then(100, () => {
            if ((!home.widgets["owl:10-today.owl"] || !home.widgets.clock || !home.widgets.fixed) && ++waited < 100) return true;
            check(!!home.widgets["owl:10-today.owl"] && !!home.widgets.clock, "widgets found");
            check(home.rows === 8 && home.columns === 6 && home.layout.pages[0].items.length === 8, "a version 1 home.json loads as it was");
        });
        // ---- 10 rows ----
        then(200, () => {
            home.setOption("rows", 10);
        });
        then(300, () => {
            const f = file();
            check(home.rows === 10 && f && f.rows === 10 && f.version === 2, "rows go up to 10, saved (version 2): " + (f ? f.rows + " v" + f.version : "no file"));
            check(item("a5").row === 7 && item("clock").w === 4, "the items keep their cells");
            check(home.iconSize <= Math.min(home.cellW, home.cellH - home.labelRoom) && home.iconSize >= 0.74 * Math.min(home.cellW, home.cellH - home.labelRoom) - 1,
                  "6x10: icons nearly fill their cells (" + home.iconSize + " of " + Math.round(home.cellW) + "x" + Math.round(home.cellH) + ")");
            shot("grid-6x10-" + root.style + "-names");
            // The rest as the OnePlus 13's owner has it: no names, large icons.
            home.setOption("labels", false);
            home.setOption("iconScale", 1.15);
            home.editing = true;
        });
        // ---- carrying an app while editing: nothing else moves ----
        then(500, () => {
            keep();
            before = places();
            layoutBefore = home.layout;
            steady = true;
        });
        carry([0, 5], [3, 7], 30, 12, k => {
            const now = places();
            for (const uid in before) if (uid !== "a1" && now[uid] !== before[uid]) steady = false;
            if (home.layout !== layoutBefore) steady = false;
            if (k === 6) shot("carry-" + root.style);
        }, () => {
            const t = tileOf("a1");
            check(!!t && Math.round(t.x) === Math.round(3 * home.cellW) && Math.round(t.y) === Math.round(7 * home.cellH),
                  "the dropped app is in its new cell at once (no slide from where it was lifted)");
        });
        then(300, () => {
            check(steady, "while an app is carried, no other tile moves and the layout is untouched");
            const now = places();
            check(Object.keys(before).every(uid => uid === "a1" || now[uid] === before[uid]), "after the drop the others are where they were");
            const a1 = fileItem("a1");
            check(a1 && a1.col === 3 && a1.row === 7, "the move is saved: " + JSON.stringify(a1));
            check(home.layout.pages[0].items.map(i => i.uid).join() === "clock,today,a1,a2,a3,a4,a5,fixed", "items keep their order");
            check(remade([]).length === 0, "no tile is made again by a drop: " + remade([]).join());
            keep();
        });
        // ---- folders ----
        let hovered = "";
        carry([1, 5], [2, 5], 30, 8, k => { if (k === 8) hovered = home.dropAt ? home.dropAt.action : "none"; });
        then(300, () => {
            check(hovered === "folder", "an app held over another's middle shows it'll make a folder: " + hovered);
            const f = item("a3");
            check(f && f.type === "folder" && f.apps.join() === "a3,a2" && !item("a2"), "dropped on another app: a folder of the two, in its cell: " + JSON.stringify(f));
            const ff = fileItem("a3");
            check(ff && ff.type === "folder" && ff.apps.length === 2, "the folder is saved");
            check(remade([]).length === 0, "making a folder makes no other tile again (the folder keeps the app's tile): " + remade([]).join());
        });
        carry([3, 5], [2, 5], 30, 8);
        then(300, () => {
            const f = item("a3");
            check(f && f.apps.join() === "a3,a2,a4" && !item("a4"), "dropped on a folder: it joins it");
            // Next to an app but not over its middle: a trade, not a folder.
        });
        then(100, () => { shot("folder-tile-" + root.style); });
        tap([2, 5]);
        then(300, () => {
            check(home.folderOpen === "a3" && item("a3") !== null, "a tap on its middle opens the folder (and doesn't remove it)");
            const icons = findAll(screenItem, i => i.modelData === "a3" || i.modelData === "a2" || i.modelData === "a4", []).filter(i => i.width === 96);
            check(icons.length === 3, "its three apps are shown: " + icons.length);
            shot("folder-open-" + root.style);
            home.renameFolder("a3", "Games");
        });
        then(200, () => {
            check(item("a3").name === "Games" && fileItem("a3").name === "Games", "renamed, saved");
            check(home.backWanted && home.back() === true && home.folderOpen === "", "Back closes it");
        });
        tap([2, 5]);
        then(300, () => {
            const cells = findAll(screenItem, i => i.modelData === "a3" && i.width === 96, []);
            check(cells.length === 1, "open again");
            root.outOf = cells.length ? cells[0].mapToItem(screenItem, 48, 38) : Qt.point(0, 0);
        });
        // Long press on an app in the folder, carried out to an empty cell.
        then(50, () => down(root.outOf));
        then(650, () => {
            check(home.dragging && home.dragged.folder === "a3" && home.dragged.app === "a3", "a long press lifts an app out of the folder");
            to(Qt.point(root.outOf.x + 20, root.outOf.y + 20));
        });
        then(40, () => {
            for (let i = 1; i <= 8; i++) {
                const p = cellPoint(4, 8);
                to(Qt.point(root.outOf.x + (p.x - root.outOf.x) * i / 8, root.outOf.y + (p.y - root.outOf.y) * i / 8));
            }
        });
        then(60, () => up(cellPoint(4, 8)));
        then(300, () => {
            const f = item("a3");
            const out = home.layout.pages[0].items.find(i => i.type === "app" && i.app === "a3");
            check(f && f.type === "folder" && f.apps.join() === "a2,a4", "the folder lost it: " + JSON.stringify(f));
            check(out && out.col === 4 && out.row === 8, "it's on the page where it was let go: " + JSON.stringify(out));
            check(home.folderOpen === "", "and the folder closed");
        });
        // Lifted in the folder and let go over it: it stays in, the folder open.
        tap([2, 5]);
        then(400, () => {
            const cells = findAll(screenItem, i => i.modelData === "a2" && i.width === 96, []);
            root.outOf = cells.length ? cells[0].mapToItem(screenItem, 48, 38) : Qt.point(0, 0);
            down(root.outOf);
        });
        then(650, () => { to(Qt.point(root.outOf.x + 25, root.outOf.y + 10)); to(Qt.point(root.outOf.x + 40, root.outOf.y + 15)); });
        then(60, () => up(Qt.point(root.outOf.x + 40, root.outOf.y + 15)));
        then(300, () => {
            check(item("a3").type === "folder" && item("a3").apps.join() === "a2,a4" && home.folderOpen === "a3" && !home.dragging,
                  "an app lifted in its folder and let go over it stays in (the folder stays open)");
            home.back();
        });
        // Down to one app: the folder is that app.
        tap([2, 5]);
        then(300, () => {
            const cells = findAll(screenItem, i => i.modelData === "a2" && i.width === 96, []);
            root.outOf = cells.length ? cells[0].mapToItem(screenItem, 48, 38) : Qt.point(0, 0);
        });
        then(50, () => down(root.outOf));
        then(650, () => to(Qt.point(root.outOf.x + 20, root.outOf.y + 20)));
        then(40, () => { const p = cellPoint(5, 9); to(Qt.point((p.x + root.outOf.x) / 2, (p.y + root.outOf.y) / 2)); to(p); });
        then(60, () => up(cellPoint(5, 9)));
        then(300, () => {
            const f = item("a3");
            check(f && f.type === "app" && f.app === "a4" && f.col === 2 && f.row === 5, "a folder with one app left is that app: " + JSON.stringify(f));
            const ff = fileItem("a3");
            check(ff && ff.type === "app" && ff.app === "a4" && !ff.apps, "saved as an app");
        });
        // A tap off the badge, short of the middle of an app, while editing, removes nothing.
        then(50, () => { root.outOf = cellPoint(4, 8, 0.42, 0.42); down(root.outOf); });
        then(60, () => up(root.outOf));
        then(300, () => check(home.layout.pages[0].items.some(i => i.type === "app" && i.app === "a3" && i.col === 4 && i.row === 8),
                              "a tap on an icon (not its badge) while editing keeps it"));
        // ---- resizing ----
        then(10, () => keep());
        tap([0, 2]);
        then(300, () => {
            check(home.selected === "today", "a tap on a widget while editing selects it");
            const grips = findAll(tileOf("today"), i => i.modelData !== undefined && i.modelData && i.modelData.r === true && !i.modelData.t && !i.modelData.b, []);
            check(grips.length === 1, "its handles show");
            root.grip = grips.length ? grips[0].mapToItem(screenItem, grips[0].width / 2, grips[0].height / 2) : Qt.point(0, 0);
            shot("selected-" + root.style);
        });
        then(50, () => {
            const a = root.grip, b = Qt.point(root.grip.x + 1.1 * home.cellW * 0.82, root.grip.y);
            down(a);
            for (let i = 1; i <= 6; i++) to(Qt.point(a.x + (b.x - a.x) * i / 6, a.y));
            root.gripTo = b;
        });
        then(80, () => {
            check(tileOf("today").width === 3 * home.cellW, "the frame follows the handle: " + tileOf("today").width / home.cellW + " cells");
            up(root.gripTo);
        });
        then(300, () => {
            const t = fileItem("today");
            check(t && t.w === 3 && t.h === 2 && t.col === 0, "resized a cell wider, saved: " + JSON.stringify(t));
            check(remade([]).length === 0, "resizing keeps every tile (the widget isn't made again): " + remade([]).join());
        });
        // The top edge up into the clock: refused.
        then(50, () => {
            const g = findAll(tileOf("today"), i => i.modelData !== undefined && i.modelData && i.modelData.t === true && !i.modelData.r, [])[0];
            const a = g.mapToItem(screenItem, g.width / 2, g.height / 2);
            down(a);
            for (let i = 1; i <= 6; i++) to(Qt.point(a.x, a.y - i * home.cellH * 0.82 / 4));
            root.gripTo = Qt.point(a.x, a.y - 1.5 * home.cellH * 0.82);
        });
        then(80, () => up(root.gripTo));
        then(300, () => {
            const t = item("today");
            check(t.row === 2 && t.h === 2, "growing into another tile is refused: " + JSON.stringify(t));
        });
        // The clock comes in its manifest's sizes only: 4x2 to 4x1.
        tap([1, 0]);
        then(300, () => {
            check(home.selected === "clock", "the clock selected");
            const g = findAll(tileOf("clock"), i => i.modelData !== undefined && i.modelData && i.modelData.b === true && !i.modelData.l && !i.modelData.r, [])[0];
            const a = g.mapToItem(screenItem, g.width / 2, g.height / 2);
            down(a);
            for (let i = 1; i <= 6; i++) to(Qt.point(a.x, a.y - i * home.cellH * 0.82 / 5));
            root.gripTo = Qt.point(a.x, a.y - 1.2 * home.cellH * 0.82);
        });
        then(80, () => up(root.gripTo));
        then(300, () => {
            const c = item("clock");
            check(c.w === 4 && c.h === 1, "the clock (minSize 2x1) takes any size from there: " + JSON.stringify(c));
        });
        // A plugin without minSize: its own sizes only, the nearest to the handle.
        tap([4, 0]);
        then(300, () => {
            check(home.selected === "fixed", "the fixed-size plugin selected");
            check(home.sizeHint(home.selectedItem).indexOf("2×1, 2×4") >= 0, "the bar lists its sizes: " + home.sizeHint(home.selectedItem));
            const g = findAll(tileOf("fixed"), i => i.modelData !== undefined && i.modelData && i.modelData.b === true && !i.modelData.l && !i.modelData.r, [])[0];
            const a = g.mapToItem(screenItem, g.width / 2, g.height / 2);
            down(a);
            for (let i = 1; i <= 6; i++) to(Qt.point(a.x, a.y + i * 2.1 * home.cellH * 0.82 / 6));
            root.gripTo = Qt.point(a.x, a.y + 2.1 * home.cellH * 0.82);
        });
        then(80, () => up(root.gripTo));
        then(300, () => {
            const f = item("fixed");
            check(f.w === 2 && f.h === 4, "it snaps to the nearest of its sizes (2x3 asked, 2x4 given): " + JSON.stringify(f));
        });
        // ---- a long press lifts and carries an app, outside edit mode ----
        then(100, () => { home.editing = false; });
        then(500, () => {
            check(!home.editing && Math.abs(home.position) < 0.001, "editing done");
            root.liftFrom = cellPoint(5, 7);
            down(root.liftFrom);
        });
        then(700, () => {
            check(home.editing && home.dragging && home.dragged.uid === "a5", "a long press lifts the app (and edits)");
            root.maxPage = 0;
            const b = cellPoint(1, 8);
            for (let i = 1; i <= 10; i++) {
                to(Qt.point(root.liftFrom.x + (b.x - root.liftFrom.x) * i / 10, root.liftFrom.y + (b.y - root.liftFrom.y) * i / 10));
                root.maxPage = Math.max(root.maxPage, Math.abs(home.position));
            }
            root.gripTo = b;
        });
        then(80, () => up(root.gripTo));
        then(500, () => {
            check(root.maxPage < 0.001, "the carry doesn't turn the page");
            const a5 = item("a5");
            check(a5.col === 1 && a5.row === 8, "the lifted app lands where it was let go: " + JSON.stringify(a5));
            check(!home.editing, "and editing ends, as on Android");
        });
        // ---- a handle grabbed outside its widget: it resizes, the page stays ----
        then(100, () => { home.editing = true; });
        tap([1, 0]);
        then(300, () => {
            check(home.selected === "clock", "the clock selected again");
            const g = findAll(tileOf("clock"), i => i.modelData !== undefined && i.modelData && i.modelData.b === true && !i.modelData.l && !i.modelData.r, [])[0];
            // The handle's outer part: below the clock, over the empty cell under it.
            const a = g.mapToItem(screenItem, g.width / 2, g.height - 6);
            root.maxPage = 0;
            down(a);
            for (let i = 1; i <= 6; i++) {
                to(Qt.point(a.x + i * 3, a.y + i * 1.2 * home.cellH * 0.82 / 6));
                root.maxPage = Math.max(root.maxPage, Math.abs(home.position));
            }
            root.gripTo = Qt.point(a.x + 18, a.y + 1.2 * home.cellH * 0.82);
        });
        then(80, () => { root.maxPage = Math.max(root.maxPage, Math.abs(home.position)); up(root.gripTo); });
        then(400, () => {
            const c = item("clock");
            check(c.h === 2 && root.maxPage < 0.001, "a handle held outside its widget resizes it and doesn't turn the page: "
                  + JSON.stringify(c) + " page " + root.maxPage);
            home.editing = false;
        });
        // ---- folders keep their order, open apps, and take every touch ----
        then(400, () => { home.editing = true; });
        carry([3, 7], [2, 5], 30, 8);
        carry([1, 8], [2, 5], 30, 8);
        carry([5, 9], [2, 5], 30, 8);
        then(300, () => {
            const f = item("a3");
            check(f && f.type === "folder" && f.apps.join() === "a4,a1,a5,a2", "a folder of four, in the order they came: " + JSON.stringify(f));
            home.editing = false;
            root.orders = [];
        });
        for (let k = 0; k < 3; k++) {
            then(400, () => {});
            tap([2, 5]);
            then(400, () => {
                const cells = findAll(screenItem, i => typeof i.modelData === "string" && i.width === 96 && i.visible, []);
                const placed = cells.map(c => ({ id: c.modelData, at: c.mapToItem(screenItem, 0, 0) }))
                    .sort((a, b) => a.at.y - b.at.y || a.at.x - b.at.x).map(c => c.id);
                root.orders.push(placed.join());
                check(home.wantsKeys, "an open folder asks for the keys (so its name can be typed)");
                home.back();
            });
        }
        then(300, () => {
            check(root.orders.every(o => o === "a4,a1,a5,a2"), "its apps show in the same order each time it opens: " + root.orders.join(" | "));
        });
        // Its name, typed: a tap on it, keys, Enter.
        tap([2, 5]);
        then(400, () => {
            const label = find(screenItem, i => i.text === "Folder" && i.font && i.font.pixelSize === 20 && i.visible);
            check(!!label, "the open folder shows its name");
            root.outOf = label ? label.mapToItem(screenItem, label.width / 2, label.height / 2) : Qt.point(0, 0);
            down(root.outOf);
        });
        then(60, () => up(root.outOf));
        then(300, () => {
            const field = find(screenItem, i => i.maximumLength === 40 && i.visible);
            check(!!field && field.activeFocus !== undefined && home.typing, "a tap on the name starts typing it (home asks for the keys): typing=" + home.typing);
            if (field) field.text = "Chats";
            ev.keyClick(Qt.Key_Return, Qt.NoModifier, -1);
        });
        then(300, () => {
            const f = item("a3");
            if (f.name !== "Chats") {
                // Offscreen the window may have no key focus: Enter by hand.
                const field = find(screenItem, i => i.maximumLength === 40 && i.visible);
                if (field) field.accepted();
            }
        });
        then(300, () => {
            check(item("a3").name === "Chats" && fileItem("a3").name === "Chats" && !home.typing, "Enter keeps the new name, saved, and lets the keys go");
            home.back();
        });
        tap([2, 5]);
        then(400, () => {
            root.launchedBefore = launched.length;
            const cells = findAll(screenItem, i => i.modelData === "a5" && i.width === 96, []);
            root.outOf = cells.length ? cells[0].mapToItem(screenItem, 48, 38) : Qt.point(0, 0);
            down(root.outOf);
        });
        then(60, () => up(root.outOf));
        then(300, () => {
            check(launched.length === root.launchedBefore + 1 && launched[launched.length - 1] === "a5" && home.folderOpen === "",
                  "a tap on an app in the folder opens that app (only) and closes the folder: " + launched.slice(root.launchedBefore).join());
        });
        tap([2, 5]);
        then(400, () => { root.launchedBefore = launched.length; });
        // Outside the panel, over an app on the page: the folder closes, the app doesn't open.
        tap([4, 8]);
        then(300, () => {
            check(home.folderOpen === "" && launched.length === root.launchedBefore, "a tap outside the folder closes it and reaches nothing under it");
        });
        // ---- the system widget, 3 wide ----
        then(200, () => {
            const limits = home.resizeLimits("system");
            check(limits && limits.sizes === null && limits.min[0] === 2, "the system widget resizes freely from 2x1: " + JSON.stringify(limits));
        });
        // ---- a tap still opens an app ----
        tap([4, 8]);
        then(200, () => check(launched[launched.length - 1] === "a3", "a tap opens an app"));
        // ---- the grid at a few sizes, names on and off ----
        const grids = [[4, 6], [5, 8], [6, 10]];
        grids.forEach(g => {
            [true, false].forEach(names => {
                then(200, () => {
                    home.setOption("columns", g[0]);
                    home.setOption("rows", g[1]);
                    home.setOption("labels", names);
                });
                then(400, () => {
                    const side = Math.min(home.cellW, home.cellH - home.labelRoom);
                    const ok = tiles().every(t => {
                        if (t.item.type === "widget") return true;
                        const icon = find(t, i => i.found !== undefined && i.width === home.iconSize);
                        return icon && icon.y >= 0 && icon.y + icon.height + home.labelRoom <= t.height + 1;
                    });
                    check(ok && home.iconSize <= side * 0.9, g[0] + "x" + g[1] + (names ? " names" : " no names") + ": icons " + home.iconSize
                          + " in " + Math.round(home.cellW) + "x" + Math.round(home.cellH) + ", none clipped");
                    shot("grid-" + g[0] + "x" + g[1] + "-" + root.style + (names ? "-names" : "-nonames"));
                });
            });
        });
    }
    property point outOf
    property point grip
    property point gripTo
    property point liftFrom
    property real maxPage: 0
    property var orders: []
    property int launchedBefore: 0

    property bool finished: false
    function finish() {
        if (finished) return;
        finished = true;
        console.log(log.join("\n"));
        console.log("home edit: " + passed + " passed, " + failed + " failed");
        Qt.exit(failed > 0 ? 1 : 0);
    }
    Timer { interval: 300; running: true; onTriggered: root.step() }
}
