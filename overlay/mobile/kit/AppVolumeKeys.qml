import QtQuick
import Quickshell
import Quickshell.Io

// The volume keys for the app in front while `active` (a camera's shutter,
// as on Android): the shell sends each press here (pressed: "up" or
// "down"; a held key does not repeat) instead of changing the volume. The
// app claims them by writing its pid to the claim file; the shell checks it
// against the window in front, so an app in the background never gets them,
// and a call, an alarm, the lock screen and the shell's drawers keep them.
// Both files are written in place, so the watches see each change.
Item {
    id: keys
    property bool active: false
    signal pressed(string action)
    readonly property string ownPid: String(Quickshell.processId)
    readonly property string dir: (Quickshell.env("XDG_RUNTIME_DIR") || "/tmp") + "/omarchy-mobile"
    property bool ready: false
    property string stamp: ""

    function claim() {
        if (!ready) return;
        if (active) claimFile.setText(ownPid + "\n");
        else {
            // Given back only while still ours: another app may have claimed them.
            claimFile.reload();
            if (claimFile.text().trim() === ownPid) claimFile.setText("");
        }
    }
    onActiveChanged: claim()

    Process {
        command: ["sh", "-c", "mkdir -p \"$1\" && { [ -e \"$1/volume-key\" ] || : > \"$1/volume-key\"; }",
                  "omarchy-volume-keys", keys.dir]
        running: true
        onExited: {
            claimFile.path = keys.dir + "/volume-claim";
            keyFile.path = keys.dir + "/volume-key";
        }
    }
    FileView {
        id: claimFile
        blockLoading: true
        atomicWrites: false
        printErrors: false
    }
    // "ACTION STAMP", rewritten by the shell for each press.
    FileView {
        id: keyFile
        watchChanges: true
        printErrors: false
        onFileChanged: reload()
        onLoaded: {
            const text = keyFile.text().trim();
            if (!keys.ready) {
                keys.stamp = text;
                keys.ready = true;
                keys.claim();
                return;
            }
            if (!text || text === keys.stamp) return;
            keys.stamp = text;
            const action = text.split(" ")[0];
            if (keys.active && (action === "up" || action === "down")) keys.pressed(action);
        }
    }
}
