import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Io

// Settings → Network → Data usage (omarchy-mobile-data): this billing
// cycle's mobile data, day by day, with the day it resets and a warning
// level; Wi-Fi and Android's share beside it.
Flickable {
    id: page
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    contentHeight: body.height
    property var usage: ({ok: false, days: []})
    property string shown: "mobile"
    readonly property string tool: Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-data"
    function amount(bytes) {
        if (bytes === undefined || bytes === null) return "—";
        const units = ["B", "KB", "MB", "GB", "TB"];
        let size = Number(bytes);
        let unit = 0;
        while (size >= 1000 && unit < units.length - 1) { size /= 1000; unit++; }
        return (unit === 0 ? size.toFixed(0) : size < 10 ? size.toFixed(2) : size < 100 ? size.toFixed(1) : size.toFixed(0)) + " " + units[unit];
    }
    function dayName(iso) {
        const d = new Date(iso + "T12:00:00");
        return d.toLocaleDateString(Qt.locale(), "MMM d");
    }
    readonly property real warnBytes: usage.warnGB ? usage.warnGB * 1e9 : 0
    readonly property real peak: {
        let most = 1;
        for (const day of usage.days || []) most = Math.max(most, page.shown === "wifi" ? day.wifi : day.mobile);
        return most;
    }
    function refresh() { if (!probe.running) probe.running = true; }
    function save(values) {
        if (saver.running) return;
        saver.payload = JSON.stringify(values) + "\n";
        saver.running = true;
    }
    Component.onCompleted: refresh()
    onVisibleChanged: if (visible) refresh()
    Process {
        id: probe
        command: [page.tool, "status"]
        stdout: StdioCollector {}
        onExited: {
            try { const result = JSON.parse(stdout.text); if (result.ok) page.usage = result; }
            catch (e) {}
        }
    }
    Process {
        id: saver
        stdinEnabled: true
        property string payload: ""
        command: [page.tool, "set"]
        stdout: StdioCollector {}
        onStarted: { write(saver.payload); saver.payload = ""; stdinEnabled = false; }
        onExited: {
            stdinEnabled = true;
            try { const result = JSON.parse(stdout.text); if (result.ok) page.usage = result; }
            catch (e) {}
        }
    }
    Column {
        id: body
        width: page.width
        spacing: 12
        Text {
            width: parent.width
            text: "Mobile data this cycle"
            color: MobileTheme.secondary
            font.family: MobileTheme.fontFamily
            font.pixelSize: 14
        }
        Text {
            width: parent.width
            text: page.usage.ok ? page.amount(page.usage.mobile) : "—"
            color: page.warnBytes && page.usage.mobile >= page.warnBytes ? MobileTheme.danger : MobileTheme.accent
            font.family: MobileTheme.fontFamily
            font.pixelSize: 40
            font.bold: true
        }
        Text {
            width: parent.width
            visible: page.usage.ok === true
            wrapMode: Text.WordWrap
            text: page.usage.ok ? page.dayName(page.usage.cycleStart) + " – " + page.dayName(page.usage.cycleEnd)
                  + " · resets in " + page.usage.resetsIn + (page.usage.resetsIn === 1 ? " day" : " days") : ""
            color: MobileTheme.secondary
            font.family: MobileTheme.fontFamily
            font.pixelSize: 14
        }
        // Toward the warning level, when one is set.
        Rectangle {
            width: parent.width
            height: 8
            radius: MobileTheme.radius(4)
            visible: page.warnBytes > 0
            color: MobileTheme.surface
            Rectangle {
                width: parent.width * Math.min(1, (page.usage.mobile || 0) / Math.max(1, page.warnBytes))
                height: parent.height
                radius: parent.radius
                color: (page.usage.mobile || 0) >= page.warnBytes ? MobileTheme.danger : MobileTheme.accent
            }
        }
        // Day by day, the cycle's days ahead faint.
        RowLayout {
            width: parent.width
            spacing: 8
            Repeater {
                model: [{key: "mobile", label: "Mobile"}, {key: "wifi", label: "Wi-Fi"}]
                delegate: TouchButton {
                    required property var modelData
                    Layout.fillWidth: true
                    label: modelData.label
                    selected: page.shown === modelData.key
                    onClicked: page.shown = modelData.key
                }
            }
        }
        Item {
            width: parent.width
            height: 150
            Row {
                id: bars
                anchors.fill: parent
                anchors.bottomMargin: 18
                spacing: 2
                readonly property int count: Math.max(1, (page.usage.days || []).length)
                Repeater {
                    model: page.usage.days || []
                    delegate: Item {
                        required property var modelData
                        required property int index
                        readonly property real value: page.shown === "wifi" ? modelData.wifi : modelData.mobile
                        width: (bars.width - bars.spacing * (bars.count - 1)) / bars.count
                        height: bars.height
                        Rectangle {
                            anchors.bottom: parent.bottom
                            width: parent.width
                            height: Math.max(modelData.future ? 2 : (parent.value > 0 ? 3 : 1), parent.height * parent.value / page.peak)
                            radius: MobileTheme.radius(2)
                            color: modelData.future ? MobileTheme.surface : page.shown === "wifi" ? MobileTheme.secondary : MobileTheme.accent
                            opacity: modelData.future ? 0.6 : 1
                        }
                    }
                }
            }
            Text {
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                text: page.usage.ok ? page.dayName(page.usage.cycleStart) : ""
                color: MobileTheme.secondary
                font.family: MobileTheme.fontFamily
                font.pixelSize: 11
            }
            Text {
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                text: page.usage.ok ? page.dayName(page.usage.cycleEnd) : ""
                color: MobileTheme.secondary
                font.family: MobileTheme.fontFamily
                font.pixelSize: 11
            }
            Text {
                anchors.right: parent.right
                anchors.top: parent.top
                text: "peak " + page.amount(page.peak <= 1 ? 0 : page.peak)
                color: MobileTheme.secondary
                font.family: MobileTheme.fontFamily
                font.pixelSize: 11
            }
        }
        DetailRow { width: parent.width; label: "Today"; value: page.amount((page.usage.today || {}).mobile) }
        DetailRow { width: parent.width; label: "Last cycle"; value: page.amount(page.usage.lastCycle) }
        DetailRow { width: parent.width; label: "Wi-Fi this cycle"; value: page.amount(page.usage.wifi) }
        DetailRow { width: parent.width; label: "Android apps"; value: page.amount(page.usage.android) + " (all networks)" }
        SettingsRow {
            width: parent.width
            label: "Cycle resets on"
            value: page.usage.ok ? "day " + page.usage.cycleDay : "—"
            enabled: !saver.running
            onClicked: dayPicker.open = true
        }
        SettingsRow {
            width: parent.width
            label: "Warn at"
            value: page.usage.warnGB ? page.usage.warnGB + " GB" : "Off"
            enabled: !saver.running
            onClicked: warnPicker.open = true
        }
        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: "Counted on the phone since " + (page.usage.ok ? page.dayName(page.usage.since) : "today")
                  + ". Your carrier's count may differ a little."
            color: MobileTheme.secondary
            font.family: MobileTheme.fontFamily
            font.pixelSize: 12
        }
    }
    ChoicePicker {
        id: dayPicker
        parent: page
        title: "Cycle resets on"
        current: page.usage.cycleDay
        options: Array.from({length: 31}, (_, i) => ({value: i + 1, label: "Day " + (i + 1)}))
        onChosen: value => page.save({cycleDay: value})
    }
    ChoicePicker {
        id: warnPicker
        parent: page
        title: "Warn at"
        current: page.usage.warnGB || 0
        options: [0, 1, 2, 5, 10, 15, 20, 30, 50, 100].map(gb => ({value: gb, label: gb ? gb + " GB" : "Off"}))
        onChosen: value => page.save({warnGB: value || null})
    }
}
