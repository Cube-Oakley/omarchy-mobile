# The browser on the OnePlus 13

The browser (`overlay/mobile/browser`) and its web apps (X, Grok, Snapchat)
run on Qt WebEngine 6.11.2, matching the image's qt6-base 6.11.2. The image's
package database is from September 25. By October 19 the Arch Linux ARM
mirror had moved to Qt 6.12, and its `qt6-webengine 6.11.2-2` holds 6.12.0
libraries. Neither can be installed without upgrading qt6-base, which must
not happen. So WebEngine lives in its own prefix, `/opt/omarchy-webengine`,
and only the browser uses it, through the wrapper here
(`~/.local/bin/omarchy-mobile-browser`).

What goes into the prefix (assembled on the laptop under
`out/webengine-pkgs/opt-omarchy-webengine`):
- `lib/libQt6WebEngineCore.so.6.11.2`: the patched build, stripped:
  `stage-0008` of October 6 (`~/.cache/omarchy-webengine`), which predates
  the frame queue (0004) and direct presentation (0007). `stage-0009`
  (0001-0009) was installed on October 21 and taken out the same evening:
  the browser with three restored tabs exited at start (SIGSEGV/SIGABRT,
  exit 139/134) on it and on the 0004+0007 build, never on stage-0008. It
  is kept beside it as `.stage-0009` (and stage-0008 as `.stage-0008`). The Pixel's V4L2 MFC
  decoder (0006/0008) finds no MFC and decodes in software.
- `lib/`: WebEngineQuick, QuickDelegatesQml, WebChannel(Quick) and
  Positioning(Quick) 6.11.2, from the cross-build's sysroot (a copy of the
  Pixel's /usr, so Arch's 6.11.2-1 packages).
- `lib/deps/`: the 28 libraries the phone lacks (ffmpeg 9 and its codecs,
  minizip, openh264, snappy, libxslt, libXdamage, ...). These come from the
  same sysroot, copied until `ldd` finds nothing missing on the phone.
- `libexec/QtWebEngineProcess`: built in the cross-build
  (`cmake --build . --target QtWebEngineProcess`).
- `resources/*.pak` and `translations/qtwebengine_locales/` from the
  cross-build's `src/core/Release/aarch64`. They match the patched core,
  which embeds its V8 snapshot (`use_v8_context_snapshot=false`).
- `qml/QtWebEngine`, `qml/QtWebChannel`, `qml/QtPositioning` from the sysroot.
- `bin/omarchy-mobile-browser`: `main.cpp` cross-compiled with clang against
  the sysroot (`build-browser.sh` here) (host `moc` for `main.moc`), in
  `out/webengine-pkgs/browser-build` (`SR` the sysroot, `I` its
  `usr/include/qt6`):
  `moc -I$I main.cpp -o main.moc`, then `clang++
  --target=aarch64-unknown-linux-gnu --sysroot=$SR -fuse-ld=lld -O2
  -std=c++17 -fPIC -DQT_NO_DEBUG -I. -I$I -I$I/MODULE...` for QtCore, QtGui,
  QtDBus, QtQml, QtQuick, QtNetwork, QtWebEngineCore, QtWebEngineQuick,
  QtQmlModels, QtOpenGL, QtQmlIntegration, QtQmlMeta and QtQmlWorkerScript,
  `main.cpp -L$SR/usr/lib -lQt6WebEngineQuick -lQt6WebEngineCore -lQt6Quick
  -lQt6Qml -lQt6Network -lQt6Gui -lQt6DBus -lQt6Core`. `Browser.qml` goes
  to `~/.local/share/omarchy-mobile/browser/` with it: the two change
  together.

Checked on October 19:
- X, Grok and Snapchat's web login load and render on the GPU (Mesa 26.2.3
  on renderD128).
- X and Grok wear the theme.
- `getUserMedia` gets the front camera at 720x1280 through the webcam
  bridge (`/dev/video20` and `/dev/video21`).

The Qt flick theme (`overlay/mobile/platformtheme`) is built on the phone
against its Qt (`/root/op13-dev/flicktheme`) and installed in
`~/.local/lib/qt6/plugins`. `scripts/start-ram-mobile.sh` selects it.
