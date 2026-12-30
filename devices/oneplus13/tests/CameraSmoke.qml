// SPDX-License-Identifier: MIT
// Exercise plugin registration, construction and teardown with capture disabled.
import QtQuick
import OmarchyCamera 1.0

Item {
    CameraSession { id: camera; active: false }
    Viewfinder { session: camera }

    Component.onCompleted: {
        console.log("Loaded OmarchyCamera with capture disabled")
        Qt.callLater(Qt.quit)
    }
}
