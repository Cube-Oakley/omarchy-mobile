#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Compile the camera drivers in isolation. No DT, image, install or device I/O.
set -euo pipefail
omamobile=0
if [[ ${1:-} == --omamobile ]]; then
    omamobile=1
    shift
fi
if (( $# < 1 || $# > 2 )); then
    echo "usage: $0 [--omamobile] LINUX_GIT_REPOSITORY [com.qti.sensormodule.dodgeultrawideS.bin]" >&2
    exit 2
fi
dev=$(cd "$(dirname "$0")/.." && pwd)
base=5225b8eec4c9bb21aecff6295fab6346a3c3738e
if (( omamobile )); then
    base=367831f0d5484589f566b72df38df33667001bb0  # dodge-v4-20261220
fi
linux=$(realpath -e "$1")
module=
if (( $# == 2 )); then
    module=$(realpath -e "$2")
    [[ -s $module && ${module##*/} == com.qti.sensormodule.dodgeultrawideS.bin ]] ||
        { echo "Expected the S variant ultrawide module file" >&2; exit 2; }
fi
git -C "$linux" cat-file -e "$base^{commit}"
mkdir -p "$dev/out"
tree=$(mktemp -d "$dev/out/camss-check.XXXXXXXX")
echo "Exporting Linux $base into $tree"
# A detached scratch tree makes the result inspectable with git diff --cached.
# Borrow the objects read-only. No remote, worktree or refs in the source are changed.
objects=$(git -C "$linux" rev-parse --path-format=absolute --git-path objects)
cd "$tree"
git init --template= -q
mkdir -p .git/info
printf '%s\n' "$objects" > .git/objects/info/alternates
git -c advice.detachedHead=false checkout -q --detach "$base"
series=$dev/kernel/camera
apply_patch_file() {
    local file=$1
    shift
    echo "Applying ${file##*/}"
    git apply --index --whitespace=fix "$@" "$file"
}
for file in "$series"/camss/00*.patch; do
    apply_patch_file "$file"
done
for file in "$series"/sensors/00*.patch; do
    if (( omamobile )); then
        case ${file##*/} in
            000[1-4]-*)
                apply_patch_file "$file" --exclude=drivers/media/i2c/Makefile
                continue ;;
            0005-*)
                apply_patch_file "$series/omamobile/dodge-sensor-kbuild.patch"
                apply_patch_file "$series/omamobile/dodge-ak7316.patch"
                continue ;;
        esac
    fi
    apply_patch_file "$file"
done
git diff --cached --check
# Never stage the generated vendor header or build products.
printf '%s\n' '/drivers/media/i2c/s5kjn5-oneplus13-s.h' >> .git/info/exclude
export ARCH=arm64 CROSS_COMPILE=${CROSS_COMPILE-aarch64-linux-gnu-}
make -s defconfig
if (( omamobile )); then
    scripts/kconfig/merge_config.sh -m .config arch/arm64/configs/sm8750.config
fi
scripts/config --enable MEDIA_SUPPORT --enable MEDIA_CAMERA_SUPPORT \
    --enable MEDIA_PLATFORM_SUPPORT --enable VIDEO_DEV --enable VIDEO_V4L2_SUBDEV_API \
    --enable MEDIA_CONTROLLER --disable MEDIA_SUBDRV_AUTOSELECT
scripts/kconfig/merge_config.sh -m .config "$dev/kernel/camss.config"
targets=(drivers/firmware/qcom/qcom_scm.o drivers/phy/phy-core.o
         drivers/phy/qualcomm/phy-qcom-mipi-csi2.o
         drivers/media/platform/qcom/camss/qcom-camss.o
         drivers/media/i2c/{imx615,lyt600,lyt808,ak7375,dw9719}.o)
if [[ -n $module ]]; then
    python3 -B "$dev/scripts/camera/s5kjn5-cphy-tables.py" "$module" \
        drivers/media/i2c/s5kjn5-oneplus13-s.h
    targets+=(drivers/media/i2c/s5kjn5.o)
else
    scripts/config --disable VIDEO_S5KJN5
    echo "Skipping S5KJN5. No local OnePlus module file supplied."
fi
make -s olddefconfig
make -j"${BUILD_JOBS:-4}" "${targets[@]}"
for obj in "${targets[@]}"; do
    [[ -s $obj ]] || { echo "Missing driver object: $obj" >&2; exit 1; }
done
echo "ARM64 camera driver object check passed in $tree"
