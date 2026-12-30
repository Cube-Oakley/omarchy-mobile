#!/bin/bash
# Experimental standalone ART host. Requires stock APEXes, generated linker
# config and the recovered full stock boot classpath from the existing ART lab.
# No production camera files, properties or Binder mappings are changed.
set -euo pipefail
case ${1:-} in
    --lifecycle|--inventory|--buffers) [[ $# == 1 ]] || exit 2 ;;
    --metadata|--frames|--config|--device-config) [[ $# == 2 ]] || exit 2 ;;
    --init|--decision-config) [[ $# == 3 ]] || exit 2 ;;
    --process|--process-v6|--process-legacy|--process-raw|--decision|--capture-context|--aihd-object-probe) [[ $# == 4 ]] || exit 2 ;;
    --photo-worker) [[ $# == 6 && ( $6 == common || $6 == night || $6 == aiHighPixel ) && $5 =~ ^/data/local/omarchy-aps/[A-Za-z0-9._-]+$ ]] || exit 2 ;;
    --process-raw-pair) [[ $# == 5 && ${APS_AIHD_SDSR:-0} != 1 ]] || exit 2 ;;
    --decision-mode) [[ ( $# == 5 || ( $# == 6 && $6 == rear_sat ) ) && ( $5 == common || $5 == night ) ]] || exit 2 ;;
    *) echo "usage: $0 --lifecycle|--inventory|--buffers|--frames DIRECTORY|--metadata PREFIX|--config NEW_FILE|--decision-config NAME NEW_FILE|--aihd-object-probe APK ZOOM NEW_DIRECTORY|--init PREFIX APS_ALGORITHM|--process/--process-v6/--process-legacy/--process-raw/--decision/--capture-context PREFIX FRAME_DIRECTORY NEW_OUTPUT_DIRECTORY|--photo-worker PREFIX PREVIEW_DIRECTORY NEW_OUTPUT_DIRECTORY NEW_RAW_DIRECTORY common/night/aiHighPixel|--process-raw-pair PREFIX FRAME_DIRECTORY NEW_OUTPUT_DIRECTORY NEXT_FRAME_DIRECTORY|--decision-mode PREFIX FRAME_DIRECTORY NEW_OUTPUT_DIRECTORY common/night [rear_sat]" >&2; exit 2 ;;
esac
if [[ $1 == --photo-worker ]]; then
    # Prefer terminating this experimental worker over the user's desktop if
    # the conservative shared-worker memory floor still proves insufficient.
    printf '1000\n' > "/proc/$$/oom_score_adj"
fi
if [[ ${APS_DECISION_TRACE:-0} == 1 ]]; then
    [[ $1 == --decision || $1 == --decision-mode ]] || exit 2
fi
root=/run/cam-hal
classpath=${APS_CLASSPATH_FILE:-/root/op13-dev/art-classpath.sh}
[[ -r $classpath ]] || { echo "missing stock classpath: $classpath" >&2; exit 1; }
source "$classpath"
: "${BOOTCLASSPATH:?stock boot classpath missing}" "${DEX2OATBOOTCLASSPATH:?stock dex2oat classpath missing}"
pid=$(cat /run/cam-hal-logs/lab.pid)
[[ $pid =~ ^[1-9][0-9]*$ ]] && kill -0 "$pid"
[[ -s /var/lib/omarchy-stock/linkerconfig/ld.config.txt ]]
for file in aps-sdk-probe.jar aps-sdk-shim.so ocs-sdk.jar aps-art-shim.so \
            aps-vendor-shim.so aps-cxx-shim.so aps-worker-loader.so aps-linker-config.py; do
    [[ -r $root/data/local/omarchy-aps/$file ]] || { echo "missing $file" >&2; exit 1; }
done
# This is a private callback ABI, verified only on this extracted firmware.
expected=2703cca48249c5a30648c8a018981b6a9b09da5e2474ff4fc412ae509ec94eda
read -r actual _ < <(sha256sum "$root/odm/lib64/libAlgoProcess.so")
[[ $actual == "$expected" ]] || { echo 'unsupported APS core build' >&2; exit 1; }
expected=91eb27cbeec32fdc606a635e76736bea92cbad7a3cb36bc13c27f7c9d980dc87
read -r actual _ < <(sha256sum "$root/system_ext/lib64/libAPSClient-cmd-jni-extension.oplus.so")
[[ $actual == "$expected" ]] || { echo 'unsupported APS JNI build' >&2; exit 1; }
if [[ ${APS_DECISION_TRACE:-0} == 1 ]]; then
    expected=548da124a432010a464ce6b14b5ce23cfd219dff186e1c81a6ea76ee7932c156
    read -r actual _ < <(sha256sum "$root/odm/lib64/libAlgoInterface.so")
    [[ $actual == "$expected" ]] || { echo 'unsupported APS decision trace build' >&2; exit 1; }
fi
export BOOTCLASSPATH=$BOOTCLASSPATH:/data/local/omarchy-aps/ocs-sdk.jar:/data/local/omarchy-aps/aps-sdk-probe.jar
export DEX2OATBOOTCLASSPATH
export CLASSPATH=/data/local/omarchy-aps/aps-sdk-probe.jar:/data/local/omarchy-aps/ocs-sdk.jar
export ANDROID_ROOT=/system ANDROID_DATA=/data ANDROID_ART_ROOT=/apex/com.android.art
export ANDROID_I18N_ROOT=/apex/com.android.i18n ANDROID_TZDATA_ROOT=/apex/com.android.tzdata
export ENTER_KEEP='BOOTCLASSPATH DEX2OATBOOTCLASSPATH CLASSPATH ANDROID_ROOT ANDROID_DATA ANDROID_ART_ROOT ANDROID_I18N_ROOT ANDROID_TZDATA_ROOT'
export ENTER_KEEP="$ENTER_KEEP OMARCHY_LOG_PRIORITY"
if [[ ${APS_REFRESH_DECISION:-0} != 0 ]]; then
    [[ $APS_REFRESH_DECISION == 1 && $1 == --photo-worker ]] || exit 2
    export APS_REFRESH_DECISION ENTER_KEEP="$ENTER_KEEP APS_REFRESH_DECISION"
fi
if [[ ${APS_SESSION_FIRST:-0} != 0 ]]; then
    [[ $APS_SESSION_FIRST == 1 && ${APS_REFRESH_DECISION:-0} == 1 && $1 == --photo-worker ]] || exit 2
    export APS_SESSION_FIRST ENTER_KEEP="$ENTER_KEEP APS_SESSION_FIRST"
fi
if [[ ${APS_OVERLAP_INIT:-0} != 0 ]]; then
    [[ $APS_OVERLAP_INIT == 1 && ${APS_SESSION_FIRST:-0} == 1 && $1 == --photo-worker ]] || exit 2
    export APS_OVERLAP_INIT ENTER_KEEP="$ENTER_KEEP APS_OVERLAP_INIT"
fi
if [[ ${APS_VERIFY_SHARED_RAW:-0} != 0 ]]; then
    [[ $APS_VERIFY_SHARED_RAW == 1 && ${APS_SHARED_RAW:-0} == 1 ]] || exit 2
    export APS_VERIFY_SHARED_RAW ENTER_KEEP="${ENTER_KEEP:-} APS_VERIFY_SHARED_RAW"
fi
if [[ ${APS_SHARED_RAW:-0} != 0 ]]; then
    [[ $APS_SHARED_RAW == 1 && ${APS_PREWARM:-0} == 1 ]] || exit 2
    export APS_SHARED_RAW ENTER_KEEP="${ENTER_KEEP:-} APS_SHARED_RAW"
fi
if [[ ${APS_PREWARM:-0} != 0 ]]; then
    [[ $APS_PREWARM == 1 && ${APS_OVERLAP_INIT:-0} == 1 && ${APS_SESSION_CONTROL:-0} == 1 && $1 == --photo-worker ]] || exit 2
    export APS_PREWARM ENTER_KEEP="$ENTER_KEEP APS_PREWARM"
fi
if [[ ${APS_FAST_SHUTTER:-0} != 0 ]]; then
    # Idle preview decisions (<job>.idle) come with the fast shutter.
    [[ $APS_FAST_SHUTTER == 1 && ${APS_PREWARM:-0} == 1 && $1 == --photo-worker ]] || exit 2
    export APS_FAST_SHUTTER ENTER_KEEP="$ENTER_KEEP APS_FAST_SHUTTER"
fi
if [[ ${APS_PIPELINE:-0} != 0 ]]; then
    [[ $APS_PIPELINE == 1 && ${APS_PREWARM:-0} == 1 && $1 == --photo-worker ]] || exit 2
    export APS_PIPELINE ENTER_KEEP="$ENTER_KEEP APS_PIPELINE"
fi
if [[ ${APS_EARLY_RESULT:-0} != 0 ]]; then
    [[ $APS_EARLY_RESULT == 1 && ${APS_SESSION_FIRST:-0} == 1 && ${APS_LIVE_PAIR:-0} == 0 && $1 == --photo-worker ]] || exit 2
    export APS_EARLY_RESULT ENTER_KEEP="$ENTER_KEEP APS_EARLY_RESULT"
fi
if [[ ${APS_SESSION_CONTROL:-0} != 0 ]]; then
    [[ $APS_SESSION_CONTROL == 1 && ${APS_SESSION_FIRST:-0} == 1 && ${APS_LIVE_PAIR:-0} == 0 &&
       ${APS_EARLY_RESULT:-0} == 0 && $1 == --photo-worker ]] || exit 2
    export APS_SESSION_CONTROL ENTER_KEEP="$ENTER_KEEP APS_SESSION_CONTROL"
fi
if [[ ${APS_LIVE_PAIR:-0} != 0 ]]; then
    [[ $APS_LIVE_PAIR == 1 && ${APS_SESSION_FIRST:-0} == 1 && $1 == --photo-worker ]] || exit 2
    export APS_LIVE_PAIR ENTER_KEEP="$ENTER_KEEP APS_LIVE_PAIR"
fi
if [[ ${APS_ANY_LENS:-0} != 0 ]]; then
    [[ $APS_ANY_LENS == 1 && ${APS_SESSION_FIRST:-0} == 1 && $1 == --photo-worker ]] || exit 2
    export APS_ANY_LENS ENTER_KEEP="$ENTER_KEEP APS_ANY_LENS"
fi
# Lab only: APS sees lux index N in every frame (ApsSdkProbe.testLux)
if [[ -n ${APS_TEST_LUX:-} ]]; then
    [[ $APS_TEST_LUX =~ ^[0-9]{1,4}$ ]] || exit 2
    export APS_TEST_LUX ENTER_KEEP="$ENTER_KEEP APS_TEST_LUX"
fi
# Lab only: the QNN backend through aps-qnn-trace.c (libQnnHtp.so's
# executions logged; the first APS_QNN_DUMP (4) runs of feature 64's EV0
# model, its 496x656 patches, dumped to qnnwrap/dump)
if [[ ${APS_QNN_TRACE:-0} != 0 ]]; then
    [[ $APS_QNN_TRACE == 1 && ${APS_QNN_DUMP:-4} =~ ^[0-9]{1,2}$ ]] || exit 2
    export APS_QNN_DUMP_DIR=/data/local/omarchy-aps/qnnwrap/dump APS_QNN_DUMP_SHAPE=1x496x656x3
    export ENTER_KEEP="$ENTER_KEEP APS_QNN_DUMP_DIR APS_QNN_DUMP_SHAPE APS_QNN_DUMP"
fi
# Lab only: the worker keeps stock's feature 74 (ApsRawCapture.dolForMainIzoom)
if [[ -n ${APS_IZOOM_MAIN:-} ]]; then
    [[ $APS_IZOOM_MAIN == 0 || $APS_IZOOM_MAIN == 1 ]] || exit 2
    export APS_IZOOM_MAIN ENTER_KEEP="$ENTER_KEEP APS_IZOOM_MAIN"
fi
# Lab only: the worker keeps stock's feature 64 (ApsRawCapture.binnedHybridRaw)
if [[ -n ${APS_HDR_FUSION_TELE:-} ]]; then
    [[ $APS_HDR_FUSION_TELE == 0 || $APS_HDR_FUSION_TELE == 1 ]] || exit 2
    export APS_HDR_FUSION_TELE ENTER_KEEP="$ENTER_KEEP APS_HDR_FUSION_TELE"
fi
if [[ ${APS_JPEG_OUTPUT:-0} == 1 ]]; then
    [[ ( $1 == --process-raw || $1 == --process-raw-pair || $1 == --photo-worker ) ]] || exit 2
    export ENTER_KEEP="$ENTER_KEEP APS_JPEG_OUTPUT"
fi
if [[ -n ${APS_JPEG_TZ:-} ]]; then
    [[ ( $1 == --process-raw || $1 == --process-raw-pair || $1 == --photo-worker ) && ${APS_JPEG_OUTPUT:-0} == 1 &&
       $APS_JPEG_TZ =~ ^[A-Za-z0-9_+-]+(/[A-Za-z0-9_+-]+)*$ ]] || exit 2
    export TZ=$APS_JPEG_TZ
    export ENTER_KEEP="$ENTER_KEEP TZ"
fi
export ENTER_KEEP="$ENTER_KEEP APS_AWAIT_ODNN APS_RAW_DUMP APS_CL_DUMP_DIR APS_CL_REJECT_BINARY"
if [[ ${APS_RPC_MAP_TRACE:-0} == 1 ]]; then
    [[ ( $1 == --process-raw || $1 == --process-raw-pair || $1 == --photo-worker ) && ${APS_CDSP:-0} == 1 ]] || exit 2
    read -r hash _ < <(sha256sum "$root/vendor/lib64/libcdsprpc.so")
    [[ $hash == 42803bd98d40687050098a58558266c4b41af6405eb5010939b74423bf43d14e ]] || exit 2
    export ENTER_KEEP="$ENTER_KEEP APS_RPC_MAP_TRACE"
fi
if [[ ${APS_GPU_ALLOCATOR:-0} == 1 ]]; then
    [[ ( $1 == --process-raw || $1 == --process-raw-pair || $1 == --photo-worker ) && ${APS_STOCK_DRM:-0} == 1 ]] || exit 2
    export ENTER_KEEP="$ENTER_KEEP APS_GPU_ALLOCATOR"
fi
if [[ ${APS_DECISION_TRACE:-0} == 1 ]]; then
    export ENTER_KEEP="$ENTER_KEEP APS_DECISION_TRACE"
fi
if [[ ${APS_AIHD_SDSR:-0} == 1 ]]; then
    [[ ( $1 == --process-raw || $1 == --process-raw-pair || $1 == --photo-worker ) && ${APS_CDSP:-0} == 1 ]] || exit 2
    # The completion checks below follow this exact model/blender binary.
    read -r hash _ < <(sha256sum "$root/odm/lib64/libOPAlgoCamHybridRaw.so")
    [[ $hash == 38432158ef22cc24ba0eb9129a39664a6f31a71345f995d9f99b8c70f92c16f8 ]] || exit 2
    export ENTER_KEEP="$ENTER_KEEP APS_AIHD_SDSR"
fi
if [[ ${APS_CL_SYNC_IMPORT:-0} == 1 ]]; then
    [[ ${APS_CL_TRACE:-0} == 1 && ${APS_STOCK_DRM:-0} == 1 && ( $1 == --process-raw || $1 == --process-raw-pair || $1 == --photo-worker ) ]] || exit 2
    export ENTER_KEEP="$ENTER_KEEP APS_CL_SYNC_IMPORT"
fi
if [[ ${APS_CL_COHERENT_IMPORT:-0} == 1 ]]; then
    # Coherent GPU mapping of stock's IO-coherent imports: the diagnostic
    # kernel/camera-stock/gpu/msm-coherent-import module must be loaded.
    [[ ${APS_CL_SYNC_IMPORT:-0} == 1 && ${APS_CDSP:-0} == 1 && -c /dev/msm-coherent-import ]] || exit 2
    export ENTER_KEEP="$ENTER_KEEP APS_CL_COHERENT_IMPORT APS_CL_COHERENT_SERIAL APS_CL_COHERENT_SYNC"
fi
if [[ ${APS_STOCK_DRM:-0} == 1 ]]; then
    [[ -c /dev/dri/renderD128 && ! -e /dev/dri/renderD129 ]]
    read -r hash _ < <(sha256sum "$root/vendor/lib64/libgsl.so")
    [[ $hash == acf981cc71940ec0452074f2ab717fc7a12da70bc382b9eaaefbaef8c354cb2b ]]
    export APS_DRM_FIX_WAIT=1 APS_DRM_DEFER_INIT=1
    export ENTER_KEEP="$ENTER_KEEP APS_STOCK_DRM APS_DRM_FIX_WAIT APS_DRM_DEFER_INIT APS_DRM_ASYNC_SUBMIT APS_DRM_COHERENT"
fi
if [[ ${APS_CL_REJECT_BINARY:-0} == 1 && ${APS_CL_TRACE:-0} != 1 ]]; then
    echo 'OpenCL binary fault injection requires APS_CL_TRACE=1' >&2; exit 2
fi
if [[ ${APS_CL_TRACE:-0} == 1 ]]; then
    [[ ( $1 == --process-raw || $1 == --process-raw-pair || $1 == --photo-worker ) && $4 =~ ^/data/local/omarchy-aps/[A-Za-z0-9._-]+$ ]] || {
        echo 'OpenCL tracing requires a named RAW diagnostic output' >&2; exit 2;
    }
    export APS_CL_DUMP_DIR="${4}.cltrace"
fi
if [[ ${APS_CDSP:-0} == 1 ]]; then
    [[ $(cat /sys/module/cdsp_fastrpc_dt/parameters/context) == 2 ]]
    [[ -c /dev/fastrpc-cdsp && -c /dev/fastrpc-cdsp-secure ]]
    [[ -r /opt/oneplus13-cdsp/dsp/cdsp/SHA256SUMS ]]
    (cd /opt/oneplus13-cdsp/dsp/cdsp && sha256sum --quiet -c SHA256SUMS)
    export ADSP_LIBRARY_PATH='/data/local/omarchy-aps/cdsp;/odm/lib/rfsa/adsp;/vendor/lib64/rfs/dsp'
    export ENTER_KEEP="$ENTER_KEEP ADSP_LIBRARY_PATH"
    # One complete init/uninit cycle; capture-context cancels its pending image
    # job before uninit. The observer also requires no remaining CDSP handles.
    if [[ $1 == --decision || $1 == --decision-mode || $1 == --capture-context || ( $1 == --process-raw || $1 == --process-raw-pair || $1 == --photo-worker ) ]]; then export APS_AWAIT_ODNN=1; fi
fi
# Adding ART's APEX libraries here loads a second Runtime and crashes NativeLoad.
export ENTER_LIBS=/system/lib64:/system_ext/lib64:/odm/lib64:/vendor/lib64
export ENTER_PRELOAD='/data/local/omarchy-aps/aps-art-shim.so /data/local/omarchy-aps/aps-worker-loader.so /data/local/omarchy-aps/aps-sdk-shim.so'
# Lab only: a probe preloaded into the worker (hooks on the stock
# libraries' PLT calls), from the lab's hrhook directory
if [[ ${APS_HR_HOOK:-0} != 0 ]]; then
    [[ $APS_HR_HOOK == 1 && -s $root/data/local/omarchy-aps/hrhook/hrhook.so ]] || exit 2
    ENTER_PRELOAD="$ENTER_PRELOAD /data/local/omarchy-aps/hrhook/hrhook.so"
fi
unset ENTER_CAPS ENTER_UID ENTER_GID
deadline=35s
if [[ ( $1 == --process-raw || $1 == --process-raw-pair || $1 == --photo-worker ) ]]; then deadline=70s; fi
if [[ $1 == --photo-worker ]]; then deadline=100s; fi
if [[ ${APS_SESSION_CONTROL:-0} == 1 ]]; then deadline=240s; fi
if [[ ${APS_PIPELINE:-0} == 1 ]]; then deadline=6h; fi	# the app's resident session
if [[ ${APS_DEBUG_STOP:-0} == 1 ]]; then
    [[ ( $1 == --process-raw || $1 == --process-raw-pair || $1 == --photo-worker ) && ${APS_CAPTURE_CORE:-0} != 1 ]] || exit 2
    deadline=180s
fi
export APS_RESULT_CHECK="$(cd -- "$(dirname -- "$0")" && pwd)/aps_result_check.py"
[[ -r $APS_RESULT_CHECK ]]
exec timeout --kill-after=5s "$deadline" nsenter -t "$pid" -m -p -r -w -- \
    unshare -m --propagation private bash -se -- "$@" <<'INNER'
set -o pipefail
mount --bind /var/lib/omarchy-stock/linkerconfig /run/cam-hal/linkerconfig
config=$(mktemp /tmp/aps-linker.XXXXXX)
props=
output=$(mktemp /tmp/aps-output.XXXXXX)
dsp_scratch=
raw_dump_mount=
cl_trace_mount=
qnn_trace_mount=
drm_scratch=
apex_mounts=()
cleanup() {
    if [[ -n $drm_scratch ]]; then
        umount /run/cam-hal/dev/dri || return
        rm -rf "$drm_scratch"
    fi
    if [[ -n $cl_trace_mount ]]; then umount "$cl_trace_mount" || return; fi
    if [[ -n $qnn_trace_mount ]]; then umount "$qnn_trace_mount" || return; fi
    if [[ -n $raw_dump_mount ]]; then umount "$raw_dump_mount" || return; fi
    if [[ -n $dsp_scratch ]]; then
        umount /run/cam-hal/vendor/dsp || return
        umount /run/cam-hal/dev/binderfs || return
        umount /run/cam-hal/dev/socket || return
        umount /run/cam-hal/dev || return
        umount /run/cam-hal/data/local/omarchy-aps/cdsp || return
        umount "$dsp_scratch/binderfs" || return
        umount "$dsp_scratch/socket" || return
        rm -rf "$dsp_scratch"
    fi
    if [[ -n $props ]]; then
        umount /run/cam-hal/properties || return
        rm -rf "$props"
    fi
    umount /run/cam-hal/linkerconfig/ld.config.txt 2>/dev/null || true
    for ((i=${#apex_mounts[@]}-1; i>=0; i--)); do umount "${apex_mounts[i]}" || return; done
    rm -f "$config"
    rm -f "$output"
}
trap cleanup EXIT
# The camera supervisor can recreate its namespace after a provider failure.
# Reestablish ART prerequisites in this private worker namespace each time;
# keep the camera lab's own Bionic runtime mount in place.
for source in /var/lib/omarchy-stock/apex/com.android.*; do
    [[ -d $source && ${source##*/} != com.android.runtime ]] || continue
    target=/run/cam-hal/apex/${source##*/}
    mkdir -p "$target"
    mount --bind "$source" "$target"
    apex_mounts+=("$target")
    mount -o remount,bind,ro "$target"
done
[[ -f /run/cam-hal/apex/com.android.art/lib64/libart.so ]] || {
    echo 'persistent stock ART APEX is missing' >&2; exit 1;
}
if [[ ${APS_CL_TRACE:-0} == 1 ]]; then
    [[ -s /run/cam-hal/data/local/omarchy-aps/cltrace/libCLorig.so ]]
    [[ -s /run/cam-hal/data/local/omarchy-aps/cltrace/libOpenCL.so ]]
    mkdir "/run/cam-hal$APS_CL_DUMP_DIR"
    printf 'trace=1\nreject_binary=%s\n' "${APS_CL_REJECT_BINARY:-0}" \
        > "/run/cam-hal$APS_CL_DUMP_DIR/diagnostic-mode.txt"
    cl_trace_mount=/run/cam-hal/vendor/lib64/libOpenCL.so
    mount --bind /run/cam-hal/data/local/omarchy-aps/cltrace/libOpenCL.so "$cl_trace_mount"
fi
if [[ ${APS_QNN_TRACE:-0} == 1 ]]; then
    [[ -s /run/cam-hal/data/local/omarchy-aps/qnnwrap/libQnnHtp.so && -s /run/cam-hal/data/local/omarchy-aps/qnnwrap/libQnnHtq.so ]]
    mkdir -p /run/cam-hal$APS_QNN_DUMP_DIR
    qnn_trace_mount=/run/cam-hal/odm/lib64/libQnnHtp.so
    mount --bind /run/cam-hal/data/local/omarchy-aps/qnnwrap/libQnnHtp.so "$qnn_trace_mount"
fi
if [[ ${APS_CDSP:-0} == 1 ]]; then
    dsp_scratch=$(mktemp -d /tmp/aps-cdsp.XXXXXX)
    mkdir "$dsp_scratch/upper" "$dsp_scratch/work" "$dsp_scratch/binderfs" "$dsp_scratch/socket"
    # Preserve the lab's Binder devices and sockets (a debugging tombstoned's)
    # across the private /dev overlay: a socket reached through overlayfs
    # refuses connections.
    mount --bind /run/cam-hal/dev/binderfs "$dsp_scratch/binderfs"
    mount --bind /run/cam-hal/dev/socket "$dsp_scratch/socket"
    mount -t overlay aps-cdsp-dev \
        -o "lowerdir=/run/cam-hal/dev,upperdir=$dsp_scratch/upper,workdir=$dsp_scratch/work" /run/cam-hal/dev
    mount --bind "$dsp_scratch/binderfs" /run/cam-hal/dev/binderfs
    mount --bind "$dsp_scratch/socket" /run/cam-hal/dev/socket
    names=(fastrpc-cdsp fastrpc-cdsp-secure)
    if [[ ${APS_CL_COHERENT_IMPORT:-0} == 1 ]]; then names+=(msm-coherent-import); fi
    for name in "${names[@]}"; do
        read -r major minor < <(stat -L -c '%t %T' "/dev/$name")
        mknod -m 0600 "/run/cam-hal/dev/$name" c "$((16#$major))" "$((16#$minor))"
    done
    mkdir -p /run/cam-hal/data/local/omarchy-aps/cdsp
    mount --bind /opt/oneplus13-cdsp/dsp/cdsp /run/cam-hal/data/local/omarchy-aps/cdsp
    mount -o remount,bind,ro /run/cam-hal/data/local/omarchy-aps/cdsp
    # The stock RPC loader searches a fixed /vendor/dsp path for the shell,
    # independently of ADSP_LIBRARY_PATH (which it uses for DSP libraries).
    mount --bind /opt/oneplus13-cdsp/dsp/cdsp /run/cam-hal/vendor/dsp
    mount -o remount,bind,ro /run/cam-hal/vendor/dsp
fi
if [[ ${APS_STOCK_DRM:-0} == 1 ]]; then
    drm_scratch=$(mktemp -d /tmp/aps-stock-drm.XXXXXX)
    chmod 0755 "$drm_scratch"
    cp -a /dev/dri/. "$drm_scratch/"
    ln -s renderD128 "$drm_scratch/renderD129"
    mkdir -p /run/cam-hal/dev/dri
    mount --bind "$drm_scratch" /run/cam-hal/dev/dri
fi
python3 /run/cam-hal/data/local/omarchy-aps/aps-linker-config.py \
    /var/lib/omarchy-stock/linkerconfig/ld.config.txt > "$config"
mount --bind "$config" /run/cam-hal/linkerconfig/ld.config.txt
props=$(mktemp -d /tmp/aps-props.XXXXXX)
cp -a /run/cam-hal/properties/. "$props/"
mount --bind "$props" /run/cam-hal/properties
# Android init synthesizes these public ABI lists from partition properties.
# The HAL lab does not run init; ART/app_process requires the public names.
for suffix in abilist abilist32 abilist64; do
    source=$props/ro.system.product.cpu.$suffix
    [[ -f $source ]] || { echo "missing stock ABI property: $source" >&2; exit 1; }
    cp "$source" "$props/ro.product.cpu.$suffix"
done
if [[ ${APS_DEBUG:-0} == 1 || ${APS_DECISION_TRACE:-0} == 1 ]]; then
    printf true > /run/cam-hal/properties/persist.sys.assert.panic
    printf true > /run/cam-hal/properties/persist.camera.assert.panic
fi
if [[ ${APS_DECISION_TRACE:-0} == 1 ]]; then
    # Stock decision-tree map logging, isolated to this worker's properties.
    # Algorithm override controls (isNeedDebugParam/debugParam.*) stay unset.
    printf 1 > /run/cam-hal/properties/persist.vendor.camera.debugPreviewDecisionMode
fi
if [[ ${APS_RAW_DUMP:-0} == 1 ]]; then
    [[ ( $1 == --process-raw || $1 == --process-raw-pair || $1 == --photo-worker ) && $4 =~ ^/data/local/omarchy-aps/[A-Za-z0-9._-]+$ ]] || {
        echo 'RAW dumps require a named diagnostic output under /data/local/omarchy-aps' >&2; exit 2;
    }
    # This mount is private to the diagnostic worker.
    # A fresh directory keeps intermediate images attributable to one run.
    mkdir "/run/cam-hal${4}.native-dump"
    target=/run/cam-hal/sdcard/Android/data/com.oplus.camera/files/spdebug
    mkdir -p "$target"
    mount --bind "/run/cam-hal${4}.native-dump" "$target"
    raw_dump_mount=$target
    # APS's stock setCaptureDumpAlgoValues API selects stages. Property-based
    # dump switches are disabled by this production firmware's own gate.
fi
launch=(/system/bin/app_process64 /system/bin org.omarchy.camera.ApsSdkProbe)
ulimit -c 0
if [[ ${APS_DEBUG_STOP:-0} == 1 ]]; then
    # Live debugger attach only. Do not create a process memory dump.
    ulimit -c 0
    launch=(/system/bin/sh -c 'echo "APS live debugger stop: pid=$$" >&2; kill -STOP $$; exec "$@"' sh "${launch[@]}")
fi
if [[ ${APS_CAPTURE_CORE:-0} == 1 ]]; then
    # Unique, private path; never export memory dumps as ordinary log artifacts.
    core_dir=$(mktemp -d /run/cam-hal/data/local/omarchy-aps/drm-core.XXXXXX)
    echo "Diagnostic core directory: $core_dir" >&2
    ulimit -c 1048576
    launch=(/system/bin/sh -c 'cd "$1" || exit; shift; echo 0x11 > /proc/self/coredump_filter; exec "$@"' \
        sh "${core_dir#/run/cam-hal}" "${launch[@]}")
fi
/opt/oneplus13-camera-stock/bin/enter-android /run/cam-hal "${launch[@]}" "$@" 2>&1 | tee "$output"
# app_process can exit zero before reaching Java (e.g. a missing ABI list).
grep -Fxq 'APS SDK diagnostic complete' "$output" || {
    echo 'ART exited without completing the diagnostic' >&2; exit 1;
}
# A late native destructor can fail after Java printed its completion marker.
if grep -Eq '(^|libc: )FORTIFY:|Fatal signal [0-9]+' "$output"; then
    echo 'Native runtime failed during the diagnostic or teardown' >&2
    exit 1
fi
if [[ ${APS_STOCK_DRM:-0} == 1 ]] &&
   grep -Eq 'GSLDRM unscoped wait|GSLDRM unexpected|GSLDRM ioctl .*errno=22|unsubmitted timestamp|IMPORT fatal:|Metadata device version mismatch|eglCreateImageKHR eglError:|Framebuffer not complete' "$output"; then
    echo 'Stock GPU diagnostic has unresolved synchronization or import errors' >&2
    exit 1
fi
if [[ ${APS_AIHD_SDSR:-0} == 1 ]]; then
    shots=1
    [[ ${APS_LIVE_PAIR:-0} == 0 ]] || shots=2
    if [[ ${APS_SESSION_CONTROL:-0} == 1 ]]; then
        shots=$(sed -n 's/^APS controlled session completed captures=//p' "$output")
        [[ $shots =~ ^[1-9][0-9]*$ || ( $shots == 0 && ${APS_PREWARM:-0} == 1 ) ]] || exit 1
    fi
    if [[ $shots == 0 ]]; then
        grep -Fxq 'APS prewarm closed without capture' "$output"
    else
        # one session across all zooms: only the shots the worker marked
        aihd=--aihd
        [[ ${APS_ANY_LENS:-0} == 1 ]] && aihd=--aihd-marked
        python3 "$APS_RESULT_CHECK" "$output" "$aihd" --shots "$shots"
    fi
fi
if [[ -n ${APS_AWAIT_ODNN:-} ]]; then
    grep -Fxq 'APS lifetime: CDSP descriptors closed=yes wait=0' "$output" || {
        echo 'APS exited without verifying resource cleanup' >&2; exit 1;
    }
fi
INNER
