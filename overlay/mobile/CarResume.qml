import QtQuick
import Quickshell
import Quickshell.Bluetooth
import Quickshell.Io
import Quickshell.Services.Mpris

// Music picks up again when a car connects, as a phone's music app does
// (the owner, October 21: the car itself only sends play when its button is
// pressed). Only a player the shade shows (MediaCard's choice: the one that
// played last, else one with a track), only for a car kit (Bluetooth class
// audio/video, hands-free or car audio; headphones are left alone), and only
// once the car is the audio output, so nothing starts on the speaker, and
// with the always-on VPN's tunnel up. The phone is held awake meanwhile: the
// car's connection woke it.
// In the car, mobile data (the owner, October 23): Wi-Fi goes off as a car
// kit connects (omarchy-mobile-wifi car), so a stream never rides home
// Wi-Fi fading away, and comes back once that car disconnects.
Scope {
    id: resume
    readonly property string wifiTool: Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-wifi"
    property string wifiCar: ""
    property bool resumeAfterWifi: false
    function carWifi(state, path) {
        carWifiTool.pending = carWifiTool.pending.concat([[state, path || ""]]);
        if (!carWifiTool.running) carWifiTool.next();
    }

    // The player that played last, as MediaCard follows it.
    property var lastPlaying: null
    Instantiator {
        model: Mpris.players
        delegate: Connections {
            required property MprisPlayer modelData
            target: modelData
            function onIsPlayingChanged() { if (modelData.isPlaying) resume.lastPlaying = modelData; }
        }
    }
    function shownPlayer() {
        const players = Mpris.players.values;
        for (const p of players) if (p.isPlaying) return p;
        if (lastPlaying && players.indexOf(lastPlaying) >= 0 && lastPlaying.trackTitle) return lastPlaying;
        for (const p of players) if (p.trackTitle) return p;
        return null;
    }

    Instantiator {
        model: Bluetooth.devices
        delegate: QtObject {
            required property BluetoothDevice modelData
            readonly property bool up: modelData.connected
            onUpChanged: {
                if (up) resume.connected(modelData);
                else if (resume.wifiCar !== "" && String(modelData.dbusPath) === resume.wifiCar) resume.carWifi("off");
            }
        }
    }

    property string carPath: ""
    // Whether this check started the hold (another may still need one).
    property bool ownHold: false
    function connected(device) {
        if (classCheck.running || waitOutput.running) return;
        carPath = String(device.dbusPath);
        // Held from the moment anything connects, until the check below
        // says it is no car with music to resume: the sleep policy keeps a
        // Bluetooth wake up only a moment, less than the check takes.
        ownHold = !stayAwake.running;
        stayAwake.running = true;
        classCheck.running = true;
    }
    function letGo() {
        if (ownHold && stayAwake.running) stayAwake.signal(15);
        ownHold = false;
    }
    // BlueZ's Class: major class 4 (audio/video), minor 2 (hands-free)
    // or 8 (car audio). The test car is 0x240408, hands-free.
    Process {
        id: classCheck
        command: ["busctl", "--system", "get-property", "org.bluez", resume.carPath, "org.bluez.Device1", "Class"]
        stdout: StdioCollector {}
        onExited: {
            const value = parseInt((stdout.text.trim().split(" ")[1]) || "0");
            const major = (value >> 8) & 0x1f, minor = (value >> 2) & 0x3f;
            if (major !== 4 || (minor !== 2 && minor !== 8)) {
                resume.letGo();
                return;
            }
            // The tunnel (and the music) once Wi-Fi is off: started over the
            // fading home Wi-Fi it would have to roam at once.
            resume.resumeAfterWifi = resume.shownPlayer() !== null;
            if (!resume.resumeAfterWifi)
                resume.letGo();
            resume.carWifi("on", resume.carPath);
        }
    }
    // The always-on VPN up first (vpn.py tunnel, which waits for it): the
    // stream then starts inside it and outlives home Wi-Fi as the car
    // drives off. Without one, at once.
    Process {
        id: tunnelUp
        command: [Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-vpn", "tunnel", "up"]
        onExited: {
            waitOutput.tries = 0;
            waitOutput.restart();
        }
    }
    // Self-clearing: the sleep daemon drops an inhibit file whose PID ended.
    // Let go early (TERM), the sleep and the file go at once.
    Process {
        id: stayAwake
        command: ["sh", "-c", "d=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/omarchy-mobile-sleep-inhibit; mkdir -p \"$d\"; sleep 35 & s=$!; echo $s > \"$d/car-resume\"; trap 'kill $s; rm -f \"$d/car-resume\"; exit 0' TERM; wait"]
    }
    Timer {
        id: waitOutput
        property int tries: 0
        interval: 1000
        onTriggered: if (!outputCheck.running) outputCheck.running = true
    }
    // omarchy-mobile-wifi car, one request at a time.
    Process {
        id: carWifiTool
        property var pending: []
        property var current: null
        stdinEnabled: true
        stdout: StdioCollector {}
        function next() {
            if (!pending.length) return;
            current = pending[0];
            pending = pending.slice(1);
            command = [resume.wifiTool, "car"];
            running = true;
        }
        onStarted: {
            write(JSON.stringify({ state: current[0], device: current[1] }) + "\n");
            stdinEnabled = false;
        }
        onExited: {
            stdinEnabled = true;
            let answer = {};
            try { answer = JSON.parse(stdout.text); } catch (e) {}
            if (current[0] === "on" && answer.ok) resume.wifiCar = current[1];
            if (current[0] === "on" && resume.resumeAfterWifi) {
                resume.resumeAfterWifi = false;
                tunnelUp.running = true;
            }
            if (current[0] === "off") resume.wifiCar = "";
            if (current[0] === "status" && answer.device) {
                // Wi-Fi left off for a car before a restart: back on unless
                // that car is connected again.
                const car = Bluetooth.devices.values.find(d => String(d.dbusPath) === answer.device);
                if (car && car.connected) resume.wifiCar = answer.device;
                else resume.carWifi("off");
            }
            console.log("MOBILE_CAR_WIFI " + current[0] + " " + (answer.wifi || answer.error || ""));
            Qt.callLater(next);
        }
    }
    Timer { interval: 30000; running: true; onTriggered: resume.carWifi("status") }
    Process {
        id: outputCheck
        command: [Quickshell.env("HOME") + "/.local/bin/omarchy-mobile-volume"]
        stdout: StdioCollector {}
        onExited: {
            let output = {};
            try { output = JSON.parse(stdout.text).output || {}; } catch (e) {}
            if (output.bluetooth) {
                const player = resume.shownPlayer();
                if (player && !player.isPlaying && player.canPlay) {
                    console.log("MOBILE_CAR_RESUME " + (player.identity || ""));
                    player.play();
                }
                return;
            }
            if (++waitOutput.tries < 12) waitOutput.restart();
        }
    }
}
