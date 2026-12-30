#!/usr/bin/env bash
# phone-gst-v4l2.sh: GStreamer's V4L2 codec elements (v4l2h264dec, v4l2h265dec,
# v4l2vp9dec, v4l2av1dec, v4l2h264enc, v4l2h265enc on the Iris video codec)
# and the video parsers they need (h264parse...), for the phone's installed
# GStreamer. The packages that carry them (gst-plugins-good, -bad) are in the
# phone's database but no longer on the mirror at that version, and a partial
# upgrade is not an option, so only these two plugins are built from the
# matching upstream sources, checked against upstream's SHA-256 sums, with
# adapter/gstreamer/*.patch applied (Qualcomm's compressed NV12 for Iris's
# encoder, imports at an offset: the camera's slow motion).
#
# The tarballs are fetched on the laptop (the phone has no package mirror),
# built on the phone with meson from /var/tmp/pydeps, and installed in
# /usr/local/lib/omarchy-gstreamer (the codec parsers library, through
# /etc/ld.so.conf.d/omarchy-gstreamer.conf) with the plugins linked into
# /usr/lib/gstreamer-1.0. glib-mkenums (glib2-devel, also gone from the
# mirror) comes from the matching glib source for the build only.
# Undo: remove the two links, the directory and the ld.so.conf.d file.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
S=$here/out/native-probe17/arch-session/ssh
work=$here/out/fp-work/gst-src
mkdir -p "$work"
gst=$($S 'pacman -Q gstreamer' | awk '{print $2}' | cut -d- -f1)
glib=$($S 'pacman -Q glib2' | awk '{print $2}' | cut -d- -f1)
echo "phone: gstreamer $gst, glib $glib"
fetch() {	# URL-DIR NAME SUMFILE
    (cd "$work" && { [[ -f $2 ]] || curl -sfLO "$1/$2"; } && curl -sfLO "$1/$3" &&
        grep -F " $2" "$3" | sha256sum -c --quiet)
}
fetch https://gstreamer.freedesktop.org/src/gst-plugins-good "gst-plugins-good-$gst.tar.xz" "gst-plugins-good-$gst.tar.xz.sha256sum"
fetch https://gstreamer.freedesktop.org/src/gst-plugins-bad "gst-plugins-bad-$gst.tar.xz" "gst-plugins-bad-$gst.tar.xz.sha256sum"
fetch "https://download.gnome.org/sources/glib/${glib%.*}" "glib-$glib.tar.xz" "glib-$glib.sha256sum"
tar xf "$work/glib-$glib.tar.xz" -C "$work" "glib-$glib/gobject/glib-mkenums.in"
sed -e 's|@PYTHON@|/usr/bin/python3|' -e "s|@VERSION@|$glib|" \
    "$work/glib-$glib/gobject/glib-mkenums.in" > "$work/glib-mkenums"
$S 'rm -rf /var/tmp/gstbuild && mkdir -p /var/tmp/gstbuild'
cp "$here"/adapter/gstreamer/*.patch "$work/"
tar cf - -C "$work" "gst-plugins-good-$gst.tar.xz" "gst-plugins-bad-$gst.tar.xz" glib-mkenums \
    $(cd "$work" && ls *.patch) | $S 'tar xf - -C /var/tmp/gstbuild'
$S "set -e; cd /var/tmp/gstbuild; export PATH=/var/tmp/pydeps/bin:\$PATH
tar xf gst-plugins-good-$gst.tar.xz; tar xf gst-plugins-bad-$gst.tar.xz
for p in *.patch; do patch -d gst-plugins-good-$gst -p1 < \$p; done
common='--prefix=/usr --buildtype=release -Dauto_features=disabled -Dexamples=disabled -Dtests=disabled -Ddoc=disabled -Dnls=disabled'
(cd gst-plugins-good-$gst && meson setup ../good \$common -Dv4l2=enabled >/dev/null)
install -m 0755 glib-mkenums /usr/bin/glib-mkenums
trap 'rm -f /usr/bin/glib-mkenums' EXIT
(cd gst-plugins-bad-$gst && meson setup ../bad \$common -Dvideoparsers=enabled -Dintrospection=disabled >/dev/null)
nice ninja -C good -j6 >/dev/null; nice ninja -C bad -j6 >/dev/null
D=/usr/local/lib/omarchy-gstreamer; mkdir -p \$D
cp -a bad/gst-libs/gst/codecparsers/libgstcodecparsers-1.0.so.0* \$D/
cp good/sys/v4l2/libgstvideo4linux2.so bad/gst/videoparsers/libgstvideoparsersbad.so \$D/
echo \$D > /etc/ld.so.conf.d/omarchy-gstreamer.conf; ldconfig
for p in libgstvideo4linux2.so libgstvideoparsersbad.so; do ln -sf \$D/\$p /usr/lib/gstreamer-1.0/\$p; done
rm -f /root/.cache/gstreamer-1.0/registry.*.bin
gst-inspect-1.0 video4linux2 | grep -E '^ +v4l2.*(dec|enc)'"
