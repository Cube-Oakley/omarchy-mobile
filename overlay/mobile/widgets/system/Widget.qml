import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Io
import OmarchyMobile

// The phone at a glance, as fastfetch prints it (and as omalauncher's home
// shows it): the Omarchy logo beside user@host and a few facts. Read once a
// minute, and only while the widget is on screen.
Item {
    id: widget
    property var host: null
    property bool active: false
    property int spanX: 4
    property int spanY: 2

    property var facts: ({})
    property string logoText: ""
    readonly property bool showLogo: spanX >= 4 && logoText.length > 0
    readonly property var rows: [
        ["os", facts.os], ["host", facts.model], ["kernel", facts.kernel], ["uptime", facts.uptime],
        ["packages", facts.packages], ["memory", facts.memory], ["battery", facts.battery], ["theme", facts.theme]
    ].filter(row => !!row[1])

    function refresh() { if (!reader.running) reader.running = true; }
    onActiveChanged: if (active) refresh()
    Component.onCompleted: if (active) refresh()
    Timer {
        running: widget.active
        repeat: true
        interval: 60000
        onTriggered: widget.refresh()
    }

    FileView {
        id: logo
        path: (Quickshell.env("XDG_DATA_HOME") || Quickshell.env("HOME") + "/.local/share") + "/omarchy-mobile/omarchy.txt"
        blockLoading: true
        printErrors: false
        onLoaded: widget.logoText = text().replace(/\s+$/, "")
    }

    // One key=value line each; nothing here writes or waits on the network.
    Process {
        id: reader
        command: ["sh", "-c", `
            state=\${XDG_STATE_HOME:-$HOME/.local/state}
            echo "user=$(id -un)"
            echo "hostname=$(cat /etc/hostname 2>/dev/null || uname -n)"
            echo "model=$(tr -d '\\0' < /sys/firmware/devicetree/base/model 2>/dev/null)"
            echo "os=$(. /etc/os-release 2>/dev/null; echo "$PRETTY_NAME")"
            echo "kernel=$(uname -r)"
            echo "uptime=$(cut -d. -f1 /proc/uptime)"
            command -v pacman >/dev/null && echo "packages=$(pacman -Qq 2>/dev/null | wc -l)"
            awk '/^MemTotal/ {t=$2} /^MemAvailable/ {a=$2} END {print "memory=" t-a " " t}' /proc/meminfo
            for p in /sys/class/power_supply/*; do
                [ "$(cat "$p/type" 2>/dev/null)" = Battery ] || continue
                status=$(cat "$p/status" 2>/dev/null)
                # A charger in at a full battery: the OnePlus 13's gauge
                # still says Discharging (while 14 mA go in).
                if [ "$status" = Discharging ] || [ "$status" = "Not charging" ]; then
                    for q in /sys/class/power_supply/*; do
                        case $(cat "$q/type" 2>/dev/null) in
                            USB|Mains|Wireless) [ "$(cat "$q/online" 2>/dev/null)" = 1 ] && status="plugged in" ;;
                        esac
                    done
                fi
                echo "battery=$(cat "$p/capacity" 2>/dev/null) $status"
                break
            done
            theme=
            for d in "$state/omarchy/current" "$HOME/.config/omarchy/current"; do
                [ -e "$d/theme" ] || continue
                if [ -f "$d/theme.name" ]; then theme=$(cat "$d/theme.name")
                else theme=$(basename "$(readlink -f "$d/theme")"); fi
                break
            done
            # Without Omarchy's own state: the shell's palette, which names it.
            [ -n "$theme" ] || theme=$(sed -n 's/^  "name": "\\(.*\\)",$/\\1/p' "$state/omarchy-mobile/palette.json" 2>/dev/null | head -1)
            echo "theme=$theme"
        `]
        stdout: StdioCollector {
            onStreamFinished: {
                const raw = {};
                for (const line of this.text.split("\n")) {
                    const at = line.indexOf("=");
                    if (at > 0) raw[line.slice(0, at)] = line.slice(at + 1).trim();
                }
                const out = { user: raw.user, hostname: raw.hostname, os: raw.os, model: raw.model,
                              kernel: raw.kernel, theme: raw.theme };
                const up = parseInt(raw.uptime || "0");
                if (up > 0) {
                    const d = Math.floor(up / 86400), h = Math.floor(up % 86400 / 3600), m = Math.floor(up % 3600 / 60);
                    out.uptime = (d ? d + "d " : "") + (d || h ? h + "h " : "") + m + "m";
                }
                if (raw.packages) out.packages = raw.packages + " (pacman)";
                const memory = (raw.memory || "").split(" ").map(Number);
                if (memory.length === 2 && memory[1] > 0)
                    out.memory = (memory[0] / 1048576).toFixed(1) + " / " + (memory[1] / 1048576).toFixed(1) + " GiB";
                const battery = (raw.battery || "").split(" ");
                if (battery[0]) out.battery = battery[0] + "%" + (battery[1] ? " · " + battery.slice(1).join(" ").toLowerCase() : "");
                widget.facts = out;
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 14

        // The logo, sized to the widget's height.
        Text {
            visible: widget.showLogo
            Layout.alignment: Qt.AlignVCenter
            text: widget.logoText
            textFormat: Text.PlainText
            color: MobileTheme.accent
            font.family: MobileTheme.fontFamily
            // 26 lines of 54 columns: within the height, and within 38% of
            // the width so the facts keep room (a cell is about 0.6 em wide).
            font.pixelSize: Math.max(3, Math.floor(Math.min((widget.height - 20) / 27 / 1.18,
                                                            widget.width * 0.38 / 54 / 0.6)))
            lineHeight: 1.0
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: 1
            Text {
                Layout.fillWidth: true
                text: (widget.facts.user || "") + (widget.facts.hostname ? "@" + widget.facts.hostname : "")
                color: MobileTheme.accent
                font.family: MobileTheme.fontFamily
                font.pixelSize: 13
                font.bold: true
                elide: Text.ElideRight
            }
            Rectangle {
                Layout.preferredWidth: 60
                Layout.preferredHeight: 1
                Layout.bottomMargin: 3
                color: MobileTheme.outline
            }
            Repeater {
                model: widget.rows.slice(0, widget.spanY >= 2 ? 8 : 4)
                RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        Layout.preferredWidth: 58
                        text: modelData[0]
                        color: MobileTheme.accent
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 11
                    }
                    Text {
                        Layout.fillWidth: true
                        text: modelData[1]
                        textFormat: Text.PlainText
                        color: MobileTheme.foreground
                        font.family: MobileTheme.fontFamily
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                }
            }
        }
    }
}
