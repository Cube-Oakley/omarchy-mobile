#!/bin/bash
# Experimental bounded YUV/RAW10/RAW16 collector; requires an idle camera lab. Never
# restarts the provider or takes its callback away from the production bridge.
set -euo pipefail
[[ $# == 5 || ( $# == 6 && ( $6 == --raw10 || $6 == --raw16 ) ) || ( $# == 7 && ( $6 == --stock-plan || $6 == --stock-sdk-session || $6 == --stock-sdk-tele-session || $6 == --stock-sdk-night-session || $6 == --stock-sdk-front-session || $6 == --stock-sdk-hires-session || $6 == --stock-sdk-plan || $6 == --stock-sdk-tele-plan || $6 == --stock-sdk-night-plan || $6 == --stock-sdk-config || $6 == --preview-zoom || $6 == --stock-preview-zoom || $6 == --stock-night-preview ) ) ]] || {
    echo "usage: $0 CAMERA_INDEX WIDTH HEIGHT COUNT NEW_DIRECTORY [--stock-sdk-session ZOOM|--stock-sdk-tele-session ZOOM|--stock-sdk-night-session ZOOM|--stock-sdk-front-session ZOOM|--stock-sdk-hires-session ZOOM|--raw10|--raw16|--stock-plan DECISION_TSV|--stock-sdk-plan DECISION_TSV|--stock-sdk-tele-plan DECISION_TSV|--stock-sdk-night-plan DECISION_TSV|--stock-sdk-config DECISION_TSV|--preview-zoom RATIO|--stock-preview-zoom RATIO|--stock-night-preview RATIO]" >&2; exit 2;
}
if [[ $# == 7 && $6 != --stock-sdk-session && $6 != --stock-sdk-tele-session && $6 != --stock-sdk-night-session && $6 != --stock-sdk-front-session && $6 != --stock-sdk-hires-session && $6 != --preview-zoom && $6 != --stock-preview-zoom && $6 != --stock-night-preview ]]; then [[ $7 == /data/local/omarchy-aps/* ]] || exit 2; fi
for arg in "${@:1:4}"; do [[ $arg =~ ^[0-9]+$ ]] || exit 2; done
[[ $5 == /data/local/omarchy-aps/* ]] || exit 2
root=/run/cam-hal
pid=$(cat /run/cam-hal-logs/lab.pid)
[[ $pid =~ ^[1-9][0-9]*$ ]] && kill -0 "$pid"
[[ -x $root/data/local/omarchy-aps/cam-aps-burst ]]
# Refuse to compete with an active Omarchy preview. HAL open also fails safely
# if another consumer acquires the camera between this check and our request.
if ss -xnp | grep -Fq '/omarchy/camera.sock'; then
    echo 'camera app has an active connection; close it before collecting frames' >&2
    exit 1
fi
export ENTER_LIBS=/odm/lib64:/vendor/lib64:/vendor/lib64/hw:/system/lib64:/system_ext/lib64
export ENTER_PRELOAD='/system/lib64/omarchy-android-shim.so /system/lib64/omarchy-android-cxx-shim.so'
unset ENTER_CAPS ENTER_KEEP ENTER_UID ENTER_GID
if [[ ${APS_REFRESH_DECISION:-0} != 0 ]]; then
    [[ $APS_REFRESH_DECISION == 1 && ${APS_KEEP_PREVIEW:-0} == 1 && $5 == *.raw ]] || exit 2
    export APS_REFRESH_DECISION ENTER_KEEP=APS_REFRESH_DECISION
fi
if [[ -n ${APS_KEEP_PREVIEW:-} ]]; then
    [[ $APS_KEEP_PREVIEW == 1 && $# == 7 &&
       ( $6 == --stock-sdk-session || $6 == --stock-sdk-tele-session || $6 == --stock-sdk-night-session || $6 == --stock-sdk-front-session || $6 == --stock-sdk-hires-session || $6 == --stock-sdk-plan || $6 == --stock-sdk-tele-plan || $6 == --stock-sdk-night-plan ) ]] || exit 2
    export APS_KEEP_PREVIEW ENTER_KEEP="${ENTER_KEEP:-} APS_KEEP_PREVIEW"
fi
# Lab switches: settings sent empty while unchanged, and the HAL's accept time
if [[ -n ${APS_TRANSITION_MODE:-} ]]; then
    [[ $APS_TRANSITION_MODE =~ ^[0-9]{1,3}$ ]] || exit 2
    export APS_TRANSITION_MODE ENTER_KEEP="${ENTER_KEEP:-} APS_TRANSITION_MODE"
fi
if [[ -n ${APS_ZOOM_ACTIVE:-} ]]; then
    [[ $APS_ZOOM_ACTIVE == 0 ]] || exit 2
    export APS_ZOOM_ACTIVE ENTER_KEEP="${ENTER_KEEP:-} APS_ZOOM_ACTIVE"
fi
for v in APS_SESSION_IZOOM APS_SESSION_IZOOM_SNAPSHOT; do
    [[ -n ${!v:-} ]] || continue
    [[ ${!v} =~ ^[0-9]$ ]] || exit 2
    export "$v" ENTER_KEEP="${ENTER_KEEP:-} $v"
done
if [[ -n ${APS_ENABLE_IZOOM:-} ]]; then
    [[ $APS_ENABLE_IZOOM =~ ^[0-9]$ ]] || exit 2
    export APS_ENABLE_IZOOM ENTER_KEEP="${ENTER_KEEP:-} APS_ENABLE_IZOOM"
fi
if [[ -n ${APS_LIVEPHOTO_TAG:-} ]]; then
    [[ $APS_LIVEPHOTO_TAG == 0 ]] || exit 2
    export APS_LIVEPHOTO_TAG ENTER_KEEP="${ENTER_KEEP:-} APS_LIVEPHOTO_TAG"
fi
if [[ -n ${APS_ZOOM_TARGET:-} ]]; then
    [[ $APS_ZOOM_TARGET == -1 ]] || exit 2
    export APS_ZOOM_TARGET ENTER_KEEP="${ENTER_KEEP:-} APS_ZOOM_TARGET"
fi
for v in APS_PREVIEW_DUMP APS_PREVIEW_DUMP_SKIP; do
    [[ -n ${!v:-} ]] || continue
    [[ ${!v} =~ ^[0-9]{1,3}$ ]] || exit 2
    export "$v" ENTER_KEEP="${ENTER_KEEP:-} $v"
done
if [[ -n ${APS_SAT_PREVIEW_MASK:-} ]]; then
    [[ $APS_SAT_PREVIEW_MASK =~ ^[1-9][0-9]?$ && $APS_SAT_PREVIEW_MASK -le 15 ]] || exit 2
    export APS_SAT_PREVIEW_MASK ENTER_KEEP="${ENTER_KEEP:-} APS_SAT_PREVIEW_MASK"
fi
if [[ -n ${APS_SAT_LUX:-} ]]; then
    [[ $APS_SAT_LUX =~ ^[0-9]{1,6}$ ]] || exit 2
    export APS_SAT_LUX ENTER_KEEP="${ENTER_KEEP:-} APS_SAT_LUX"
fi
for v in APS_REPEAT_SETTINGS APS_SUBMIT_TIMING APS_FENCE_TIMING APS_PREVIEW_WIDE; do
    [[ -z ${!v:-} ]] && continue
    [[ ${!v} == 1 ]] || exit 2
    export "$v" ENTER_KEEP="${ENTER_KEEP:-} $v"
done
if [[ -n ${APS_PREVIEW_FPS:-} ]]; then
    [[ $APS_PREVIEW_FPS =~ ^[0-9]+$ ]] || exit 2
    export APS_PREVIEW_FPS ENTER_KEEP="${ENTER_KEEP:-} APS_PREVIEW_FPS"
fi
if [[ -n ${APS_PREVIEW_SOCKET:-} ]]; then
    # The app's socket, in its account's sockets/ folder beside the job.
    raw=${5%.raw}
    [[ ${APS_KEEP_PREVIEW:-} == 1 && $5 == *.raw && $APS_PREVIEW_SOCKET == "${raw%/*}/sockets/${raw##*/}.preview.sock" ]] || exit 2
    export APS_PREVIEW_SOCKET ENTER_KEEP="${ENTER_KEEP:-} APS_PREVIEW_SOCKET"
fi
collector_timeout=40s
if [[ ${APS_VERIFY_SHARED_RAW:-0} != 0 ]]; then
    [[ $APS_VERIFY_SHARED_RAW == 1 && ${APS_SHARED_RAW:-0} == 1 ]] || exit 2
    export APS_VERIFY_SHARED_RAW ENTER_KEEP="${ENTER_KEEP:-} APS_VERIFY_SHARED_RAW"
fi
if [[ ${APS_SHARED_RAW:-0} != 0 ]]; then
    [[ $APS_SHARED_RAW == 1 && ${APS_PREWARM:-0} == 1 ]] || exit 2
    export APS_SHARED_RAW ENTER_KEEP="${ENTER_KEEP:-} APS_SHARED_RAW"
fi
if [[ ${APS_PREWARM:-0} != 0 ]]; then
    [[ $APS_PREWARM == 1 && ${APS_OVERLAP_INIT:-0} == 1 && ${APS_SESSION_CONTROL:-0} == 1 ]] || exit 2
    export APS_PREWARM ENTER_KEEP="${ENTER_KEEP:-} APS_PREWARM"
fi
if [[ ${APS_PIPELINE:-0} != 0 ]]; then
    [[ $APS_PIPELINE == 1 && ${APS_PREWARM:-0} == 1 && ${APS_SHARED_RAW:-0} == 1 ]] || exit 2
    export APS_PIPELINE ENTER_KEEP="${ENTER_KEEP:-} APS_PIPELINE"
fi
if [[ ${APS_FAST_SHUTTER:-0} != 0 ]]; then
    [[ $APS_FAST_SHUTTER == 1 && ${APS_PREWARM:-0} == 1 ]] || exit 2
    export APS_FAST_SHUTTER ENTER_KEEP="${ENTER_KEEP:-} APS_FAST_SHUTTER"
fi
if [[ -n ${APS_IDLE_DEPTH:-} ]]; then
    [[ $APS_IDLE_DEPTH =~ ^[4-8]$ ]] || exit 2
    export APS_IDLE_DEPTH ENTER_KEEP="${ENTER_KEEP:-} APS_IDLE_DEPTH"
fi
if [[ ${APS_FULLSIZE_RAW:-0} != 0 ]]; then
    [[ $APS_FULLSIZE_RAW == 1 ]] || exit 2
    export APS_FULLSIZE_RAW ENTER_KEEP="${ENTER_KEEP:-} APS_FULLSIZE_RAW"
fi
if [[ ${APS_ANY_LENS:-0} != 0 ]]; then
    [[ $APS_ANY_LENS == 1 ]] || exit 2
    # Only the back camera's Photo session spans lenses; Night and the front
    # camera keep sessions of their own.
    if [[ $6 == --stock-sdk-session ]]; then export APS_ANY_LENS ENTER_KEEP="${ENTER_KEEP:-} APS_ANY_LENS"
    else unset APS_ANY_LENS; fi
fi
if [[ -n ${APS_HDR_FUSION_TELE:-} ]]; then
    [[ $APS_HDR_FUSION_TELE == 0 || $APS_HDR_FUSION_TELE == 1 ]] || exit 2
    export APS_HDR_FUSION_TELE ENTER_KEEP="${ENTER_KEEP:-} APS_HDR_FUSION_TELE"
fi
if [[ -n ${APS_PREVIEW_SIZE:-} ]]; then
    [[ $APS_PREVIEW_SIZE =~ ^[1-9][0-9]{2,3}x[1-9][0-9]{2,3}$ ]] || exit 2
    export APS_PREVIEW_SIZE ENTER_KEEP="${ENTER_KEEP:-} APS_PREVIEW_SIZE"
fi
if [[ ${APS_OVERLAP_INIT:-0} != 0 ]]; then
    [[ $APS_OVERLAP_INIT == 1 && ${APS_REFRESH_DECISION:-0} == 1 && ${APS_KEEP_PREVIEW:-0} == 1 &&
       ( $6 == --stock-sdk-session || $6 == --stock-sdk-tele-session || $6 == --stock-sdk-night-session || $6 == --stock-sdk-front-session || $6 == --stock-sdk-hires-session ) ]] || exit 2
    export APS_OVERLAP_INIT ENTER_KEEP="${ENTER_KEEP:-} APS_OVERLAP_INIT"
fi
if [[ ${APS_SESSION_CONTROL:-0} != 0 ]]; then
    [[ $APS_SESSION_CONTROL == 1 && ${APS_HAL_PAIR:-0} == 0 && ${APS_REFRESH_DECISION:-0} == 1 &&
       ${APS_KEEP_PREVIEW:-0} == 1 && -z ${APS_FOCUS_POINT:-} &&
       ( $6 == --stock-sdk-session || $6 == --stock-sdk-tele-session || $6 == --stock-sdk-night-session || $6 == --stock-sdk-front-session || $6 == --stock-sdk-hires-session ) ]] || exit 2
    export APS_SESSION_CONTROL ENTER_KEEP="${ENTER_KEEP:-} APS_SESSION_CONTROL"
    collector_timeout=240s
    [[ ${APS_PIPELINE:-0} != 1 ]] || collector_timeout=6h	# the app's resident session
fi
if [[ ${APS_HAL_PAIR:-0} != 0 ]]; then
    [[ $APS_HAL_PAIR == 1 && ${APS_REFRESH_DECISION:-0} == 1 && ${APS_KEEP_PREVIEW:-0} == 1 &&
       ( $6 == --stock-sdk-session || $6 == --stock-sdk-tele-session || $6 == --stock-sdk-night-session || $6 == --stock-sdk-front-session || $6 == --stock-sdk-hires-session ) &&
       -z ${APS_FOCUS_POINT:-} && -z ${APS_PREVIEW_SOCKET:-} ]] || exit 2
    export APS_HAL_PAIR ENTER_KEEP="${ENTER_KEEP:-} APS_HAL_PAIR"
    collector_timeout=80s
fi
if [[ ${APS_LOCK_CAPTURE_AF:-0} != 0 ]]; then
    [[ $APS_LOCK_CAPTURE_AF == 1 && ( $6 == --stock-sdk-session || $6 == --stock-sdk-night-session || $6 == --stock-sdk-hires-session ) && -z ${APS_FOCUS_POINT:-} ]] || exit 2
    export APS_LOCK_CAPTURE_AF ENTER_KEEP="${ENTER_KEEP:-} APS_LOCK_CAPTURE_AF"
fi
if [[ -n ${APS_FOCUS_POINT:-} ]]; then
    [[ $APS_FOCUS_POINT =~ ^[0-9]+([.][0-9]+)?,[0-9]+([.][0-9]+)?$ ]] || exit 2
    export APS_FOCUS_POINT ENTER_KEEP="${ENTER_KEEP:-} APS_FOCUS_POINT"
fi
if [[ -n ${APS_CAPTURE_ROTATION:-} ]]; then
    [[ $APS_CAPTURE_ROTATION == 0 || $APS_CAPTURE_ROTATION == 90 || $APS_CAPTURE_ROTATION == 180 || $APS_CAPTURE_ROTATION == 270 ]] || exit 2
    export APS_CAPTURE_ROTATION ENTER_KEEP="${ENTER_KEEP:-} APS_CAPTURE_ROTATION"
fi
# The app's exposure compensation (steps) for the preview and captures
if [[ -n ${APS_EV:-} && $APS_EV != 0 ]]; then
    [[ $APS_EV =~ ^-?[0-9]+$ ]] && (( APS_EV >= -24 && APS_EV <= 24 )) || exit 2
    export APS_EV ENTER_KEEP="${ENTER_KEEP:-} APS_EV"
fi
exec timeout --kill-after=5s "$collector_timeout" nsenter -t "$pid" -m -p -r -w -- \
    /opt/oneplus13-camera-stock/bin/enter-android "$root" \
    /data/local/omarchy-aps/cam-aps-burst "$@"
