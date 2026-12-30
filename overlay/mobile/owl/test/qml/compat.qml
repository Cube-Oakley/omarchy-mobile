// Runs owl.mjs inside Qt 6's QML engine (V4), as Quickshell would:
//   QML_XHR_ALLOW_FILE_READ=1 QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 \
//     /usr/lib/qt6/bin/qml overlay/mobile/owl/test/qml/compat.qml -- path/to/widgets/*.owl path/to/widgets/examples/*.owl
// Exits 0 when every check passes. Ported from omalauncher's OWL language (MIT, Copyright (c) 2026 Simon Schubert and contributors).
import QtQuick
import "compat.mjs" as Compat

Item {
    Component.onCompleted: {
        var files = Qt.application.arguments.filter(function (a) { return /\.owl$/.test(a); });
        var texts = [];
        var left = files.length;
        function done() {
            var r = Compat.run(texts);
            console.log(r.log);
            Qt.exit(r.failed > 0 ? 1 : 0);
        }
        if (left === 0) { done(); return; }
        files.forEach(function (f, i) {
            var x = new XMLHttpRequest();
            x.onreadystatechange = function () {
                if (x.readyState !== XMLHttpRequest.DONE) return;
                texts[i] = { name: f.substring(f.lastIndexOf("/") + 1), text: x.responseText };
                if (--left === 0) done();
            };
            x.open("GET", "file://" + (f.charAt(0) === "/" ? "" : Qt.resolvedUrl(".").toString().replace("file://", "") + "/../../../../../../") + f);
            x.send();
        });
    }
}
