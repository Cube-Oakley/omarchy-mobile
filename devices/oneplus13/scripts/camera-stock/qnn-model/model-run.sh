#!/bin/bash
# model-run.sh MODEL [EXTRA...] (phone): stock's hybrid RAW model MODEL (in
# /odm/etc/camera/hybridraw_models) through qnn-net-run on the CDSP's HTP,
# with the inputs in /data/local/omarchy-aps/jdd; outputs in jdd/out-MODEL.
set -euo pipefail
model=$1; shift
root=/run/cam-hal
pid=$(cat /run/cam-hal-logs/lab.pid)
export ENTER_LIBS=/odm/lib64:/vendor/lib64:/vendor/lib64/hw:/system/lib64:/system_ext/lib64
export ENTER_PRELOAD='/system/lib64/omarchy-android-shim.so /system/lib64/omarchy-android-cxx-shim.so'
export ENTER_UID=0 ENTER_GID=0
export ADSP_LIBRARY_PATH='/odm/lib/rfsa/adsp;/vendor/dsp;/vendor/lib64/rfs/dsp'
export ENTER_KEEP='ADSP_LIBRARY_PATH'
unset ENTER_CAPS
rm -rf $root/data/local/omarchy-aps/jdd/out-$model
exec timeout --kill-after=5s 120s nsenter -t "$pid" -m -p -r -w -- \
    unshare -m --propagation private bash -se -- "$model" "$@" <<'INNER'
root=/run/cam-hal
mount -t tmpfs -o size=1m,mode=0755 jdd-dev "$root/dev"
for name in null zero random urandom fastrpc-cdsp fastrpc-cdsp-secure; do
    touch "$root/dev/$name"; mount --bind "/dev/$name" "$root/dev/$name"
done
mkdir "$root/dev/dma_heap"; touch "$root/dev/dma_heap/system"
mount --bind /dev/dma_heap/system "$root/dev/dma_heap/system"
mount --bind /opt/oneplus13-cdsp/dsp/cdsp "$root/vendor/dsp"; mount -o remount,bind,ro "$root/vendor/dsp"
model=$1; shift
/opt/oneplus13-camera-stock/bin/enter-android "$root" /data/local/omarchy-aps/jdd/qnn-net-run \
    --backend libQnnHtp.so --retrieve_context /odm/etc/camera/hybridraw_models/$model.bin \
    --input_list /data/local/omarchy-aps/jdd/list.txt --output_dir /data/local/omarchy-aps/jdd/out-$model \
    --use_native_input_files --use_native_output_files "$@" 2>&1 | grep -v "linker\|trace file" | tail -15
INNER
