#!/usr/bin/env bash
# Add recording/container/audio plugins for the phone's pinned GStreamer.
# Build as nobody, install only plugins from a DESTDIR stage. Existing system
# libraries and distro-owned plugin files are never replaced.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
ssh_phone=$here/out/native-probe17/arch-session/ssh
work=$here/out/media-plugins-src
mkdir -p "$work"
[[ $($ssh_phone 'pkg-config --modversion gstreamer-1.0') == 1.28.7 ]]
[[ $($ssh_phone 'pkg-config --modversion glib-2.0') == 2.88.3 ]]
fetch() {
    local url=$1 sum=$2 file=$work/${1##*/}
    if [[ ! -f $file ]]; then
        curl --fail --location --silent --show-error "$url" -o "$file.tmp"
        mv "$file.tmp" "$file"
    fi
    printf '%s  %s\n' "$sum" "$file" | sha256sum -c --quiet
}
# SHA-256 values from the matching official upstream checksum manifests.
fetch https://gstreamer.freedesktop.org/src/gst-plugins-base/gst-plugins-base-1.28.7.tar.xz \
    ed6e5410f496d171818763af2265e7977154bc7f9b827e98acf8c5bed21dd5a7
fetch https://gstreamer.freedesktop.org/src/gst-plugins-good/gst-plugins-good-1.28.7.tar.xz \
    87256969c82cf3bc8574301f3e7044a90de0ac500a5a27d8ba38c4dde894dd8b
fetch https://download.gnome.org/sources/glib/2.88/glib-2.88.3.tar.xz \
    ab24d24e698dfa1e408b7bcdb508f4aafc906185a8b8ce72fdf79bbbdc9b383b
python3 - "$work" <<'PY'
import sys, tarfile
from pathlib import Path
p = Path(sys.argv[1])
with tarfile.open(p / 'glib-2.88.3.tar.xz') as archive:
    for name in ('glib-mkenums', 'glib-genmarshal'):
        source = archive.extractfile(f'glib-2.88.3/gobject/{name}.in').read().decode()
        (p / name).write_text(source.replace('@PYTHON@', '/usr/bin/python3')
                             .replace('@VERSION@', '2.88.3'))
PY
tar cf - -C "$work" gst-plugins-base-1.28.7.tar.xz \
    gst-plugins-good-1.28.7.tar.xz glib-mkenums glib-genmarshal |
    "$ssh_phone" 'set -eu
mkdir -p /var/tmp/op13-gst-media
cd /var/tmp/op13-gst-media
tar xf -
mkdir -p bin pkgconfig
mv glib-mkenums glib-genmarshal bin/
chmod 755 bin/*
tar xf gst-plugins-base-1.28.7.tar.xz
tar xf gst-plugins-good-1.28.7.tar.xz
sed -e "s|^glib_mkenums=.*|glib_mkenums=/var/tmp/op13-gst-media/bin/glib-mkenums|" \
    -e "s|^glib_genmarshal=.*|glib_genmarshal=/var/tmp/op13-gst-media/bin/glib-genmarshal|" \
    /usr/lib/pkgconfig/glib-2.0.pc > pkgconfig/glib-2.0.pc
chown -R nobody:nobody /var/tmp/op13-gst-media'
"$ssh_phone" 'runuser -u nobody -- env HOME=/var/tmp/op13-gst-media \
PATH=/var/tmp/op13-gst-media/bin:/var/tmp/pydeps/bin:/usr/bin \
PYTHONPATH=/var/tmp/pydeps PKG_CONFIG_PATH=/var/tmp/op13-gst-media/pkgconfig bash -se' <<'BUILD'
cd /var/tmp/op13-gst-media
common=(--prefix=/usr --libdir=lib --buildtype=release --wrap-mode=nofallback
    -Dauto_features=disabled -Dexamples=disabled -Dtests=disabled
    -Ddoc=disabled -Dnls=disabled)
for group in base good; do
    options=()
    [[ ! -f $group/meson-private/coredata.dat ]] || options+=(--reconfigure)
    if [[ $group == base ]]; then
        options+=(-Dintrospection=disabled -Dopus=enabled -Dalsa=enabled)
    else
        options+=(-Disomp4=enabled -Dmatroska=enabled -Dpulse=enabled
            -Dautodetect=enabled -Dwavparse=enabled -Dwavenc=enabled
            -Daudioparsers=enabled)
    fi
    meson setup "$group" "gst-plugins-$group-1.28.7" "${common[@]}" \
        "${options[@]}" > "$group-setup.log" 2>&1
    nice ninja -C "$group" -j2 > "$group-build.log" 2>&1
    meson install -C "$group" --destdir="$PWD/stage-$group" --no-rebuild \
        > "$group-install.log" 2>&1
done
BUILD
"$ssh_phone" 'bash -se' <<'INSTALL'
cd /var/tmp/op13-gst-media
destination=/usr/local/lib/omarchy-gstreamer
plugins=(stage-{base,good}/usr/lib/gstreamer-1.0/*.so)
# Check all destinations before installing any file.
for file in "${plugins[@]}"; do
    name=${file##*/}
    link=/usr/lib/gstreamer-1.0/$name
    if [[ -e $link || -L $link ]]; then
        [[ $(readlink "$link") == "$destination/$name" ]] || {
            echo "Refusing to replace existing plugin: $link" >&2
            exit 1
        }
    fi
    if ldd "$file" | grep -q "not found"; then
        echo "Unresolved plugin dependency: $file" >&2
        exit 1
    fi
done
mkdir -p "$destination"
for file in "${plugins[@]}"; do
    name=${file##*/}
    install -m644 "$file" "$destination/$name"
    ln -sfn "$destination/$name" "/usr/lib/gstreamer-1.0/$name"
done
for file in "${plugins[@]}"; do
    sha256sum "$destination/${file##*/}"
done > "$destination/media-plugins.sha256"
for element in mp4mux qtdemux matroskademux opusenc opusdec pulsesrc alsasrc; do
    gst-inspect-1.0 "$element" >/dev/null
done
echo 'Media plugins installed and discovered'
INSTALL
