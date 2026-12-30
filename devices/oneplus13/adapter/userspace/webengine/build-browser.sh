#!/bin/bash
# Cross-builds the browser (overlay/mobile/browser/main.cpp) for the phone's
# /opt/omarchy-webengine prefix (README.md): clang against the WebEngine
# cross-build's sysroot, the laptop's moc. Output: out/webengine-pkgs/
# browser-build/omarchy-mobile-browser.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../../../.." && pwd)
SR=${SYSROOT:-$HOME/.cache/omarchy-webengine/sysroot}
I=$SR/usr/include/qt6
out=$repo/devices/oneplus13/out/webengine-pkgs/browser-build
mkdir -p "$out"
cd "$out"
/usr/lib/qt6/moc -I"$I" "$repo/overlay/mobile/browser/main.cpp" -o main.moc
modules=(QtCore QtGui QtDBus QtQml QtQuick QtNetwork QtWebEngineCore QtWebEngineQuick QtQmlModels QtOpenGL
         QtQmlIntegration QtQmlMeta QtQmlWorkerScript)
includes=(-I. -I"$I")
for module in "${modules[@]}"; do includes+=(-I"$I/$module"); done
clang++ --target=aarch64-unknown-linux-gnu --sysroot="$SR" -fuse-ld=lld -O2 -std=c++17 -fPIC -DQT_NO_DEBUG \
    "${includes[@]}" "$repo/overlay/mobile/browser/main.cpp" -L"$SR/usr/lib" \
    -lQt6WebEngineQuick -lQt6WebEngineCore -lQt6Quick -lQt6Qml -lQt6Network -lQt6Gui -lQt6DBus -lQt6Core \
    -o omarchy-mobile-browser.new
mv omarchy-mobile-browser.new omarchy-mobile-browser
echo "$out/omarchy-mobile-browser"
