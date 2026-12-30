#!/bin/bash
# install-camera-stock.sh [CAMERA_OUT] [CLIENT_OUT] [KERNEL_TREE]: install
# stock's camera stack as a service: /opt/oneplus13-camera-stock on the phone,
# which start-native-camera.sh starts at boot when the boot tree has the stock
# camera's nodes (kernel/camera-stock). The package holds our builds only:
#   modules/RELEASE/   ipclite, synx-driver, evacc-sm8750, camera,
#                      camera_extension, msm-eva (kernel/camera-stock/build.sh
#                      in CAMERA_OUT, evacc from KERNEL_TREE)
#   bin/               cam-bridge, cam-client, stub-services and the shims
#                      (adapter/userspace/camera-stock/build-client.sh in
#                      CLIENT_OUT), enter-android (built on the phone)
#   cam-hal-lab.sh     the lab
#   SHA256SUMS
# Stock's own files stay where the lab reads them: /var/lib/omarchy-stock (its
# libraries and EVA firmware) and /opt/oneplus13-camera-fw (ICP firmware).
# The modules must be built for the kernel the phone runs. The previous
# package is kept as /opt/oneplus13-camera-stock.before.
set -euo pipefail
here=$(cd "$(dirname "$0")/../.." && pwd)
camera=${1:-$here/out/stock-camera}
client=${2:-$here/out/cam-client}
kernel=${3:-$here/out/linux-op13-stockcam}
S=$here/out/native-probe17/arch-session/ssh
rel=$(cat "$kernel/include/config/kernel.release")
running=$(timeout 30 "$S" uname -r)
[[ $rel == "$running" ]] || { echo "the modules are for $rel; the phone runs $running" >&2; exit 1; }

modules=("$camera/synx-build/msm/synx/ipclite.ko" "$camera/synx-build/msm/synx-driver.ko"
         "$kernel/drivers/clk/qcom/evacc-sm8750.ko" "$camera/build/camera.ko"
         "$camera/ext-build/camera_extension.ko" "$camera/eva-build/msm/msm-eva.ko")
programs=("$client/cam-bridge" "$client/cam-client" "$client/stub-services"
          "$client/omarchy-android-shim.so" "$client/omarchy-android-cxx-shim.so")
for ko in "${modules[@]}"; do
    [[ $(modinfo -F vermagic "$ko" | cut -d' ' -f1) == "$rel" ]] ||
        { echo "$ko: not built for $rel" >&2; exit 1; }
done
for f in "${programs[@]}"; do [[ -f $f ]] || { echo "missing $f" >&2; exit 1; }; done

stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
mkdir -p "$stage/modules/$rel" "$stage/bin"
cp "${modules[@]}" "$stage/modules/$rel/"
cp "${programs[@]}" "$stage/bin/"
cp "$here/scripts/camera-stock/cam-hal-lab.sh" "$here/scripts/camera-stock/camera-hwconfig.sed" "$stage/"
cp "$here/adapter/userspace/fingerprint/enter-android.c" "$stage/"
tar -C "$stage" -cf - . | timeout 120 "$S" 'set -e
new=/opt/oneplus13-camera-stock.new
rm -rf $new && mkdir -p $new && tar -xf - -C $new --no-same-owner
cc -O2 -Wall -o $new/bin/enter-android $new/enter-android.c && rm $new/enter-android.c
chmod 755 $new/cam-hal-lab.sh $new/bin/enter-android $new/bin/cam-bridge $new/bin/cam-client \
    $new/bin/stub-services
chmod 644 $new/bin/*.so $new/modules/*/*.ko
(cd $new && find . -type f ! -name SHA256SUMS | sort | xargs sha256sum > SHA256SUMS)
if [ -d /opt/oneplus13-camera-stock ]; then
    rm -rf /opt/oneplus13-camera-stock.before
    mv /opt/oneplus13-camera-stock /opt/oneplus13-camera-stock.before
fi
mv $new /opt/oneplus13-camera-stock
cd /opt/oneplus13-camera-stock && sha256sum --quiet -c SHA256SUMS && sync
echo "installed /opt/oneplus13-camera-stock ($(wc -l < SHA256SUMS) files)"'
