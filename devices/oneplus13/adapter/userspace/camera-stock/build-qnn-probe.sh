#!/bin/bash
set -euo pipefail
[[ $# == 2 ]] || { echo "usage: $0 QNN_SDK_ROOT OUTPUT_DIRECTORY" >&2; exit 2; }
here=$(cd -- "$(dirname -- "$0")" && pwd)
dev=$(cd "$here/../../.." && pwd)
sdk=$(realpath "$1")
out=$(realpath -m "$2")
ndk=${NDK:-$dev/out/android-ndk/android-ndk-r28c/toolchains/llvm/prebuilt/linux-x86_64}
[[ -f $sdk/include/QNN/QnnInterface.h ]]
git -C "$here" check-ignore -q "$out/qnn-probe"
mkdir -p "$out"
"$ndk/bin/clang" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
    -std=c11 -O2 -Wall -Wextra -Werror -I"$sdk/include/QNN" \
    "$here/qnn-probe.c" -o "$out/qnn-probe" -ldl
