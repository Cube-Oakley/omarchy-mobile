pragma Singleton
import QtQuick
import Quickshell

// The shell's MobileStatus for the OWL harnesses (home.sh stages it as
// MobileStatus.qml): its properties with made-up values, and no processes,
// so a test starts no monitors and touches no hardware.
Singleton {
    property var battery: ({ available: true, capacity: 76, charging: false, status: "Discharging", health: "Good",
                             temperature_c: 31.5, voltage_v: 3.9, chargers: [] })
    property var wifi: ({})
    property var bluetooth: ({})
    property var volume: ({ available: true, percent: 40, muted: false })
    property var stats: ({})
    property var controls: ({ torch: false, haptics: true })
    property bool dnd: false
    property bool ambient: false
    readonly property int ambientLevel: 15
    property bool statsShown: false
    // What was asked of the controls helper.
    property var calls: []
    function control(args) { calls = calls.concat([args]); }
    function refresh() {}
    function setDnd(enabled) { dnd = enabled; }
    function brightness(level, final) {}
    function setAmbient(on) { ambient = on; }
}
