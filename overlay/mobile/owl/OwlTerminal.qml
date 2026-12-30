import QtQuick
import Quickshell
import Quickshell.Io
import QMLTermWidget
import ".."

// OWL's `Terminal { command; fontSize }`: a live terminal in the tile, as on
// omalauncher (whose tile shows foot). Here it is qmltermwidget's terminal
// (Arch's qmltermwidget, Konsole's emulator), in the theme's sixteen colours.
// Loaded by URL from OwlNode, which keeps omalauncher's tap-to-open card where
// the module is missing.
//
// The tile is inert until tapped, so swipes still turn pages. A tap gives it
// the keys and its touches: a drag scrolls, a hold then drag selects (copied
// on release), a tap clicks (for programs that take the mouse). A tap
// outside, Back or another page lets go. When the command ends, a tap
// starts it again. The terminal runs as long as its node does.
Item {
    id: tile
    // The widget's view: its colours, font and the keys (fieldFocus).
    property var view: null
    // null while the widget's value is still loading: nothing starts yet.
    property var command: undefined
    property real fontSize: 8
    // Its focus rather than active focus, as an Input's: the home screen's
    // window takes no keys until a field there has them, so it has no
    // active focus to give. Until a tap arms it the terminal is disabled:
    // it would take every press (and the page's swipes) itself.
    property bool armed: false
    readonly property bool live: armed && term.focus
    property bool ended: false
    property bool started: false

    // The theme's ANSI colours as a Konsole colour scheme. qmltermwidget
    // takes one only by name, from the first QML import path holding
    // QMLTermWidget/color-schemes (the shell's own qml folder, before the
    // system's: install.sh makes the folder there, and links the system's
    // kb-layouts beside it, which it reads from the same place), and lists
    // the folder once: a theme chosen later reaches terminals opened after
    // the shell next starts. Without the folder, its default scheme.
    readonly property var palette: MobileTheme.state.colors || ({})
    function pick(names, fallback) {
        for (const n of names) if (typeof palette[n] === "string" && /^#[0-9a-f]{6}/i.test(palette[n])) return palette[n];
        return fallback;
    }
    function rgb(hex) {
        return [1, 3, 5].map(i => parseInt(hex.substr(i, 2), 16)).join(",");
    }
    readonly property string scheme: {
        const fg = pick(["foreground"], "#c0caf5"), bg = pick(["background"], "#1a1b26");
        const ansi = [pick(["darker_background", "dark_background"], "#15161e"), pick(["red"], "#f7768e"),
                      pick(["green"], "#9ece6a"), pick(["yellow"], "#e0af68"), pick(["blue"], "#7aa2f7"),
                      pick(["magenta"], "#bb9af7"), pick(["cyan"], "#7dcfff"), pick(["light_foreground", "foreground"], "#a9b1d6")];
        const bright = [pick(["muted"], "#414868"), pick(["bright_red", "red"], "#f7768e"),
                        pick(["bright_green", "green"], "#9ece6a"), pick(["bright_yellow", "yellow"], "#e0af68"),
                        pick(["bright_blue", "blue"], "#7aa2f7"), pick(["bright_magenta", "magenta"], "#bb9af7"),
                        pick(["bright_cyan", "cyan"], "#7dcfff"), pick(["bright_foreground", "foreground"], "#c0caf5")];
        // Opaque: qmltermwidget does not apply a scheme's opacity (the
        // glass comes from the shader on the terminal below).
        let out = "[General]\nDescription=Omarchy\nOpacity=1\n\n"
            + "[Background]\nColor=" + rgb(bg) + "\n\n[BackgroundIntense]\nColor=" + rgb(bg) + "\n\n"
            + "[Foreground]\nColor=" + rgb(fg) + "\n\n[ForegroundIntense]\nColor=" + rgb(fg) + "\nBold=true\n\n";
        for (let i = 0; i < 8; i++)
            out += "[Color" + i + "]\nColor=" + rgb(ansi[i]) + "\n\n[Color" + i + "Intense]\nColor=" + rgb(bright[i]) + "\n\n";
        return out;
    }
    function hash(s) {
        let h = 5381;
        for (let i = 0; i < s.length; i++) h = ((h * 33) ^ s.charCodeAt(i)) >>> 0;
        return h.toString(16);
    }
    readonly property string schemeDir: (Quickshell.env("XDG_DATA_HOME") || Quickshell.env("HOME") + "/.local/share")
                                        + "/omarchy-mobile/qml/QMLTermWidget/color-schemes"
    readonly property string schemeName: "omarchy-" + hash(scheme)
    readonly property string schemePath: schemeDir ? schemeDir + "/" + schemeName + ".colorscheme" : ""
    property string schemeLoaded: ""
    FileView {
        id: schemeFile
        path: tile.schemePath
        printErrors: false
        onSaved: tile.schemeLoaded = tile.schemeName
        onSaveFailed: tile.schemeLoaded = "default"
    }
    onSchemeChanged: Qt.callLater(writeScheme)
    function writeScheme() {
        if (schemePath) schemeFile.setText(scheme);
        else schemeLoaded = "default";
    }

    // The program: the command through bash (as omalauncher's runs it), or
    // the login shell.
    readonly property string program: typeof command === "string" && command.trim() !== ""
        ? "export TERM=xterm-256color COLORTERM=truecolor; " + command
        : "export TERM=xterm-256color COLORTERM=truecolor; exec \"${SHELL:-/bin/bash}\" -l"
    function start() {
        if (started || command === null || !schemeLoaded) return;
        started = true;
        ended = false;
        session.startShellProgram();
    }
    onSchemeLoadedChanged: { if (schemeLoaded && schemeLoaded !== "default") term.colorScheme = schemeLoaded; start(); }
    onCommandChanged: start()

    QMLTermWidget {
        id: term
        // The home screen asks for the keyboard with the terminal keys for it.
        objectName: "owl-terminal"
        anchors.fill: parent
        // Glass, as the other widgets: the scheme's background made clear
        // (terminal-glass.frag), so the tile's glass panel shows behind the
        // text. qmltermwidget paints every cell with that colour, opaque.
        layer.enabled: true
        layer.effect: ShaderEffect {
            readonly property color key: tile.pick(["background"], "#1a1b26")
            fragmentShader: Qt.resolvedUrl("terminal-glass.frag.qsb")
        }
        // Copy and paste as the terminal keys send them (and kitty, foot and
        // Konsole take them): Ctrl+Shift+C and V, and Ctrl/Shift+Insert.
        Keys.onPressed: event => {
            const ctrlShift = (event.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)) === (Qt.ControlModifier | Qt.ShiftModifier);
            if ((ctrlShift && event.key === Qt.Key_C) || (event.key === Qt.Key_Insert && event.modifiers & Qt.ControlModifier)) {
                term.copyClipboard();
                event.accepted = true;
            } else if ((ctrlShift && event.key === Qt.Key_V) || (event.key === Qt.Key_Insert && event.modifiers & Qt.ShiftModifier)) {
                term.pasteClipboard();
                event.accepted = true;
            }
        }
        font.family: tile.view && tile.view.fontFamily ? tile.view.fontFamily : "monospace"
        font.pointSize: Math.max(4, tile.fontSize)
        enabled: tile.armed
        antialiasText: true
        blinkingCursor: false
        session: QMLTermSession {
            id: session
            initialWorkingDirectory: Quickshell.env("HOME") || "/"
            shellProgram: "/bin/bash"
            shellProgramArgs: ["-c", tile.program]
            onFinished: { tile.ended = true; tile.started = false; }
        }
        onFocusChanged: {
            if (tile.view && tile.view.fieldFocus) tile.view.fieldFocus(term, focus);
            if (!focus) tile.armed = false;
        }
    }

    // Inert: a tap takes the keys. Live: touches go to the terminal.
    FontMetrics { id: metrics; font: term.font }
    readonly property real lineHeight: Math.max(8, metrics.height)
    property bool selecting: false
    property real lastY: 0
    property real wheelRest: 0
    MouseArea {
        anchors.fill: parent
        enabled: tile.live && !tile.ended
        pressAndHoldInterval: 450
        preventStealing: tile.live
        property bool dragged: false
        onPressed: mouse => { dragged = false; tile.selecting = false; tile.lastY = mouse.y; tile.wheelRest = 0; }
        onPressAndHold: mouse => {
            if (dragged) return;
            tile.selecting = true;
            term.simulateMousePress(mouse.x, mouse.y, Qt.LeftButton, Qt.LeftButton, 0);
        }
        onPositionChanged: mouse => {
            if (tile.selecting) { term.simulateMouseMove(mouse.x, mouse.y, Qt.LeftButton, Qt.LeftButton, 0); return; }
            const dy = mouse.y - tile.lastY;
            if (!dragged && Math.abs(dy) < 8) return;
            dragged = true;
            tile.lastY = mouse.y;
            // The terminal scrolls its history a line per wheel event,
            // whatever the event's size, and a program that takes the mouse
            // (herdr, tmux, htop) its own few lines per event: so an event
            // per line dragged, or per three, and the text follows the
            // finger. (One went out for every fortieth of a line, and a short
            // drag ran far: October 21.)
            const lines = term.terminalUsesMouse ? 3 : 1;
            tile.wheelRest += dy / (tile.lineHeight * lines);
            while (Math.abs(tile.wheelRest) >= 1) {
                const back = tile.wheelRest > 0;
                tile.wheelRest += back ? -1 : 1;
                term.simulateWheel(mouse.x, mouse.y, 0, 0, Qt.point(0, back ? 120 : -120));
            }
        }
        onReleased: mouse => {
            if (tile.selecting) {
                term.simulateMouseRelease(mouse.x, mouse.y, Qt.LeftButton, Qt.LeftButton, 0);
                term.copyClipboard();
                tile.selecting = false;
            } else if (!dragged) {
                term.simulateMousePress(mouse.x, mouse.y, Qt.LeftButton, Qt.LeftButton, 0);
                term.simulateMouseRelease(mouse.x, mouse.y, Qt.LeftButton, Qt.LeftButton, 0);
                if (tile.view && tile.view.keyboardWanted) tile.view.keyboardWanted();
            }
        }
    }
    // Above the terminal: a tap arms it and gives it the keys.
    Item {
        anchors.fill: parent
        TapHandler {
            enabled: !tile.live || tile.ended
            onTapped: {
                if (tile.ended) tile.start();
                tile.armed = true;
                term.forceActiveFocus();
                if (tile.view && tile.view.keyboardWanted) tile.view.keyboardWanted();
            }
        }
    }
    // A command that ended: what to do, over its last screen.
    Rectangle {
        visible: tile.ended
        anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
        height: endedText.implicitHeight + 12
        color: tile.pick(["background"], "#1a1b26")
        opacity: 0.92
        Text {
            id: endedText
            anchors.centerIn: parent
            text: "ended · tap to start again"
            color: tile.pick(["accent", "blue"], "#7aa2f7")
            font.family: term.font.family
            font.pixelSize: 12
        }
    }
    Component.onCompleted: writeScheme()
}
