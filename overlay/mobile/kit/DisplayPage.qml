import QtQuick
import Quickshell
import Quickshell.Io

Flickable {
    id: page
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    contentHeight: body.height
    property var screen: ({monitors: [], brightness: false})
    // The always-on display (prefs alwaysOn): the power button shows a dim
    // clock instead of switching the panel off.
    property bool alwaysOn: false
    // The weather under that clock (prefs ambientWeather), from Weather's location.
    property bool ambientWeather: false
    // Two quick presses of the power key open the camera (prefs powerCamera).
    property bool powerCamera: true
    // Apps opening from and closing into their icons (prefs animations).
    property string animations: "normal"
    readonly property var animationChoices: [
        {value: "normal", label: "Normal"}, {value: "fast", label: "Fast"}, {value: "off", label: "Off"}]
    function animationName(value) {
        const choice = animationChoices.find(c => c.value === value);
        return choice ? choice.label : "Normal";
    }
    // Seconds without input before the screen goes off (prefs screenTimeout; 0 never).
    property int screenTimeout: 60
    readonly property var timeouts: [15, 30, 60, 120, 300, 600, 0]
    function timeoutName(seconds) {
        if (seconds === 0) return "Never";
        if (seconds < 60) return seconds + " seconds";
        return seconds === 60 ? "1 minute" : (seconds / 60) + " minutes";
    }
    function applyPrefs(text) {
        try {
            const prefs = JSON.parse(text);
            if (prefs.error) return;
            page.alwaysOn = prefs.alwaysOn === true;
            page.ambientWeather = prefs.ambientWeather === true;
            page.powerCamera = prefs.powerCamera !== false;
            if (typeof prefs.animations === "string") page.animations = prefs.animations;
            if (typeof prefs.screenTimeout === "number") page.screenTimeout = prefs.screenTimeout;
        } catch (e) {}
    }
    function setScreenTimeout(seconds) {
        screenTimeout = seconds;
        prefsSave.payload = JSON.stringify({screenTimeout: seconds}) + "\n";
        prefsSave.running = true;
    }
    function refresh() {
        if (!probe.running) probe.running = true;
        if (!prefsLoad.running) prefsLoad.running = true;
    }
    function setAlwaysOn(on) {
        alwaysOn = on;
        prefsSave.payload = JSON.stringify({alwaysOn: on}) + "\n";
        prefsSave.running = true;
    }
    function setAnimations(value) {
        animations = value;
        prefsSave.payload = JSON.stringify({animations: value}) + "\n";
        prefsSave.running = true;
    }
    function setPowerCamera(on) {
        powerCamera = on;
        prefsSave.payload = JSON.stringify({powerCamera: on}) + "\n";
        prefsSave.running = true;
    }
    function setAmbientWeather(on) {
        ambientWeather = on;
        prefsSave.payload = JSON.stringify({ambientWeather: on}) + "\n";
        prefsSave.running = true;
    }
    Component.onCompleted: refresh()
    Process {
        id: prefsLoad
        command: [Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-prefs"]
        stdout: StdioCollector {}
        onExited: page.applyPrefs(stdout.text)
    }
    Process {
        id: prefsSave
        stdinEnabled: true
        property string payload: ""
        command: [Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-prefs", "set"]
        stdout: StdioCollector {}
        onStarted: { write(prefsSave.payload); prefsSave.payload = ""; stdinEnabled = false; }
        onExited: {
            stdinEnabled = true;
            page.applyPrefs(stdout.text);
        }
    }
    Process {
        id: probe
        command: [Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-displayinfo"]
        running: true
        stdout: StdioCollector {}
        onExited: {
            try { page.screen = JSON.parse(stdout.text); }
            catch (e) { page.screen = {monitors: [], brightness: false}; }
        }
    }
    Column {
        id: body
        width: page.width
        spacing: 12
        Repeater {
            model: page.screen.monitors || []
            delegate: Column {
                required property var modelData
                width: body.width
                spacing: 12
                Text {
                    width: parent.width
                    text: modelData.name || "Display"
                    color: MobileTheme.accent
                    font.family: MobileTheme.fontFamily
                    font.pixelSize: 36
                    font.bold: true
                }
                DetailRow {
                    width: parent.width
                    label: "Resolution"
                    value: (modelData.width && modelData.height) ? modelData.width + " × " + modelData.height : "—"
                }
                DetailRow {
                    width: parent.width
                    label: "Refresh"
                    value: modelData.refresh ? Number(modelData.refresh).toFixed(0) + " Hz" : "—"
                }
                DetailRow { width: parent.width; label: "Scale"; value: modelData.scale ? String(modelData.scale) : "—" }
            }
        }
        Text {
            visible: !(page.screen.monitors && page.screen.monitors.length)
            width: parent.width
            text: "Display"
            color: MobileTheme.accent
            font.family: MobileTheme.fontFamily
            font.pixelSize: 36
            font.bold: true
        }
        SettingsRow {
            width: parent.width
            label: "Brightness"
            value: page.screen.brightness && page.screen.backlight ? page.screen.backlight.percent + "%" : "Not available"
            enabled: false
        }
        SettingsRow {
            width: parent.width
            label: "App animations"
            value: page.animationName(page.animations)
            enabled: !prefsSave.running
            onClicked: animationPicker.open = true
        }
        SettingsRow {
            width: parent.width
            label: "Press power twice for camera"
            value: page.powerCamera ? "On" : "Off"
            selected: page.powerCamera
            enabled: !prefsSave.running
            onClicked: page.setPowerCamera(!page.powerCamera)
        }
        SettingsRow {
            width: parent.width
            label: "Screen timeout"
            value: page.timeoutName(page.screenTimeout)
            enabled: !prefsSave.running
            onClicked: timeoutPicker.open = true
        }
        SettingsRow {
            width: parent.width
            label: "Always-on display"
            value: page.alwaysOn ? "On" : "Off"
            selected: page.alwaysOn
            onClicked: page.setAlwaysOn(!page.alwaysOn)
        }
        SettingsRow {
            width: parent.width
            visible: page.alwaysOn
            label: "Weather on always-on"
            value: page.ambientWeather ? "On" : "Off"
            selected: page.ambientWeather
            enabled: !prefsSave.running
            onClicked: page.setAmbientWeather(!page.ambientWeather)
        }
        SettingsRow {
            width: parent.width
            label: "Corners"
            value: MobileTheme.square ? "Square" : "Round"
            onClicked: page.appearanceRequested()
        }
        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            topPadding: 8
            text: page.screen.brightness
                  ? "Brightness is changed from the shade. With the always-on display, the power button shows a dim clock instead of switching the screen off; press it again or double-tap to wake. Its weather uses the location set in Weather and updates at most hourly while the phone sleeps, at the background check."
                  : "This panel has no backlight control yet, so brightness cannot be changed. Corners are changed in Appearance."
            color: MobileTheme.secondary
            font.family: MobileTheme.fontFamily
            font.pixelSize: 14
        }
    }
    signal appearanceRequested()
    ChoicePicker {
        id: timeoutPicker
        parent: page
        title: "Screen timeout"
        current: page.screenTimeout
        options: page.timeouts.map(seconds => ({value: seconds, label: page.timeoutName(seconds)}))
        onChosen: value => page.setScreenTimeout(value)
    }
    ChoicePicker {
        id: animationPicker
        parent: page
        title: "App animations"
        current: page.animations
        options: page.animationChoices
        onChosen: value => page.setAnimations(value)
    }
}
