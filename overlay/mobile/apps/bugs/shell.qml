import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Io
import OmarchyMobile

// Bugs: what went wrong, noted on the spot, through omarchy-mobile-bugs.
// Saving one also keeps the phone's recent logs and state beside it, for
// reading later at a computer (~/.local/share/omarchy-mobile/bugs). A
// report written a while after the fact still has the moment in its logs.
ShellRoot {
    id: root
    property var bugs: []
    property bool editing: false
    property string message: ""
    property var queue: []
    property string confirmDelete: ""
    readonly property string home: Quickshell.env("HOME")

    function bin(name) { return home + "/.local/bin/" + name; }
    function run(args, input, then) {
        if (tool.running) { queue = queue.concat([[args, input, then]]); return; }
        tool.input = input || "";
        tool.then = then || null;
        tool.command = [bin("omarchy-mobile-bugs")].concat(args);
        tool.running = true;
    }
    function next() {
        if (!queue.length || tool.running) return;
        const item = queue[0];
        queue = queue.slice(1);
        run(item[0], item[1], item[2]);
    }
    function refresh() { run(["list"], "", result => { root.bugs = result.bugs || []; }); }
    function keyboard(action) {
        keyboardTool.command = [bin("omarchy-mobile-keyboard"), action];
        keyboardTool.running = true;
    }
    function startEditing() {
        editing = true;
        editor.forceActiveFocus();
        keyboard("show");
    }
    function save() {
        const text = editor.text.trim();
        if (!text) { message = "Write what went wrong first"; return; }
        message = "Saving with the phone's state…";
        run(["add"], text, result => {
            editor.text = "";
            root.editing = false;
            root.keyboard("hide");
            root.message = result.warning || "Saved";
            root.refresh();
        });
    }
    function toggleDone(bug) { run(["done", bug.id].concat(bug.done ? ["no"] : []), "", () => root.refresh()); }
    function remove(bug) {
        if (confirmDelete !== bug.id) { confirmDelete = bug.id; confirmTimer.restart(); return; }
        confirmDelete = "";
        run(["delete", bug.id], "", () => root.refresh());
    }
    function when(seconds) {
        const date = new Date(seconds * 1000), today = new Date();
        if (date.toDateString() === today.toDateString())
            return Qt.formatTime(date, "HH:mm");
        return Qt.formatDateTime(date, "MMM d HH:mm");
    }
    function goBack() {
        if (editing) { editing = false; keyboard("hide"); return; }
        AppExit.quit();
    }

    Component.onCompleted: refresh()
    Process {
        id: tool
        property string input: ""
        property var then: null
        stdinEnabled: true
        stdout: StdioCollector {}
        onStarted: { if (input) write(input); stdinEnabled = false; }
        onExited: {
            stdinEnabled = true;
            try {
                const result = JSON.parse(stdout.text);
                if (result.ok === false) root.message = result.error || "That did not work";
                else if (then) then(result);
            } catch (e) {
                root.message = "Bugs did not answer";
            }
            Qt.callLater(root.next);
        }
    }
    Process { id: keyboardTool }
    Timer { id: confirmTimer; interval: 3000; onTriggered: root.confirmDelete = "" }

    AppWindow {
        compact: true
        pageMargin: 16
        kicker: ""
        appTitle: "Bugs"
        heading: "Bugs"
        backVisible: root.editing
        onBackClicked: root.goBack()

        Item {
            anchors.fill: parent
            ColumnLayout {
                anchors.fill: parent
                spacing: 12
                // What went wrong: typed, or said through the keyboard's mic.
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: root.editing ? 180 : 96
                    radius: MobileTheme.radius(14)
                    color: MobileTheme.surface
                    border.width: root.editing ? 1 : 0
                    border.color: MobileTheme.accent
                    Flickable {
                        id: scroll
                        anchors { fill: parent; margins: 14 }
                        contentHeight: editor.contentHeight
                        clip: true
                        TextEdit {
                            id: editor
                            width: scroll.width
                            wrapMode: TextEdit.Wrap
                            readOnly: !root.editing
                            textFormat: TextEdit.PlainText
                            color: MobileTheme.foreground
                            selectionColor: MobileTheme.selection
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 17
                            Text {
                                visible: !editor.text
                                width: parent.width
                                wrapMode: Text.WordWrap
                                text: "What went wrong? (The phone's state is kept with it.)"
                                color: MobileTheme.secondary
                                font: editor.font
                            }
                            TapHandler { onTapped: root.startEditing() }
                        }
                    }
                }
                TouchButton {
                    Layout.fillWidth: true
                    label: "Save"
                    selected: true
                    enabled: editor.text.trim() !== "" && !tool.running
                    onClicked: root.save()
                }
                Text {
                    visible: root.bugs.length === 0
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: "Nothing noted yet."
                    color: MobileTheme.secondary
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 15
                }
                ListView {
                    id: list
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 8
                    model: root.bugs
                    delegate: Rectangle {
                        id: card
                        required property var modelData
                        width: list.width
                        height: cardRow.implicitHeight + 20
                        radius: MobileTheme.radius(14)
                        color: MobileTheme.surface
                        opacity: card.modelData.done ? 0.55 : 1
                        RowLayout {
                            id: cardRow
                            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 10 }
                            spacing: 8
                            Column {
                                Layout.fillWidth: true
                                spacing: 4
                                Text {
                                    width: parent.width
                                    text: root.when(card.modelData.time) + (card.modelData.done ? " · dealt with" : "")
                                    color: MobileTheme.secondary
                                    font.family: MobileTheme.fontFamily
                                    font.pixelSize: 13
                                }
                                Text {
                                    width: parent.width
                                    text: card.modelData.text
                                    color: MobileTheme.foreground
                                    font.family: MobileTheme.fontFamily
                                    font.pixelSize: 15
                                    font.strikeout: card.modelData.done === true
                                    wrapMode: Text.WordWrap
                                }
                            }
                            TouchButton {
                                implicitWidth: 48
                                implicitHeight: 48
                                label: "\u{F012C}"   // check
                                selected: card.modelData.done === true
                                onClicked: root.toggleDone(card.modelData)
                            }
                            TouchButton {
                                implicitWidth: 48
                                implicitHeight: 48
                                label: root.confirmDelete === card.modelData.id ? "?" : "\u{F01B4}"   // delete
                                selected: root.confirmDelete === card.modelData.id
                                onClicked: root.remove(card.modelData)
                            }
                        }
                    }
                }
            }
            // A passing message.
            Rectangle {
                anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 24 }
                visible: root.message !== ""
                width: messageText.implicitWidth + 32
                height: 40
                radius: MobileTheme.radius(20)
                color: MobileTheme.surface
                border.width: 1
                border.color: MobileTheme.muted
                Text {
                    id: messageText
                    anchors.centerIn: parent
                    text: root.message
                    color: MobileTheme.foreground
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 14
                }
                onVisibleChanged: if (visible) messageTimer.restart()
                Timer { id: messageTimer; interval: 2500; onTriggered: root.message = "" }
            }
        }
    }
}
