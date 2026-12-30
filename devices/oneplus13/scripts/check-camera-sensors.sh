#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Private libcamera headers and the helper archive come from a host build.
set -euo pipefail
if (( $# != 3 )); then
    echo "usage: $0 LIBCAMERA_SOURCE MESON_BUILD STAGED_USR" >&2
    exit 2
fi
dev=$(cd "$(dirname "$0")/.." && pwd)
src=$(realpath -e "$1")
build=$(realpath -e "$2")
prefix=$(realpath -e "$3")
output=$(mktemp -d)
trap 'rm -rf -- "$output"' EXIT
"${CXX:-c++}" -std=c++20 -Wall -Wextra -DLIBCAMERA_BASE_PRIVATE \
    -include "$build/config.h" -I"$build/include" -I"$src/include" \
    -I"$src/src/ipa/libipa" "$dev/tests/camera-sensors.cpp" \
    "$build/src/ipa/libipa/libipa.a" -L"$prefix/lib" -lcamera -lcamera-base \
    -o "$output/sensors"
LD_LIBRARY_PATH="$prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    "$output/sensors" "$prefix/share/libcamera/ipa/simple"
