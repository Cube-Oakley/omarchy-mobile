import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Io
import OmarchyMobile

// TV remote through the infrared transmitter (omarchy-mobile-infrared): a
// brand's common codes, the usual keys, volume and channel held down
// repeating, the digits behind a toggle. A key the brand's sets do not share
// is dimmed. Nothing comes back from a TV, so a short buzz says a key went
// out. The brand is kept in ~/.local/state/omarchy-mobile/remote.json.
ShellRoot {
    id: root
    property var remotes: []
    property bool available: true
    property bool loaded: false
    property string brand: "samsung"
    property bool showDigits: false
    property string notice: ""
    readonly property var current: remotes.find(r => r.id === brand) || remotes[0] || ({ id: "", name: "", buttons: [] })
    readonly property string stateFile: (Quickshell.env("XDG_STATE_HOME") || Quickshell.env("HOME") + "/.local/state")
                                        + "/omarchy-mobile/remote.json"
    readonly property string helper: Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-infrared"

    function has(button) { return root.current.buttons.indexOf(button) >= 0; }
    function send(button) {
        if (!root.has(button) || !root.available)
            return;
        sender.command = [root.helper, "send", root.current.id, button];
        sender.running = true;
        Quickshell.execDetached([Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-controls", "vibrate", "15", "50"]);
    }
    function save() { saved.setText(JSON.stringify({ brand: root.brand }) + "\n"); }

    Process {
        command: [root.helper, "remotes"]
        running: true
        stdout: StdioCollector {
            onStreamFinished: {
                try {
                    const data = JSON.parse(text);
                    root.remotes = data.remotes || [];
                    root.available = data.available === true;
                } catch (e) {
                    root.available = false;
                }
                root.loaded = true;
            }
        }
    }
    // One key at a time; a key pressed while one is going out waits for it.
    Process {
        id: sender
        stdout: StdioCollector {
            onStreamFinished: {
                try {
                    const result = JSON.parse(text);
                    root.notice = result.ok ? "" : result.message;
                } catch (e) {}
            }
        }
    }
    FileView {
        id: saved
        path: root.stateFile
        blockLoading: true
        printErrors: false
        onLoaded: {
            try {
                const data = JSON.parse(text());
                if (typeof data.brand === "string") root.brand = data.brand;
            } catch (e) {}
        }
    }

    AppWindow {
        id: window
        compact: true
        pageMargin: 16
        kicker: ""
        appTitle: "Remote"
        heading: "Remote"

        ColumnLayout {
            anchors.fill: parent
            spacing: 14

            // Brands
            Flow {
                Layout.fillWidth: true
                spacing: 8
                Repeater {
                    model: root.remotes
                    delegate: Rectangle {
                        required property var modelData
                        readonly property bool chosen: modelData.id === root.current.id
                        width: brandLabel.implicitWidth + 28
                        height: 40
                        radius: 20
                        color: chosen ? MobileTheme.accent : MobileTheme.surface
                        Text {
                            id: brandLabel
                            anchors.centerIn: parent
                            text: modelData.name
                            color: chosen ? MobileTheme.background : MobileTheme.foreground
                            font.family: MobileTheme.fontFamily
                            font.pixelSize: 16
                        }
                        TapHandler { onTapped: { root.brand = modelData.id; root.save(); } }
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                visible: text.length > 0
                text: !root.loaded ? "" : !root.available ? "This phone has no infrared transmitter." : root.notice
                color: MobileTheme.secondary
                font.family: MobileTheme.fontFamily
                font.pixelSize: 15
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Key { Layout.fillWidth: true; label: "Power"; button: "power"; kind: "power" }
                Key { Layout.fillWidth: true; label: "Input"; button: "input" }
                Key { Layout.fillWidth: true; label: "Mute"; button: "mute" }
            }

            // Volume, the arrows with OK, channels.
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: !root.showDigits
                spacing: 10
                Rocker { Layout.fillHeight: true; label: "Vol"; upButton: "volume_up"; downButton: "volume_down" }
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 220
                    readonly property real side: Math.min(width, height)
                    GridLayout {
                        anchors.centerIn: parent
                        width: parent.side
                        height: parent.side
                        columns: 3
                        rowSpacing: 8
                        columnSpacing: 8
                        Key { Layout.fillWidth: true; Layout.fillHeight: true; label: "Back"; button: "back"; kind: "plain" }
                        Key { Layout.fillWidth: true; Layout.fillHeight: true; label: "▲"; button: "up" }
                        Key { Layout.fillWidth: true; Layout.fillHeight: true; label: "Home"; button: "home"; kind: "plain" }
                        Key { Layout.fillWidth: true; Layout.fillHeight: true; label: "◀"; button: "left" }
                        Key { Layout.fillWidth: true; Layout.fillHeight: true; label: "OK"; button: "ok"; kind: "ok" }
                        Key { Layout.fillWidth: true; Layout.fillHeight: true; label: "▶"; button: "right" }
                        Key { Layout.fillWidth: true; Layout.fillHeight: true; label: "Menu"; button: "menu"; kind: "plain" }
                        Key { Layout.fillWidth: true; Layout.fillHeight: true; label: "▼"; button: "down" }
                        Key { Layout.fillWidth: true; Layout.fillHeight: true; label: "Exit"; button: "exit"; kind: "plain" }
                    }
                }
                Rocker { Layout.fillHeight: true; label: "Ch"; upButton: "channel_up"; downButton: "channel_down" }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Key { Layout.fillWidth: true; label: "Play"; button: "play"; kind: "plain" }
                Key { Layout.fillWidth: true; label: "Pause"; button: "pause"; kind: "plain" }
                Key {
                    Layout.fillWidth: true
                    label: root.showDigits ? "Hide 123" : "123"
                    kind: "plain"
                    alwaysOn: true
                    onClicked: root.showDigits = !root.showDigits
                }
            }

            GridLayout {
                Layout.fillWidth: true
                Layout.fillHeight: root.showDigits
                visible: root.showDigits
                columns: 3
                rowSpacing: 8
                columnSpacing: 8
                Repeater {
                    model: ["1", "2", "3", "4", "5", "6", "7", "8", "9", "", "0", ""]
                    delegate: Key {
                        required property string modelData
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        opacity: modelData ? 1 : 0
                        label: modelData
                        button: modelData
                    }
                }
            }
        }
    }

    // A key: sends its button once; dimmed where the brand has no code.
    component Key: Rectangle {
        id: key
        property string label: ""
        property string button: ""
        property string kind: "digit"
        property bool alwaysOn: false
        readonly property bool usable: alwaysOn || (root.available && root.has(button))
        signal clicked()
        implicitHeight: 56
        radius: MobileTheme.radius(16)
        opacity: usable ? 1 : 0.35
        color: tap.pressed && usable ? MobileTheme.selection
             : kind === "ok" ? MobileTheme.accent
             : kind === "power" ? Qt.rgba(0.85, 0.25, 0.25, 0.9)
             : kind === "digit" ? MobileTheme.surface
             : Qt.rgba(MobileTheme.surface.r, MobileTheme.surface.g, MobileTheme.surface.b, 0.6)
        Text {
            anchors.centerIn: parent
            text: key.label
            color: key.kind === "ok" ? MobileTheme.background : MobileTheme.foreground
            font.family: MobileTheme.fontFamily
            font.pixelSize: key.label.length > 2 ? 17 : 24
        }
        TapHandler {
            id: tap
            enabled: key.usable
            onTapped: key.alwaysOn ? key.clicked() : root.send(key.button)
        }
    }

    // Volume or channel: up and down, repeating while held.
    component Rocker: Rectangle {
        id: rocker
        property string label: ""
        property string upButton: ""
        property string downButton: ""
        implicitWidth: 72
        radius: 36
        color: MobileTheme.surface
        opacity: root.available && root.has(upButton) ? 1 : 0.35
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 6
            spacing: 4
            RockerHalf { Layout.fillWidth: true; Layout.fillHeight: true; label: "+"; button: rocker.upButton }
            Text {
                Layout.alignment: Qt.AlignHCenter
                text: rocker.label
                color: MobileTheme.secondary
                font.family: MobileTheme.fontFamily
                font.pixelSize: 15
            }
            RockerHalf { Layout.fillWidth: true; Layout.fillHeight: true; label: "−"; button: rocker.downButton }
        }
    }
    component RockerHalf: Rectangle {
        id: half
        property string label: ""
        property string button: ""
        radius: width / 2
        color: press.pressed ? MobileTheme.selection : "transparent"
        Text {
            anchors.centerIn: parent
            text: half.label
            color: MobileTheme.foreground
            font.family: MobileTheme.fontFamily
            font.pixelSize: 30
        }
        TapHandler {
            id: press
            onPressedChanged: if (pressed) { root.send(half.button); repeat.start(); } else repeat.stop()
        }
        Timer {
            id: repeat
            interval: 250
            repeat: true
            onTriggered: root.send(half.button)
        }
    }
}
