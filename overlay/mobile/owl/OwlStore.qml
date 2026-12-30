import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Io
import ".."

// omalauncher's store (its StoreScreen) over the home screen: the reviewed
// widgets, faces and apps of github.com/SimonSchubert/omarchy-widgets, with
// search, category tabs (and one for the newest) and a grid of the previews
// the store draws in each Omarchy theme. An entry's page shows what it is,
// what it installs and every command it runs, and adds it: a widget onto the
// page in view, a face left of page 1, an app in the drawer. owl/store.py
// downloads, checks the SHA-256 against the catalog and keeps omalauncher's
// own install records, so the widgets folder works on either.
//
// Opened by the widget sheet's Store and by launcher("store"). The phone's
// Back leaves an entry's page, then the store.
Rectangle {
    id: store
    // The home screen: Back (screenShown), the keys for search (owlTyping),
    // and where an installed widget goes (storeInstalled).
    property var host: null
    // The page a widget goes on, as omalauncher counts them (1-based).
    property int page: 1
    property bool shown: false
    property string kind: "widget"
    readonly property string theme: MobileTheme.state.name || ""
    readonly property string base: "https://simonschubert.github.io/omarchy-widgets/"
    readonly property string tool: Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-owl-store"
    // Per kind: {entries, error, loading, stale}.
    property var catalogs: ({})
    readonly property var current: catalogs[kind] || ({ entries: [], loading: true })
    readonly property var entries: current.entries || []
    // Per kind: the search and tab, kept while the other kind shows.
    property var filters: ({ widget: { query: "", tab: "all" }, face: { query: "", tab: "all" }, app: { query: "", tab: "all" } })
    readonly property var filter: filters[kind]
    property string openId: ""
    readonly property var detail: openId ? entries.find(e => e.id === openId) || null : null
    property string message: ""
    property var busy: ({})
    // The coding agents installed here, each a built-in terminal tile.
    property var agents: []
    function loadAgents() { run(["agents"], result => { if (result.ok) agents = result.agents || []; }); }
    function addAgent(agent) {
        run(["add-agent", agent.bin], result => {
            if (!result.ok) { message = result.error || "it couldn't be added"; return; }
            if (host && host.storeInstalled) host.storeInstalled("widget", result.file, null, false);
            shown = false;
        });
    }

    visible: shown
    color: MobileTheme.background
    z: 950

    function open(which) {
        if (which === "widget" || which === "face" || which === "app") kind = which;
        openId = "";
        message = "";
        shown = true;
        load(kind);
        loadAgents();
    }
    function close() {
        if (detail) { openId = ""; message = ""; return; }
        store.forceActiveFocus();
        shown = false;
    }
    onShownChanged: if (host && host.screenShown) host.screenShown(store, shown)
    onKindChanged: { openId = ""; message = ""; if (shown && !catalogs[kind]) load(kind); }

    function setCatalog(which, value) {
        const next = Object.assign({}, catalogs);
        next[which] = Object.assign({}, catalogs[which] || {}, value);
        catalogs = next;
    }
    function setFilter(key, value) {
        const next = Object.assign({}, filters);
        next[kind] = Object.assign({}, filters[kind]);
        next[kind][key] = value;
        filters = next;
    }
    function load(which) {
        setCatalog(which, { loading: true });
        run(["catalog", which], result => setCatalog(which, result.ok
            ? { entries: result.entries || [], error: result.error || "", stale: !!result.stale, loading: false }
            : { error: result.error || "couldn't load the store", loading: false }));
    }
    function install(e) {
        const next = Object.assign({}, busy);
        next[e.id] = "installing…";
        busy = next;
        message = "";
        const which = kind;
        run(["install", which, e.id], result => {
            const after = Object.assign({}, busy);
            delete after[e.id];
            busy = after;
            if (!result.ok) { message = result.error || "install failed"; return; }
            load(which);
            if (host && host.storeInstalled) host.storeInstalled(which, result.file, e.size || null, e.installed !== null);
            // A widget closes the store to show it on its page; an app or a face stays, its page saying where it went.
            if (which === "widget" && e.installed === null) { openId = ""; shown = false; }
        });
    }
    // One run of the store tool at a time per request, each with its answer.
    Component {
        id: request
        Process {
            property var done: null
            stdout: StdioCollector { id: answer }
            onExited: {
                let result;
                try { result = JSON.parse(answer.text); } catch (e) { result = { ok: false, error: "the store did not answer" }; }
                if (done) done(result);
                destroy(1000);
            }
        }
    }
    function run(args, done) {
        request.createObject(store, { command: [tool].concat(args), done: done, running: true });
    }

    // ---- what the grid shows ----
    readonly property var categoryOrder: ["news", "dev", "productivity", "time", "world", "sport", "finance", "media", "games", "pets", "fun", "home", "system"]
    readonly property var installedEntries: entries.filter(e => e.installed !== null)
    readonly property int updates: installedEntries.filter(e => e.update).length
    readonly property var tabs: {
        const out = [["all", entries.length]];
        if (kind !== "app") out.push(["new", entries.filter(e => e.new).length]);
        const counts = {};
        entries.forEach(e => { if (e.category && e.category !== "other") counts[e.category] = (counts[e.category] || 0) + 1; });
        const known = c => { const i = categoryOrder.indexOf(c); return i >= 0 ? i : 1e9; };
        Object.keys(counts).sort((a, b) => counts[b] - counts[a] || known(a) - known(b) || (a < b ? -1 : 1))
            .forEach(c => out.push([c, counts[c]]));
        const other = entries.filter(e => !e.category).length;
        if (other) out.push(["other", other]);
        if (installedEntries.length) out.push(["installed", installedEntries.length]);
        return out;
    }
    readonly property var shownEntries: {
        const q = filter.query.trim().toLowerCase();
        let list = entries.filter(e => filter.tab === "all" ? true : filter.tab === "new" ? e.new
            : filter.tab === "installed" ? e.installed !== null : filter.tab === "other" ? !e.category : e.category === filter.tab);
        if (q) list = list.filter(e => [e.name, e.description, e.author, e.category || ""].some(s => String(s || "").toLowerCase().indexOf(q) >= 0));
        // Newest first; a stable sort keeps a day's entries in the catalog's order.
        if (filter.tab === "new") list = list.map((e, i) => [e, i]).sort((a, b) => (b[0].added || "").localeCompare(a[0].added || "") || a[1] - b[1]).map(p => p[0]);
        return list;
    }
    readonly property string noun: kind + "s"
    readonly property bool showBuiltIn: kind === "widget" && filter.tab === "all" && filter.query.trim() === ""

    function previewFor(e) {
        const p = e && e.themes && e.themes[theme] ? e.themes[theme] : e ? e.preview : null;
        return p ? base + p : "";
    }
    function screensFor(e) {
        if (!e || !e.screens) return [];
        return (e.screens[theme] || e.screens["tokyo-night"] || []).map(p => base + p);
    }
    function statusOf(e) {
        if (busy[e.id]) return [busy[e.id], MobileTheme.accent];
        if (e.update) return ["update available", MobileTheme.accent];
        if (e.installed !== null) return ["✓ installed", MobileTheme.success];
        if (!e.supported) return ["needs a newer launcher", MobileTheme.danger];
        return [(e.category || "other") + (e.size ? " · " + e.size[0] + "x" + e.size[1] : ""), MobileTheme.secondary];
    }

    // ---- the frame ----
    MouseArea { anchors.fill: parent }
    RowLayout {
        id: header
        // Clear of the back strips (40 px at each edge), which take touches
        // there on home, so ‹ and × answer taps.
        anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 40; rightMargin: 40; topMargin: 6 }
        height: 48
        spacing: 8
        Text {
            visible: !!store.detail
            Layout.preferredWidth: 44
            Layout.preferredHeight: 44
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            text: "‹"
            color: backTap.pressed ? MobileTheme.foreground : MobileTheme.accent
            font.family: MobileTheme.fontFamily
            font.pixelSize: 28
            TapHandler { id: backTap; onTapped: store.close() }
        }
        Text {
            Layout.fillWidth: true
            text: store.detail ? store.detail.name : "store"
            color: MobileTheme.foreground
            font.family: MobileTheme.fontFamily
            font.pixelSize: 20
            font.bold: true
            elide: Text.ElideRight
        }
        // Widgets, faces or apps: segments, the shown one filled.
        Rectangle {
            visible: !store.detail
            implicitWidth: kinds.implicitWidth
            implicitHeight: 30
            radius: MobileTheme.radius(14)
            color: "transparent"
            border.color: MobileTheme.muted
            clip: true
            Row {
                id: kinds
                Repeater {
                    model: ["widget", "face", "app"]
                    Rectangle {
                        required property string modelData
                        readonly property bool on: store.kind === modelData
                        width: kindLabel.implicitWidth + 20
                        height: 30
                        color: on ? Qt.rgba(MobileTheme.accent.r, MobileTheme.accent.g, MobileTheme.accent.b, 0.15) : "transparent"
                        Text {
                            id: kindLabel
                            anchors.centerIn: parent
                            text: modelData + "s"
                            color: parent.on ? MobileTheme.accent : MobileTheme.secondary
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 12
                        }
                        TapHandler { enabled: !parent.on; onTapped: store.kind = parent.modelData }
                    }
                }
            }
        }
        Text {
            visible: !store.detail
            Layout.preferredWidth: 40
            Layout.preferredHeight: 44
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            text: store.current.loading ? "…" : "⟳"
            color: refreshTap.pressed ? MobileTheme.foreground : MobileTheme.secondary
            font.family: MobileTheme.fontFamily
            font.pixelSize: 20
            TapHandler { id: refreshTap; onTapped: if (!store.current.loading) store.load(store.kind) }
        }
        Text {
            Layout.preferredWidth: 44
            Layout.preferredHeight: 44
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            text: "×"
            color: closeTap.pressed ? MobileTheme.foreground : MobileTheme.secondary
            font.family: MobileTheme.fontFamily
            font.pixelSize: 26
            TapHandler { id: closeTap; onTapped: { store.openId = ""; store.close(); } }
        }
    }

    // ---- the grid ----
    GridView {
        id: grid
        visible: !store.detail
        anchors { left: parent.left; right: parent.right; top: header.bottom; bottom: parent.bottom; leftMargin: 12; rightMargin: 12; topMargin: 6 }
        clip: true
        cellWidth: Math.floor(width / Math.max(2, Math.floor(width / 150)))
        cellHeight: 172
        boundsBehavior: Flickable.StopAtBounds
        model: store.shownEntries
        header: Column {
            width: grid.width
            spacing: 8
            bottomPadding: 8
            TouchTextField {
                id: searchField
                width: parent.width - 4
                implicitHeight: 44
                placeholderText: "search " + store.entries.length + " " + store.noun
                text: store.filter.query
                editing: activeFocus
                onTextEdited: store.setFilter("query", text)
                onEditingRequested: { forceActiveFocus(); if (store.host && store.host.owlKeyboard) store.host.owlKeyboard(); }
                onActiveFocusChanged: if (store.host && store.host.owlTyping) store.host.owlTyping(store, activeFocus)
                Keys.onReturnPressed: focus = false
            }
            Flickable {
                width: parent.width
                height: 32
                contentWidth: chips.implicitWidth
                flickableDirection: Flickable.HorizontalFlick
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                Row {
                    id: chips
                    spacing: 6
                    Repeater {
                        model: store.tabs
                        Rectangle {
                            required property var modelData
                            readonly property bool on: store.filter.tab === modelData[0]
                            width: chipLabel.implicitWidth + 24
                            height: 30
                            radius: MobileTheme.radius(14)
                            color: on ? Qt.rgba(MobileTheme.accent.r, MobileTheme.accent.g, MobileTheme.accent.b, 0.15) : "transparent"
                            border.color: on ? MobileTheme.accent : MobileTheme.muted
                            Text {
                                id: chipLabel
                                anchors.centerIn: parent
                                text: modelData[0] + " " + modelData[1] + (modelData[0] === "installed" && store.updates ? " · " + store.updates + "↑" : "")
                                color: parent.on ? MobileTheme.accent : MobileTheme.foreground
                                font.family: MobileTheme.fontFamily
                                font.pixelSize: 12
                            }
                            TapHandler { onTapped: store.setFilter("tab", parent.modelData[0]) }
                        }
                    }
                }
            }
            // Built in: a terminal tile, straight from the launcher.
            Text {
                visible: store.showBuiltIn
                text: "built in"
                color: MobileTheme.secondary
                font.family: MobileTheme.fontFamily
                font.pixelSize: 12
            }
            // Built in, as omalauncher's store has them: a terminal tile, and
            // one running each coding agent installed here (agent-BIN.owl).
            Flow {
                visible: store.showBuiltIn
                width: parent.width
                spacing: 8
                BuiltInCard {
                    title: "terminal"
                    details: "6x4 · a shell"
                    added: false
                    onPicked: {
                        if (store.host && store.host.storeAddTerminal) store.host.storeAddTerminal();
                        store.shown = false;
                    }
                }
                Repeater {
                    model: store.agents
                    BuiltInCard {
                        required property var modelData
                        title: modelData.name
                        details: "6x6 · runs " + modelData.command
                        added: modelData.added === true
                        onPicked: store.addAgent(modelData)
                    }
                }
            }
            Text {
                width: parent.width
                text: "reviewed " + store.noun + " from github.com/SimonSchubert/omarchy-widgets"
                color: MobileTheme.secondary
                font.family: MobileTheme.fontFamily
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            Text {
                width: parent.width
                readonly property string q: store.filter.query.trim()
                text: store.current.loading && !store.entries.length ? "loading…"
                    : store.current.error && !store.entries.length ? store.current.error
                    : !store.entries.length ? "no " + store.noun + " yet"
                    : !store.shownEntries.length && !q && store.filter.tab === "new" ? "no new " + store.noun
                    : !store.shownEntries.length ? "nothing matches \"" + q + "\""
                    : store.current.stale ? "offline: the store as it was last seen" : ""
                visible: text !== ""
                color: store.current.error && !store.entries.length ? MobileTheme.danger : MobileTheme.secondary
                font.family: MobileTheme.fontFamily
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }
        }
        // A cell: the preview, the name, and whether it's installed.
        delegate: Item {
            id: cell
            required property var modelData
            width: grid.cellWidth
            height: grid.cellHeight
            readonly property var status: store.statusOf(modelData)
            Rectangle {
                anchors { fill: parent; rightMargin: 8; bottomMargin: 8 }
                radius: MobileTheme.radius(12)
                color: cardTap.pressed ? MobileTheme.selection : "transparent"
                border.color: MobileTheme.muted
                Rectangle {
                    id: shot
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
                    height: 104
                    radius: MobileTheme.radius(6)
                    color: preview.status === Image.Ready ? "transparent" : MobileTheme.surface
                    clip: true
                    Image {
                        id: preview
                        anchors.fill: parent
                        source: store.previewFor(cell.modelData)
                        asynchronous: true
                        // A face's or app's preview is a whole screen: its top, as wide as the card.
                        fillMode: store.kind === "widget" ? Image.PreserveAspectFit : Image.PreserveAspectCrop
                        verticalAlignment: Image.AlignTop
                        sourceSize.width: 300
                    }
                    Text {
                        visible: preview.status !== Image.Ready
                        anchors.centerIn: parent
                        width: parent.width - 8
                        horizontalAlignment: Text.AlignHCenter
                        text: cell.modelData.name
                        color: MobileTheme.secondary
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }
                Column {
                    anchors { left: parent.left; right: parent.right; top: shot.bottom; margins: 8; topMargin: 6 }
                    spacing: 3
                    Row {
                        width: parent.width
                        spacing: 6
                        Text {
                            width: Math.min(implicitWidth, parent.width - (newBadge.visible ? newBadge.width + 6 : 0))
                            text: cell.modelData.name
                            color: MobileTheme.foreground
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 14
                            elide: Text.ElideRight
                        }
                        NewBadge { id: newBadge; visible: cell.modelData.new === true }
                    }
                    Text {
                        width: parent.width
                        text: cell.status[0]
                        color: cell.status[1]
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }
                TapHandler { id: cardTap; onTapped: { store.openId = cell.modelData.id; store.message = ""; } }
            }
        }
    }

    component BuiltInCard: Rectangle {
        id: builtIn
        property string title: ""
        property string details: ""
        property bool added: false
        signal picked()
        width: grid.cellWidth - 8
        height: builtInText.implicitHeight + 16
        radius: MobileTheme.radius(12)
        color: builtInTap.pressed ? MobileTheme.selection : "transparent"
        border.color: MobileTheme.muted
        Column {
            id: builtInText
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
            spacing: 2
            Text { width: parent.width; elide: Text.ElideRight; text: builtIn.title; color: MobileTheme.foreground; font.family: MobileTheme.fontFamily; font.pixelSize: 15 }
            Text { width: parent.width; elide: Text.ElideRight; text: builtIn.details; color: MobileTheme.secondary; font.family: MobileTheme.fontFamily; font.pixelSize: 12 }
            Text {
                width: parent.width
                elide: Text.ElideRight
                text: builtIn.added ? "✓ on home" : "tap to add to page " + store.page
                color: builtIn.added ? MobileTheme.success : MobileTheme.secondary
                font.family: MobileTheme.fontFamily
                font.pixelSize: 12
            }
        }
        TapHandler { id: builtInTap; enabled: !builtIn.added; onTapped: builtIn.picked() }
    }

    component NewBadge: Rectangle {
        width: badgeText.implicitWidth + 10
        height: badgeText.implicitHeight + 2
        radius: MobileTheme.radius(6)
        color: Qt.rgba(MobileTheme.accent.r, MobileTheme.accent.g, MobileTheme.accent.b, 0.15)
        border.color: MobileTheme.accent
        Text { id: badgeText; anchors.centerIn: parent; text: "new"; color: MobileTheme.accent; font.family: MobileTheme.fontFamily; font.pixelSize: 11 }
    }

    // ---- an entry's page ----
    Flickable {
        id: page
        visible: !!store.detail
        anchors { left: parent.left; right: parent.right; top: header.bottom; bottom: parent.bottom; leftMargin: 16; rightMargin: 16; topMargin: 8 }
        clip: true
        contentHeight: detailColumn.implicitHeight + 32
        boundsBehavior: Flickable.StopAtBounds
        onVisibleChanged: contentY = 0
        Column {
            id: detailColumn
            width: page.width
            spacing: 8
            readonly property var e: store.detail || ({})
            readonly property var screens: store.screensFor(store.detail)
            // An app's preview and its other screens, side by side.
            ListView {
                visible: detailColumn.screens.length > 0
                width: parent.width
                height: visible ? 320 : 0
                orientation: ListView.Horizontal
                spacing: 8
                clip: true
                model: detailColumn.screens.length ? [store.previewFor(store.detail)].concat(detailColumn.screens) : []
                delegate: Rectangle {
                    required property string modelData
                    width: 144; height: 320
                    radius: MobileTheme.radius(8)
                    color: MobileTheme.surface
                    border.color: MobileTheme.muted
                    clip: true
                    Image { anchors.fill: parent; source: modelData; asynchronous: true; fillMode: Image.PreserveAspectFit; sourceSize.width: 432 }
                }
            }
            Image {
                visible: detailColumn.screens.length === 0 && status === Image.Ready
                width: parent.width
                height: visible ? Math.min(320, implicitHeight * width / Math.max(1, implicitWidth)) : 0
                source: store.detail ? store.previewFor(store.detail) : ""
                asynchronous: true
                fillMode: Image.PreserveAspectFit
            }
            Row {
                spacing: 8
                width: parent.width
                Text {
                    width: Math.min(implicitWidth, parent.width - 60)
                    text: detailColumn.e.name || ""
                    color: MobileTheme.foreground
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 20
                    font.bold: true
                    elide: Text.ElideRight
                }
                NewBadge { visible: detailColumn.e.new === true; anchors.verticalCenter: parent.verticalCenter }
            }
            Text {
                width: parent.width
                readonly property var e: detailColumn.e
                text: (e.category || "other") + " · " + (e.author || "") + " · v" + (e.version || "") + " · " + (e.license || "")
                      + (e.size ? " · " + e.size[0] + "x" + e.size[1] : "")
                color: MobileTheme.secondary
                font.family: MobileTheme.fontFamily
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            Text {
                width: parent.width
                text: detailColumn.e.description || ""
                color: MobileTheme.foreground
                font.family: MobileTheme.fontFamily
                font.pixelSize: 14
                wrapMode: Text.Wrap
            }
            // The action: add, update, or where it went.
            Text {
                width: parent.width
                readonly property var e: detailColumn.e
                readonly property string action: !store.detail ? ""
                    : store.busy[e.id] ? "" : !e.supported ? ""
                    : e.update ? "[ update " + e.installed + " → " + e.version + " ]"
                    : e.installed !== null ? ""
                    : store.kind === "widget" ? "[ add to page " + store.page + " ]"
                    : store.kind === "face" ? "[ add as a face ]" : "[ install ]"
                text: !store.detail ? ""
                    : store.busy[e.id] ? store.busy[e.id]
                    : !e.supported ? "needs a newer launcher (owl " + e.owl + "); update the launcher to install it"
                    : action !== "" ? action
                    : store.kind === "widget" ? "✓ on your home screen"
                    : store.kind === "face" ? "✓ left of your first page" : "✓ in your app drawer"
                color: store.busy[e.id] || action !== "" ? (actionTap.pressed ? MobileTheme.foreground : MobileTheme.accent)
                     : !e.supported ? MobileTheme.danger : MobileTheme.success
                font.family: MobileTheme.fontFamily
                font.pixelSize: 15
                wrapMode: Text.Wrap
                topPadding: 6
                bottomPadding: 6
                TapHandler { id: actionTap; enabled: parent.action !== ""; onTapped: store.install(parent.e) }
            }
            Text {
                visible: store.message !== ""
                width: parent.width
                text: store.message
                color: MobileTheme.danger
                font.family: MobileTheme.fontFamily
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            // What it installs and runs, before it's added.
            Text {
                width: parent.width
                topPadding: 6
                readonly property var requires: detailColumn.e.requires || {}
                text: "installs packages: " + (Object.keys(requires).filter(m => (requires[m] || []).length)
                      .map(m => m + ": " + requires[m].join(", ")).join("; ") || "none")
                color: MobileTheme.foreground
                font.family: MobileTheme.fontFamily
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            Text {
                visible: detailColumn.e.changed === true
                width: parent.width
                text: "its commands or packages changed since the version you approved"
                color: MobileTheme.danger
                font.family: MobileTheme.fontFamily
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            Text {
                width: parent.width
                text: (detailColumn.e.commands || []).length ? "runs these commands in Arch:" : "runs no commands"
                color: MobileTheme.foreground
                font.family: MobileTheme.fontFamily
                font.pixelSize: 12
            }
            Repeater {
                model: detailColumn.e.commands || []
                Rectangle {
                    required property string modelData
                    width: detailColumn.width
                    height: code.implicitHeight + 12
                    radius: MobileTheme.radius(6)
                    color: MobileTheme.surface
                    Text {
                        id: code
                        anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: 8 }
                        text: modelData.replace(/\s+$/, "")
                        color: MobileTheme.secondary
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 11
                        wrapMode: Text.WrapAnywhere
                    }
                }
            }
        }
    }
}
