#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Assemble the PKGBUILD inputs in a new directory. No network or device access.
set -euo pipefail
if [[ $# != 2 ]]; then
    echo "usage: $0 libcamera-v0.7.2.tar.gz NEW_DIRECTORY" >&2
    exit 2
fi
devices=$(cd "$(dirname "$0")/../.." && pwd)
package=$devices/oneplus13/adapter/camera/libcamera
# shellcheck source=../adapter/camera/libcamera/PKGBUILD
source "$package/PKGBUILD"
[[ ${#source[@]} == ${#sha512sums[@]} ]] || { echo "Incomplete input checksums" >&2; exit 1; }
mkdir -- "$2"
cp -- "$package/PKGBUILD" "$2/"
cp -- "$1" "$2/${source[0]##*/}"
cd "$2"
printf '%s  %s\n' "${sha512sums[0]}" "${source[0]##*/}" | sha512sum --check -
for ((i=1; i<${#source[@]}; i++)); do
    file=${source[i]}
    case "$file" in
        00[01][0-9]-*.patch|002[01]-*.patch) port=oneplus7pro ;;
        002[2-5]-*.patch) port=pixel7pro ;;
        *) port=oneplus13 ;;
    esac
    cp -- "$devices/$port/adapter/camera/libcamera/$file" .
    printf '%s  %s\n' "${sha512sums[i]}" "$file" | sha512sum --check --quiet -
done
