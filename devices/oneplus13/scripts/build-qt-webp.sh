#!/bin/bash
# build-qt-webp.sh (on the OnePlus 13, as root): Qt's WebP image plugin,
# built from qtimageformats' own source for the installed Qt, into
# /usr/lib/qt6/plugins/imageformats/libqwebp.so. Arch Linux ARM's
# qt6-imageformats for this Qt (6.11.2-1) is gone from the mirror, and its
# newer one would need a newer qt6-base (never upgraded here). Without it,
# Settings' theme previews (omarchy.us serves WebP) and web images in widgets
# show nothing. The phone has no cmake: g++ and Qt's moc build the plugin's
# two files. Not pacman's: remove the file before installing
# qt6-imageformats one day.
#   build-qt-webp.sh SOURCE.tar.xz   (qtimageformats-everywhere-src-6.11.2,
#                                     from download.qt.io; check its .sha256)
set -euo pipefail
tarball=$1
version=$(pacman -Q qt6-base | awk '{print $2}' | cut -d- -f1)
[[ $tarball == *"-src-$version.tar.xz" ]] || { echo "the source must be qtimageformats $version" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tar -C "$work" -xJf "$tarball"
cd "$work"/qtimageformats-everywhere-src-"$version"/src/plugins/imageformats/webp
flags=$(pkg-config --cflags Qt6Gui)
private="-I/usr/include/qt6/QtGui/$version -I/usr/include/qt6/QtGui/$version/QtGui
         -I/usr/include/qt6/QtCore/$version -I/usr/include/qt6/QtCore/$version/QtCore"
/usr/lib/qt6/moc $flags main.cpp -o main.moc
# shellcheck disable=SC2086
g++ -O2 -fPIC -shared -std=c++17 -DQT_PLUGIN -DQT_NO_DEBUG -DQT_SHARED $flags $private -I. \
    main.cpp qwebphandler.cpp -o libqwebp.so $(pkg-config --libs Qt6Gui libwebp libwebpdemux libwebpmux)
install -m 0755 libqwebp.so /usr/lib/qt6/plugins/imageformats/libqwebp.so
sync
echo "installed /usr/lib/qt6/plugins/imageformats/libqwebp.so (Qt $version)"
