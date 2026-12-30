import QtQuick
import Quickshell
import Quickshell.Hyprland
import Quickshell.Io

// The shell writes a new stamp when the left-edge gesture commits.
// Whichever app window is on screen consumes it. Header back buttons
// stay in the app; this is the same signal.
Item {
    id: watch
    property string windowTitle: ""
    property string ownPid: String(Quickshell.processId)
    signal back()
    property string stamp: ""
    property bool ready: false
    function focused() {
        const tops = Hyprland.toplevels.values;
        for (let i = 0; i < tops.length; i++) {
            const window = tops[i];
            if (!window.workspace || window.workspace.id !== 1) continue;
            const info = window.lastIpcObject || {};
            const pid = info.pid ? String(info.pid) : "";
            if (watch.ownPid && pid === watch.ownPid) return true;
            const title = info.title ? info.title : (window.title || "");
            if (watch.windowTitle && title === watch.windowTitle) return true;
        }
        return false;
    }
    // The stamp file, watched: the shell rewrites it in place, so the watch
    // sees each gesture (a watch needs the file, so it is made first). It
    // was read every 160 ms before, a process six times a second for as
    // long as an app stayed open (October 16).
    readonly property string stampPath: (Quickshell.env("XDG_RUNTIME_DIR") || "/tmp") + "/omarchy-mobile/back"
    Process {
        id: prepare
        command: ["sh", "-c", "mkdir -p \"${1%/*}\" && { [ -e \"$1\" ] || : > \"$1\"; }", "omarchy-back", watch.stampPath]
        running: true
        onExited: stampFile.path = watch.stampPath
    }
    FileView {
        id: stampFile
        watchChanges: true
        printErrors: false
        onFileChanged: reload()
        onLoaded: {
            const text = stampFile.text().trim();
            if (!watch.ready) {
                watch.stamp = text;
                watch.ready = true;
                return;
            }
            if (!text || text === watch.stamp) return;
            watch.stamp = text;
            if (watch.focused()) watch.back();
        }
    }
}
