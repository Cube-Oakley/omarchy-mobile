import QtQuick
import Qt.labs.folderlistmodel
import Quickshell
import Quickshell.Io
import "owl.mjs" as Owl
import "OwlShared.js" as OwlShared

// The .owl files the home screen offers, from the folder the shell ships and
// omalauncher's own (a file there wins over a shipped one of the same name):
// widgets for the widget sheet, faces as pages left of the first, and apps
// for the drawer, as desktop entries owl-<file>.desktop that
// omarchy-mobile-app owl-sync writes. Both folders are watched (inotify), so
// a file copied in or saved shows without a restart; nothing runs between
// changes. A file edited in place (appended to) is seen at the next change
// or the next edit of home.
Item {
    id: catalog
    visible: false
    property string shipped: ""
    property string root: ""
    // The theme's accent: an app's SVG icon draws its currentColor in it.
    property string accent: ""
    // "owl:<file>" -> {owl, file, name, size, minSize, description}.
    property var widgets: ({})
    // [{file, fileName, name, page}], nearest page 1 first.
    property var faces: []
    // [{file, fileName, name, icon, iconImage}], by file name.
    property var apps: []
    // The folders have been read once: until then there's no list of apps to
    // write (an empty one would take every entry out of the drawer).
    property bool ready: false

    function rescan() { settle.restart(); }
    // Saving a file is often several changes in a row: one scan after them.
    Timer {
        id: settle
        interval: 400
        onTriggered: { if (scan.running) restart(); else scan.running = true; }
    }
    FolderListModel {
        folder: catalog.shipped ? "file://" + catalog.shipped : ""
        nameFilters: ["*.owl"]
        showDirs: false
        onStatusChanged: if (status === FolderListModel.Ready) catalog.rescan()
    }
    FolderListModel {
        folder: catalog.root ? "file://" + catalog.root : ""
        nameFilters: ["*.owl"]
        showDirs: false
        onStatusChanged: if (status === FolderListModel.Ready) catalog.rescan()
    }

    // owl-send's requests (omalauncher's inbox: <id>.req in .inbox, answered
    // with <id>.done holding "ok" or "error: ..."), for the running widgets.
    FolderListModel {
        id: inbox
        folder: catalog.root ? "file://" + catalog.root + "/.inbox" : ""
        nameFilters: ["*.req"]
        showDirs: false
        onCountChanged: catalog.takeRequests()
    }
    Process {
        running: catalog.root !== ""
        command: ["mkdir", "-p", catalog.root + "/.inbox"]
    }
    function takeRequests() {
        for (let i = 0; i < inbox.count; i++) {
            const path = String(inbox.get(i, "filePath"));
            if (catalog.taking.indexOf(path) >= 0) continue;
            catalog.taking = catalog.taking.concat([path]);
            requestReader.createObject(catalog, { path: path });
        }
    }
    property var taking: []
    Component {
        id: requestReader
        Process {
            id: reader
            property string path: ""
            running: true
            command: ["sh", "-c", 'cat "$1" && rm -f "$1"', "owl-inbox", path]
            stdout: StdioCollector { id: request }
            onExited: {
                const reply = OwlShared.receive(request.text);
                const done = path.replace(/\.req$/, ".done");
                Quickshell.execDetached(["sh", "-c", 'printf "%s" "$2" > "$1.tmp" && mv "$1.tmp" "$1"', "owl-inbox", done, reply]);
                catalog.taking = catalog.taking.filter(p => p !== path);
                destroy(500);
            }
        }
    }
    // Each .owl file's first 4 KB (its kind, name, sizes, page and
    // description), its lines joined by a unit separator.
    Process {
        id: scan
        command: ["sh", "-c", "for f in \"$1\"/*.owl \"$2\"/*.owl; do [ -f \"$f\" ] && printf '%s\\t' \"$f\" && head -c 4096 \"$f\" | tr '\\n\\t' '\\037 ' && echo; done",
                  "owl-scan", catalog.shipped, catalog.root]
        property var found: []
        onStarted: found = []
        stdout: SplitParser {
            onRead: line => {
                const tab = line.indexOf("\t");
                if (tab < 0) return;
                const path = line.slice(0, tab);
                const fileName = path.split("/").pop();
                const head = OwlShared.header(line.slice(tab + 1).split("\x1f").join("\n"), fileName);
                head.file = path;
                head.fileName = fileName;
                scan.found.push(head);
            }
        }
        onExited: catalog.take(OwlShared.byFileName(found))
    }

    function take(list) {
        const nextWidgets = {}, nextFaces = [], nextApps = [];
        for (let i = 0; i < list.length; i++) {
            const h = list[i];
            // A panel (owl 11) isn't a tile: home doesn't open one by a swipe yet.
            if (h.kind === "panel") continue;
            if (h.kind === "face") nextFaces.push({ file: h.file, fileName: h.fileName, name: h.name, page: h.page });
            else if (h.kind === "app") nextApps.push(appInfo(h));
            else nextWidgets["owl:" + h.fileName] = { owl: true, file: h.file, name: h.name, size: h.size, minSize: h.minSize,
                                                      description: h.description || "An omalauncher widget (" + h.fileName + ")." };
        }
        widgets = nextWidgets;
        // Unchanged lists keep their identity, so the face pages aren't made again.
        const ordered = OwlShared.faceOrder(nextFaces);
        if (JSON.stringify(ordered) !== JSON.stringify(faces)) faces = ordered;
        apps = nextApps;
        ready = true;
        syncEntries();
    }

    // An app's name and icon, from the whole file compiled (the icon is in
    // it, an SVG or an asset). One that doesn't compile is still listed: it
    // opens on its error.
    FileView { id: reader; blockLoading: true; printErrors: false }
    function appInfo(h) {
        const info = { file: h.file, fileName: h.fileName, name: h.name, icon: null, iconImage: null };
        reader.path = h.file;
        const text = reader.text();
        reader.path = "";
        if (!text) return info;
        const r = Owl.compile(text, h.fileName);
        if (!r.ok) return info;
        if (r.program.name && r.program.name !== "app")
            info.name = r.program.name.charAt(0).toUpperCase() + r.program.name.slice(1);
        info.icon = r.program.icon;
        info.iconImage = r.program.iconImage;
        return info;
    }

    // The drawer's entries for the apps, written by the app helper only when
    // something changed (a new accent is new SVG icons).
    property string synced: ""
    onAccentChanged: syncEntries()
    function syncEntries() {
        if (!ready) return;
        const listing = JSON.stringify({ apps: apps.map(a => ({ file: a.file, name: a.name,
                                                                icon: a.icon ? OwlShared.tintSvg(a.icon, accent || "#7aa2f7") : null,
                                                                iconImage: a.iconImage })) });
        if (listing === synced) return;
        if (sync.running) { syncAgain.restart(); return; }
        synced = listing;
        sync.listing = listing;
        sync.running = true;
    }
    Timer { id: syncAgain; interval: 500; onTriggered: catalog.syncEntries() }
    Process {
        id: sync
        property string listing: ""
        command: [Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-app", "owl-sync"]
        stdinEnabled: true
        stdout: StdioCollector {}
        onStarted: { write(listing); stdinEnabled = false; }
        onExited: (code, status) => {
            stdinEnabled = true;
            if (code !== 0) {
                console.warn("OWL_APPS sync failed: " + stdout.text.trim());
                // Tried again at the next change.
                catalog.synced = "";
            }
        }
    }
}
