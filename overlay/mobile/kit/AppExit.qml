pragma Singleton
import QtQuick
import Quickshell

// Quitting an app. Qt's D-Bus teardown at exit can wait forever on its
// thread (Qt 6.11's QDBusConnectionManager, a missed wake-up: any signal
// ends it), leaving the process behind its closed window until the app's
// next launch (the camera's: 190 MB). quit() leaves a detached helper that
// ends this process if it is still there three seconds on (October 16).
Singleton {
    function quit() {
        Quickshell.execDetached(["sh", "-c", "sleep 3; tr '\\0' ' ' < /proc/$1/cmdline 2>/dev/null | grep -q '^quickshell ' && kill -TERM $1",
                                 "omarchy-app-exit", String(Quickshell.processId)]);
        Qt.quit();
    }
}
