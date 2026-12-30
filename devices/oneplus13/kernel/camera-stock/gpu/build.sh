#!/bin/bash
# build.sh MATCHING_BUILT_KERNEL NEW_OUTPUT_DIRECTORY: the diagnostic
# msm-coherent-import module, against the exact running kernel's tree.
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd)
tree=$(realpath "$1")
out=$(realpath -m "$2")
[[ ! -e $out ]] || { echo "Output already exists: $out" >&2; exit 1; }
mkdir -p "$out"
cp "$here/msm-coherent-import.c" "$out/"
printf 'obj-m += msm-coherent-import.o\nccflags-y += -I%s/drivers/gpu/drm/msm -I%s/drivers/gpu/drm/msm/registers\n' "$tree" "$tree" > "$out/Makefile"
make -C "$tree" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$out" W=1 modules
modinfo -F vermagic "$out/msm-coherent-import.ko"
