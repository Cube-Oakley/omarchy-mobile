#!/bin/bash
# Build diagnostic APS hosts only; stock libraries remain private in out/.
# Uses the same platform libc++ ABI as build-client.sh, without AIDL tools.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
dev=$(cd "$here/../../.." && pwd)
[[ $# == 1 ]] || { echo "usage: $0 OUT" >&2; exit 2; }
out=$(realpath -m "$1")
ndk=${NDK:-$dev/out/android-ndk/android-ndk-r28c/toolchains/llvm/prebuilt/linux-x86_64}
stock=${STOCK:-$dev/out/fp-survey}
[[ -f $stock/system/system/lib64/libc++.so ]] || { echo 'missing stock libc++' >&2; exit 1; }
mkdir -p "$out"
if [[ ! -d $out/libcxx ]]; then
    cp -a "$ndk/sysroot/usr/include/c++/v1" "$out/libcxx"
    sed -i 's/#define _LIBCPP_ABI_NAMESPACE __ndk1/#define _LIBCPP_ABI_NAMESPACE __1/' \
        "$out/libcxx/__config_site"
fi
"$ndk/bin/clang++" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
    -std=c++20 -O2 -Wall -Wextra -Werror -nostdinc++ -isystem "$out/libcxx" \
    "$here/aps-probe.cpp" -o "$out/aps-probe" -nostdlib++ \
    -L "$stock/system/system/lib64" -lc++ -ldl
"$ndk/bin/clang" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
    -std=c11 -O2 -Wall -Wextra -Werror "$here/aps-runtime-probe.c" \
    -o "$out/aps-runtime-probe" -ldl
printf 'built %s/aps-probe and aps-runtime-probe\n' "$out"
