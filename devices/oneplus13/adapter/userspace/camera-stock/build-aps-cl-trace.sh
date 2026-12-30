#!/bin/bash
# Proprietary clone and any captured kernels must remain in ignored out/.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
dev=$(cd "$here/../../.." && pwd)
[[ $# == 1 ]] || { echo "usage: $0 OUT" >&2; exit 2; }
out=$(realpath -m "$1")
case "$out/" in "$dev/out/"*) ;; *) echo 'output must be under device out/' >&2; exit 2 ;; esac
ndk=${NDK:-$dev/out/android-ndk/android-ndk-r28c/toolchains/llvm/prebuilt/linux-x86_64}
stock=${STOCK:-$dev/out/fp-survey}
headers=${CL_HEADERS:-$dev/out/mesa-a830/mesa-26.2.3/include}
mkdir -p "$out"
# Same-length SONAME change only. No executable instructions are changed.
python3 - "$stock/vendor/lib64/libOpenCL.so" "$out/libCLorig.so" <<'PY'
import pathlib, struct, sys
source, destination = map(pathlib.Path, sys.argv[1:])
data = bytearray(source.read_bytes())
assert data[:6] == b'\x7fELF\x02\x01', 'expected little-endian ELF64'
assert struct.unpack_from('<H', data, 18)[0] == 183, 'expected AArch64'
phoff = struct.unpack_from('<Q', data, 32)[0]
phsize, phnum = struct.unpack_from('<HH', data, 54)
assert phsize == 56
segments = [struct.unpack_from('<IIQQQQQQ', data, phoff + i * phsize) for i in range(phnum)]
dynamic, = [p for p in segments if p[0] == 2]
entries = {}
for offset in range(dynamic[2], dynamic[2] + dynamic[5], 16):
    tag, value = struct.unpack_from('<QQ', data, offset)
    if not tag: break
    entries[tag] = value
strtab = entries[5]
segment, = [p for p in segments if p[0] == 1 and p[3] <= strtab < p[3] + p[5]]
start = segment[2] + strtab - segment[3] + entries[14]
old, new = b'libOpenCL.so\0', b'libCLorig.so\0'
assert len(old) == len(new) and data[start:start + len(old)] == old
assert entries[14] + len(old) <= entries[10]
data[start:start + len(old)] = new
destination.write_bytes(data)
PY
"$ndk/bin/clang" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
    -std=c11 -O2 -Wall -Wextra -Werror -fPIC -shared -I "$headers" \
    "$here/aps-cl-trace.c" -o "$out/libOpenCL.so" -ldl \
    -Wl,-soname,libOpenCL.so -Wl,-rpath,/data/local/omarchy-aps/cltrace \
    -Wl,--no-as-needed -L "$out" -l:libCLorig.so
"$ndk/bin/clang" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
    -std=c11 -O2 -Wall -Wextra -Werror -fPIC -shared \
    "$here/aps-gsl-drm-probe.c" -o "$out/aps-gsl-drm-probe.so" -Wl,-z,global -ldl
printf 'built diagnostic OpenCL wrapper in %s\n' "$out"
"$ndk/bin/clang" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
    -std=gnu11 -O2 -Wall -Wextra -Werror -I "$headers" \
    "$here/aps-dmabuf-probe.c" -o "$out/aps-dmabuf-probe" -ldl
"$ndk/bin/clang" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
    -std=gnu11 -O2 -Wall -Wextra -Werror -I "$headers" \
    "$here/aps-dmabuf-thread-probe.c" -o "$out/aps-dmabuf-thread-probe" -ldl
