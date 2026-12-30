#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Stage only the ARM64 link inputs from local, matching CPH2655 EROFS images.
# No mounts, root, device access or network. Never distribute the results.
set -euo pipefail
umask 077
if (( $# != 2 )); then
    echo "usage: $0 system_a.img vendor_a.img" >&2
    exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
dev=$(cd "$here/../../.." && pwd)
system=$(realpath -e "$1")
vendor=$(realpath -e "$2")
for tool in dump.erofs unzip readelf; do
    command -v "$tool" >/dev/null || { echo "Missing $tool" >&2; exit 1; }
done
mkdir -p "$dev/out"
out=$(mktemp -d "$dev/out/camera-link.XXXXXXXX")
echo "Staging private link inputs under $out" >&2

extract_lib() {
    local image=$1 src=$2 dest=$out/$3
    mkdir -p "$(dirname "$dest")"
    dump.erofs --cat --path="$src" "$image" >"$dest"
    LC_ALL=C readelf -h "$dest" | grep -E 'Machine: +AArch64' >/dev/null ||
        { echo "Expected an AArch64 library at $src" >&2; exit 1; }
}
while IFS= read -r lib; do
    case "$lib" in
        system/system/lib64/*.so) image=$system ;;
        vendor/lib64/*.so) image=$vendor ;;
        *) echo "Invalid library path: $lib" >&2; exit 1 ;;
    esac
    extract_lib "$image" "/${lib#*/}" "$lib"
done < "$here/client-libs.txt"
extract_lib "$vendor" /lib64/libOpenCL.so vendor/lib64/libOpenCL.so

# The Android 16 runtime APEX on the tested build contains an EROFS payload.
apex=$out/runtime.apex
payload=$out/runtime.img
trap 'rm -f -- "$apex" "$payload"' EXIT
dump.erofs --cat --path=/system/apex/com.android.runtime.apex "$system" >"$apex"
unzip -p "$apex" apex_payload.img >"$payload"
for name in libc.so libdl.so; do
    extract_lib "$payload" "/lib64/bionic/$name" "apex-runtime/root/lib64/bionic/$name"
done
printf '%s\n' "$out"
