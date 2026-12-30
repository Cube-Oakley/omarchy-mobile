#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Offline only. The kernel checkout must already contain the board patch.
set -euo pipefail
if (( $# != 1 )); then
    echo "usage: $0 PATCHED_DODGE_KERNEL" >&2
    exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
linux=$(realpath -e "$1")
target=qcom/sm8750-oneplus-dodge.dtb
git -C "$linux" merge-base --is-ancestor 367831f0d5484589f566b72df38df33667001bb0 HEAD ||
    { echo "Expected a checkout based on dodge-v4-20261220" >&2; exit 1; }
test -s "$linux/arch/arm64/boot/dts/qcom/sm8750-oneplus-dodge-front-camera.dtsi" ||
    { echo "The front camera board patch is missing" >&2; exit 1; }
for cmd in dtc fdtoverlay dt-mk-schema dt-validate; do
    command -v "$cmd" >/dev/null || { echo "Missing $cmd" >&2; exit 1; }
done
python3 -c 'import libfdt'
mkdir -p "$here/../out"
out=$(mktemp -d "$here/../out/dodge-board.XXXXXXXX")
echo "Building the board description in $out"
export ARCH=arm64 CROSS_COMPILE=${CROSS_COMPILE-aarch64-linux-gnu-}
make -s -C "$linux" O="$out" defconfig
make -s -C "$linux" O="$out" W=1 DTC_FLAGS=-@ -j"${BUILD_JOBS:-4}" "$target"
dtb="$out/arch/arm64/boot/dts/$target"
dtc -@ -I dts -O dtb -o "$out/front.dtbo" "$here/dodge-front-camera.dtso"
fdtoverlay -i "$dtb" -o "$out/enabled.dtb" "$out/front.dtbo"
python3 -B "$here/check-front.py" "$dtb" "$out/enabled.dtb"
dt-mk-schema -j -o "$out/schemas.json" "$linux/Documentation/devicetree/bindings"
# Some dtschema versions report violations but return success.
if ! dt-validate -s "$out/schemas.json" "$dtb" "$out/enabled.dtb" > "$out/validate.log" 2>&1 ||
        [[ -s $out/validate.log ]]; then
    cat "$out/validate.log" >&2
    exit 1
fi
echo "Both DTBs passed the available schemas. No hardware was accessed."
