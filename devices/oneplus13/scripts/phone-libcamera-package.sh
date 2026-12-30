#!/usr/bin/env bash
# Build the OnePlus 13 CAMSS package over the configured USB SSH link.
# Pass "install" to replace the phone's libcamera packages after the build.
set -euo pipefail
if (( $# > 1 )) || [[ $# == 1 && $1 != install ]]; then
    echo "usage: LIBCAMERA_SOURCE=ARCHIVE $0 [install]" >&2
    exit 2
fi
here=$(cd "$(dirname "$0")/.." && pwd)
ssh=$here/out/native-probe17/arch-session/ssh
tarball=${LIBCAMERA_SOURCE:-$here/out/libcamera-v0.7.2.tar.gz}
if [[ ! -e $tarball && -z ${LIBCAMERA_SOURCE:-} ]]; then
    tarball=$here/../oneplus7pro/.work/libcamera/libcamera-v0.7.2.tar.gz
fi
[[ -s $tarball ]] || { echo "Set LIBCAMERA_SOURCE to the libcamera v0.7.2 archive" >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
"$here/scripts/stage-libcamera.sh" "$tarball" "$tmp/src"
dir=$("$ssh" 'if [[ -d /sys/module/qcom_camss ]]; then echo "Stop CAMSS before building" >&2; exit 1; fi
    mktemp -d /var/tmp/libcamera-pkg.XXXXXXXX')
[[ $dir =~ ^/var/tmp/libcamera-pkg\.[[:alnum:]]{8}$ ]] || { echo 'Unexpected build directory' >&2; exit 1; }
tar czf - -C "$tmp/src" . | "$ssh" "tar xzf - -C $dir && chown -R nobody:nobody $dir"
meson=meson
"$ssh" 'command -v meson >/dev/null' || meson=/var/tmp/pydeps/bin/meson
"$ssh" "set -eo pipefail; cd $dir && nice -n 15 runuser -u nobody -- env HOME=$dir MESON=$meson BUILD_JOBS=6 \
    makepkg --noconfirm --nocheck 2>&1 | tail -15; ls -la $dir/*.pkg.tar.*"
if [[ ${1:-} == install ]]; then
    "$ssh" "set -eo pipefail; pacman -U --noconfirm $dir/libcamera-oneplus13-*.pkg.tar.* 2>&1 | tail -3; cam --list"
fi
