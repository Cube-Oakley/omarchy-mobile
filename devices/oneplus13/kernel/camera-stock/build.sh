#!/bin/bash
# build.sh KERNEL_TREE OUT: stock's camera kernel stack for our kernel.
#
# Fetches, as OnePlus ships them for the OnePlus 13 (OnePlusOSS
# android_kernel_modules_and_devicetree_oneplus_sm8750), Qualcomm's
# camera-kernel, synx-kernel and eva-kernel, OPLUS's camera_extension, and
# the downstream headers they need (OnePlusOSS android_kernel_oneplus_sm8750),
# all pinned; applies the mainline patches here, adds compat/ (shims for what
# the 6.6 GKI had and 7.x dropped) and builds, against KERNEL_TREE (a built
# tree with eva/0001-clk-qcom-add-the-SM8750-EVA-clock-controller.patch,
# eva/0002 and 0003, and power/0007, 0009 and 0010 for camcc):
#   OUT/synx-build/msm   synx-driver.ko and synx/ipclite.ko (synx fences)
#   OUT/build            camera.ko (Spectra: CPAS, ICP, IFE/IPE/OFE, sensors)
#   OUT/ext-build        camera_extension.ko (OPLUS's commands)
#   OUT/eva-build/msm    msm-eva.ko (EVA, the warp and depth engine)
# Sources stay in OUT (out/stock-camera by convention).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
[[ $# == 2 && -n $1 && -n $2 ]] || { echo "usage: $0 BUILT_KERNEL CAMERA_OUT" >&2; exit 2; }
kernel=$(realpath -e "$1") out=$(realpath -m "$2")
[[ -s $kernel/Module.symvers ]] || { echo "Build the target kernel and modules first" >&2; exit 1; }
# Rebuilds replace the disposable Kbuild copies under OUT. Avoid clobbering
# an arbitrary directory or a different project with a build/ subdirectory.
if [[ -d $out && ! -d $out/src/.git ]]; then
    for name in src ksrc build synx-build ext-build eva-build; do
        [[ ! -e $out/$name ]] || { echo "Choose a fresh output directory" >&2; exit 1; }
    done
fi
modules_repo=https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750.git
modules_rev=d50b305f7da9e14715a25120a4ac7b1a4b8b97c3
kernel_repo=https://github.com/OnePlusOSS/android_kernel_oneplus_sm8750.git
kernel_rev=6028f47faddaa27700f8dd3a1d83906ea8f27170
jobs=${BUILD_JOBS:-$(nproc)}
[[ $jobs =~ ^[1-9][0-9]*$ ]] || { echo 'BUILD_JOBS must be a positive integer' >&2; exit 2; }
mkdir -p "$out"

fetch() {   # fetch DIR REPO REV PATH...
    local dir=$1 repo=$2 rev=$3; shift 3
    if [[ ! -d $dir/.git ]]; then
        git init -q "$dir"
        git -C "$dir" remote add origin "$repo"
    fi
    [[ $(git -C "$dir" remote get-url origin) == "$repo" ]] ||
        { echo "Unexpected source remote: $dir" >&2; exit 1; }
    git -C "$dir" sparse-checkout set --no-cone "$@"
    # A previously populated sparse checkout can be rebuilt offline.
    if ! git -C "$dir" cat-file -e "$rev^{commit}" 2>/dev/null; then
        git -C "$dir" fetch -q --depth 1 --filter=blob:none origin "$rev"
    fi
    git -C "$dir" checkout -q "$rev"
    # Include untracked files even if ignored. Reading .gitignore in a
    # partial clone can otherwise require another network fetch.
    local extra
    extra=$(git -C "$dir" ls-files --others)
    git -C "$dir" diff --quiet "$rev" --
    [[ -z $extra ]] || { echo "Unexpected files in source checkout: $dir" >&2; exit 1; }
}
fetch "$out/src" $modules_repo $modules_rev \
    '/vendor/qcom/opensource/camera-kernel/*' '/vendor/qcom/opensource/camera-devicetree/*' \
    '/vendor/qcom/opensource/synx-kernel/*' '/vendor/qcom/opensource/eva-kernel/*' \
    '/vendor/oplus/kernel/camera/*'
fetch "$out/ksrc" $kernel_repo $kernel_rev \
    '/include/linux/gunyah/*' '/include/linux/gunyah.h' '/include/uapi/linux/gunyah.h' \
    '/include/linux/qcom-dma-mapping.h' '/include/linux/qcom-iommu-util.h' \
    '/include/soc/qcom/secure_buffer.h' '/include/linux/leds-qti-flash.h' \
    '/include/linux/soc/qcom/msm_mmrm.h'

# Synx, Qualcomm's fences, and IPCLite, the memory they share with the EVA
# and ICP firmwares: CamX hands EVA its frames under synx fences.
synx=$out/synx-build
rm -rf "$synx"
cp -a "$out/src/vendor/qcom/opensource/synx-kernel" "$synx"
patch -s -d "$synx" -p1 <"$here/synx/synx-kernel-mainline-7.3.patch"
cp "$here/synx/synx.Kbuild" "$synx/msm/Kbuild"
make -C "$kernel" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$synx/msm" SYNX_ROOT="$synx" \
    -j"$jobs" modules
echo "built $synx/msm/synx-driver.ko and $synx/msm/synx/ipclite.ko"

build=$out/build
rm -rf "$build"
cp -a "$out/src/vendor/qcom/opensource/camera-kernel" "$build"
patch -s -d "$build" -p1 <"$here/0001-camera-kernel-mainline-7.3.patch"
cp -a "$here/compat" "$build/"
mkdir -p "$build/compat/linux/gunyah" "$build/compat/uapi/linux" "$build/compat/soc/qcom"
cp "$out"/ksrc/include/linux/gunyah/*.h "$build/compat/linux/gunyah/"
cp "$out/ksrc/include/linux/gunyah.h" "$out/ksrc/include/linux/qcom-dma-mapping.h" \
    "$out/ksrc/include/linux/qcom-iommu-util.h" "$build/compat/linux/"
cp "$out/ksrc/include/uapi/linux/gunyah.h" "$build/compat/uapi/linux/"
cp "$out/ksrc/include/soc/qcom/secure_buffer.h" "$build/compat/soc/qcom/"
cp "$out/ksrc/include/linux/leds-qti-flash.h" "$build/compat/linux/"
# arm-smmu keeps no fault IDs for others to read.
python3 - "$build/compat/linux/qcom-iommu-util.h" <<'PY'
import re, sys
p = sys.argv[1]
s = open(p).read()
m = re.search(r'extern int qcom_iommu_get_fault_ids\(struct iommu_domain \*domain,\s*\n\s*'
              r'struct qcom_iommu_fault_ids \*f_ids\);', s)
if not m:
    sys.exit('qcom_iommu_get_fault_ids declaration not found')
s = s[:m.start()] + '''static inline int qcom_iommu_get_fault_ids(struct iommu_domain *domain,
					   struct qcom_iommu_fault_ids *f_ids)
{
	return -EINVAL;
}''' + s[m.end():]
open(p, 'w').write(s)
PY
printf '#define CAMERA_COMPILE_TIME "%s"\n#define CAMERA_COMPILE_BY "omarchy"\n#define CAMERA_COMPILE_HOST "build.sh"\n' \
    "$(date -u +%FT%TZ)" >"$build/cam_generated_h"
make -C "$kernel" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$build" \
    CAMERA_KERNEL_ROOT="$build" KERNEL_ROOT="$kernel" KBUILD_EXTRA_CONFIGS="$here/probe.mk" \
    TARGET_SYNX_ENABLE=y SYNXVENDORDIR="$synx" KBUILD_EXTRA_SYMBOLS="$synx/msm/Module.symvers" \
    -j"$jobs" modules
echo "built $build/camera.ko ($(modinfo -F vermagic "$build/camera.ko" | cut -d' ' -f1))"

# OPLUS's camera_extension.ko: its commands hook camera.ko's subdevice ops.
ext=$out/ext-build
rm -rf "$ext"
cp -a "$out/src/vendor/oplus/kernel/camera/camera_extension" "$ext"
# Whole log lines (each record used to stay open: 1 s at every resume).
patch -s -d "$ext" -p1 <"$here/extension-log-newline.patch"
cp "$here/extension.Kbuild" "$ext/Kbuild"
cp "$here/compat/cam_ext_compat.c" "$ext/"
make -C "$kernel" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$ext" \
    CAMERA_KERNEL_ROOT="$build" KBUILD_EXTRA_SYMBOLS="$build/Module.symvers" \
    -j"$jobs" modules
echo "built $ext/camera_extension.ko"

# EVA (msm-eva): CamX's warp and depth nodes run on it.
eva=$out/eva-build
rm -rf "$eva"
cp -a "$out/src/vendor/qcom/opensource/eva-kernel" "$eva"
patch -s -d "$eva" -p1 <"$here/eva/eva-kernel-mainline-7.3.patch"
mkdir -p "$eva/compat/linux/soc/qcom"
cp "$here/eva/compat/eva_mainline_compat.h" "$eva/compat/"
cp "$here/compat/cam_compat_heap.c" "$eva/compat/eva_compat_heap.c"
cp "$out/ksrc/include/linux/soc/qcom/msm_mmrm.h" "$eva/compat/linux/soc/qcom/"
make -C "$kernel" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$eva" EVA_ROOT="$eva" \
    CAMERA_KERNEL_ROOT="$build" SYNX_ROOT="$synx" KBUILD_EXTRA_CONFIGS="$here/eva/eva-probe.mk" \
    KBUILD_EXTRA_SYMBOLS="$synx/msm/Module.symvers" -j"$jobs" modules
echo "built $eva/msm/msm-eva.ko"
