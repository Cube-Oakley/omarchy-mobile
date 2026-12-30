#!/bin/bash
# End-to-end private photo job from fresh metadata and a genuine stock plan.
# APS_SESSION_FIRST=1 removes the separate bootstrap preview session.
# Output is stock NV21/JPEG; native integration selects the isolated helpers.
set -euo pipefail
[[ $# -ge 2 && $# -le 7 ]] || {
    echo "usage: $0 ZOOM /data/local/omarchy-aps/NEW_JOB [--aihd] [--jpeg] [--night] [--front] [--rotation=0/90/180/270] [--focus=X,Y] [--ev=STEPS] [--hires]" >&2; exit 2;
}
zoom=$1 job=$2
shared_worker=${APS_SHARED_WORKER:-0}
[[ $shared_worker == 0 || $shared_worker == 1 ]] || exit 2
keep_preview=${APS_KEEP_PREVIEW:-0}
[[ $keep_preview == 0 || ( $keep_preview == 1 && $shared_worker == 1 ) ]] || exit 2
unset APS_KEEP_PREVIEW
preview_socket=${APS_PREVIEW_SOCKET:-}
unset APS_PREVIEW_SOCKET
refresh_decision=${APS_REFRESH_DECISION:-0}
[[ $refresh_decision == 0 || ( $refresh_decision == 1 && $shared_worker == 1 && $keep_preview == 1 ) ]] || exit 2
unset APS_REFRESH_DECISION
session_first=${APS_SESSION_FIRST:-0}
[[ $session_first == 0 || ( $session_first == 1 && $refresh_decision == 1 ) ]] || exit 2
unset APS_SESSION_FIRST
overlap_init=${APS_OVERLAP_INIT:-0}
[[ $overlap_init == 0 || ( $overlap_init == 1 && $session_first == 1 ) ]] || exit 2
unset APS_OVERLAP_INIT
live_pair=${APS_LIVE_PAIR:-0}
[[ $live_pair == 0 || ( $live_pair == 1 && $session_first == 1 && -z $preview_socket ) ]] || exit 2
unset APS_LIVE_PAIR
hal_pair=${APS_HAL_PAIR:-0}
[[ $hal_pair == 0 || ( $hal_pair == 1 && $live_pair == 1 ) ]] || exit 2
unset APS_HAL_PAIR
early_result=${APS_EARLY_RESULT:-0}
[[ $early_result == 0 || ( $early_result == 1 && $session_first == 1 && $live_pair == 0 ) ]] || exit 2
unset APS_EARLY_RESULT
session_control=${APS_SESSION_CONTROL:-0}
[[ $session_control == 0 || ( $session_control == 1 && $session_first == 1 && $live_pair == 0 && $hal_pair == 0 && $early_result == 0 ) ]] || exit 2
unset APS_SESSION_CONTROL
prewarm=${APS_PREWARM:-0}
[[ $prewarm == 0 || ( $prewarm == 1 && $session_control == 1 && $overlap_init == 1 ) ]] || exit 2
unset APS_PREWARM
shared_raw=${APS_SHARED_RAW:-0}
[[ $shared_raw == 0 || ( $shared_raw == 1 && $prewarm == 1 ) ]] || exit 2
unset APS_SHARED_RAW
verify_shared_raw=${APS_VERIFY_SHARED_RAW:-0}
[[ $verify_shared_raw == 0 || ( $verify_shared_raw == 1 && $shared_raw == 1 ) ]] || exit 2
unset APS_VERIFY_SHARED_RAW
raw_ready_marker=live-preview-ready
if [[ $shared_raw == 1 ]]; then raw_ready_marker=inputs-ready; fi
session_count=1
if [[ $shared_worker == 1 ]]; then
    # Conservative lab floor: keeping all stock algorithms resident alongside
    # the current oversized HAL capture pools exhausted RAM with old dumps in
    # tmpfs. Production needs a measured, bounded buffer/model memory budget.
    python3 - <<'PY'
from pathlib import Path
import os
available = next(int(line.split()[1]) * 1024 for line in Path('/proc/meminfo').read_text().splitlines()
                 if line.startswith('MemAvailable:'))
# The app's session (APS_PIPELINE) keeps no diagnostic RAW dumps: a working floor.
floor = 3 if os.environ.get('APS_PIPELINE') == '1' else 8
if available < floor * 1024**3:
    raise SystemExit(f'shared APS worker needs at least {floor} GiB available RAM; archive old diagnostic buffers first')
PY
fi
[[ $zoom =~ ^[0-9]+([.][0-9]+)?$ && $job =~ ^/data/local/omarchy-aps/[A-Za-z0-9_-]+$ ]] || exit 2
# The app's socket, in its account's sockets/ folder beside the job.
[[ -z $preview_socket || ( $keep_preview == 1 && $preview_socket == "${job%/*}/sockets/${job##*/}.preview.sock" ) ]] || exit 2
aihd=0 jpeg=0 rotation=0 rotation_set=0 mode=common focus= front=0 ev=0 hires=0
for option in "${@:3}"; do
    case $option in
        --aihd) [[ $aihd == 0 ]]; aihd=1 ;;
        --jpeg) [[ $jpeg == 0 ]]; jpeg=1 ;;
        --night) [[ $mode == common ]]; mode=night ;;
        --front) [[ $front == 0 ]]; front=1 ;;
        --hires) [[ $hires == 0 ]]; hires=1 ;;
        --focus=*) [[ -z $focus ]]; focus=${option#*=}
            [[ $focus =~ ^[0-9]+([.][0-9]+)?,[0-9]+([.][0-9]+)?$ && $zoom =~ ^1([.]0+)?$ ]] || exit 2 ;;
        --ev=*) ev=${option#*=}
            [[ $ev =~ ^-?[0-9]+$ ]] && (( ev >= -24 && ev <= 24 )) || exit 2 ;;
        --rotation=0|--rotation=90|--rotation=180|--rotation=270)
            [[ $rotation_set == 0 ]]; rotation=${option#*=}; rotation_set=1 ;;
        *) exit 2 ;;
    esac
done
[[ $session_control == 0 || $jpeg == 1 ]] || exit 2
# The front camera (HAL camera 1, stock's front_main): Photo at 1x, fixed
# focus, in a session; captured at the sensor's binned 3280x2464.
camera_index=0 capture_width=4096 capture_height=3072
if [[ $front == 1 ]]; then
    [[ $mode == common && $aihd == 0 && -z $focus && $session_first == 1 && $zoom =~ ^1([.]0+)?$ ]] || {
        echo 'front camera: Photo at 1x in a session only' >&2; exit 2;
    }
    camera_index=1 capture_width=3280 capture_height=2464
fi
# Stock's Hi-Res (HighPixelMode): the main lens as HAL camera 2, Photo at
# 1x in a session; binned RAW16 at 4096x3072, and its bright-light shots
# read the sensor out at 8192x6144 (the full-size stream), APS in its
# aiHighPixel capture mode making every photo 8192x6144.
worker_mode=$mode
if [[ $hires == 1 ]]; then
    [[ $mode == common && $front == 0 && $aihd == 0 && -z $focus && $session_first == 1 && $zoom =~ ^1([.]0+)?$ ]] || {
        echo 'Hi-Res: the back camera'"'"'s Photo at 1x in a session only' >&2; exit 2;
    }
    camera_index=2 worker_mode=aiHighPixel
    unset APS_ANY_LENS	# a camera of its own, no lens switching
fi
af_lock=${APS_LOCK_CAPTURE_AF:-}
if [[ -z $af_lock ]]; then
    af_lock=0
    # The default CAF choice must be held during stock RAW precollection
    # (the main sensor's band, 1-3x; live zoom stays in it). Explicit touch
    # focus already performs its own checked lock.
    # One session across all zooms (APS_ANY_LENS) holds it on every lens.
    if [[ $session_first == 1 && -z $focus && $front == 0 && $mode == common && ${APS_ANY_LENS:-0} == 1 ]]; then af_lock=1
    elif [[ $session_first == 1 && -z $focus && $front == 0 ]] && awk -v z="$zoom" 'BEGIN {exit !(z >= 1 && z < 3)}'; then af_lock=1; fi
fi
[[ $af_lock == 0 || ( $af_lock == 1 && $session_first == 1 && -z $focus && $front == 0 ) ]] || exit 2
[[ $af_lock == 0 || ${APS_ANY_LENS:-0} == 1 ]] || awk -v z="$zoom" 'BEGIN {exit !(z >= 1 && z < 3)}' || exit 2
unset APS_LOCK_CAPTURE_AF
[[ ( $hal_pair == 0 && $session_control == 0 ) || -z $focus ]] || exit 2
if [[ $mode == night ]]; then
    [[ $zoom =~ ^1([.]0+)?$ && $aihd == 0 ]] || {
        echo 'night capture currently supports inspected 1x plans only' >&2; exit 2;
    }
fi
# One session across all zooms (APS_ANY_LENS): AI-HD is allowed, the worker
# turns it on for the shots that take it (the telephoto's Hybrid RAW at
# 60-120x) and marks them for the result checks (2).
aihd_check=$aihd
if [[ ${APS_ANY_LENS:-0} == 1 && $session_first == 1 && $front == 0 && $mode == common ]]; then
    [[ $aihd == 0 ]] || exit 2
    aihd=1 aihd_check=2
fi
[[ $rotation == 0 || $jpeg == 1 ]] || { echo 'rotation requires JPEG output' >&2; exit 2; }
jpeg_zone=${APS_JPEG_TZ:-}
if [[ -n $jpeg_zone ]]; then
    [[ $jpeg == 1 && $jpeg_zone =~ ^[A-Za-z0-9_+-]+(/[A-Za-z0-9_+-]+)*$ ]] || exit 2
fi
here=$(cd -- "$(dirname -- "$0")" && pwd)
root=/run/cam-hal
for helper in aps-burst-lab.sh aps-sdk-probe-lab.sh aps-gpu-allocator-lab.sh aps_result_check.py aps-session-control.py; do
    [[ -r $here/$helper ]] || { echo "missing helper: $helper" >&2; exit 1; }
done
# One job's APS worker and GPU allocator at a time (the allocator's service
# name is fixed; two workers' models would share the CDSP). A camera or mode
# switch starts the next job beside the last one's close: its collector
# waits for the last stock session to have closed (cam-hal.h's
# StockSession), and the lock is taken just before the allocator starts, so
# its worker waits for the last job to be gone.
exec 9>/run/omarchy-aps-photo.lock
job_locked=false
take_job_lock() {
    $job_locked && return 0
    flock -w 20 9 || { echo 'another APS photo job is still active' >&2; return 1; }
    job_locked=true
}
# Only the app's sessions start their collector before it.
[[ $session_first == 1 ]] || take_job_lock
[[ ! -e $root$job && ! -e $root$job.preview && ! -e $root$job.decisions &&
   ! -e $root$job.raw && ! -e $root$job.processed && ! -e $root$job.processed.cltrace ]]
[[ ! -e $root$job.raw.ready && ! -e $root$job.raw.abort ]]
if [[ $live_pair == 1 ]]; then
    [[ ! -e $root$job.next.raw && ! -e $root$job.next.processed && ! -e $root$job.next.raw.ready && ! -e $root$job.next.raw.abort ]]
fi
umask 077
mkdir "$root$job"
printf 'version=1\nzoom=%s\naihd=%s\njpeg=%s\nrotation=%s\n' "$zoom" "$aihd" "$jpeg" "$rotation" > "$root$job/request"
printf 'timezone=%s\n' "${jpeg_zone:-UTC}" >> "$root$job/request"
printf 'mode=%s\n' "$mode" >> "$root$job/request"
printf 'front=%s\n' "$front" >> "$root$job/request"
printf 'hires=%s\n' "$hires" >> "$root$job/request"
printf 'focus=%s\n' "$focus" >> "$root$job/request"
printf 'ev=%s\n' "$ev" >> "$root$job/request"
printf 'shared_worker=%s\n' "$shared_worker" >> "$root$job/request"
printf 'keep_preview=%s\n' "$keep_preview" >> "$root$job/request"
printf 'refresh_decision=%s\n' "$refresh_decision" >> "$root$job/request"
printf 'session_first=%s\n' "$session_first" >> "$root$job/request"
printf 'live_pair=%s\n' "$live_pair" >> "$root$job/request"
printf 'automatic_focus_lock=%s\n' "$af_lock" >> "$root$job/request"
printf 'hal_pair=%s\n' "$hal_pair" >> "$root$job/request"
printf 'early_result=%s\n' "$early_result" >> "$root$job/request"
printf 'session_control=%s\n' "$session_control" >> "$root$job/request"
printf 'prewarm=%s\n' "$prewarm" >> "$root$job/request"
printf 'shared_raw=%s\nverify_shared_raw=%s\n' "$shared_raw" "$verify_shared_raw" >> "$root$job/request"
allocator= worker= collector= stage=setup
collector_raw=$job.raw
stop_collector() {
    if [[ -n $collector && -d $root$collector_raw && ! -e $root$collector_raw/stop-preview ]]; then
        (set -C; printf 'version=1\n' > "$root$collector_raw/stop-preview.tmp") &&
            mv -T "$root$collector_raw/stop-preview.tmp" "$root$collector_raw/stop-preview"
    fi
}
# The worker and the allocator run in a cgroup of their own under the job's
# (the supervisor's), so that they can end as soon as the worker's run is
# over, the job lock with them: the next job's worker (a camera or mode
# switch) then starts while this job's camera still closes. Outside the
# supervisor (lab runs) they end with the job, as before.
wcg=
worker_cgroup() {
    [[ -z $wcg ]] || return 0
    local own
    own=$(sed -n 's/^0:://p' /proc/self/cgroup)
    [[ $own == /omarchy-aps-app_photo_* && -d /sys/fs/cgroup$own ]] || return 0
    wcg=/sys/fs/cgroup$own/worker
    mkdir "$wcg"
}
# In the background (end_worker &): once the worker's run is over (it logs
# run-return: APS destroyed, every photo out, the checks still to pass;
# ODNN's unload thread would wait three more seconds), the worker and
# allocator end, the CDSP driver reclaiming the killed worker's contexts,
# and the job lock goes.
end_worker() {
    local deadline=$((SECONDS + 60))
    until grep -q $'^APS_TIMING\trun-return' "$root$job/process.log"; do
        kill -0 "$worker" 2>/dev/null && (( SECONDS < deadline )) || return 1
        sleep 0.02
    done
    [[ -n $wcg ]] || return 0
    # The allocator's own cleanup (its bind mount) first
    if [[ -n $allocator ]]; then kill -TERM -- "-$allocator" 2>/dev/null || true; fi
    for attempt in {1..50}; do
        [[ -n $allocator ]] && kill -0 "$allocator" 2>/dev/null || break
        sleep 0.02
    done
    echo 1 > "$wcg/cgroup.kill"
    for attempt in {1..400}; do
        grep -qx 'populated 0' "$wcg/cgroup.events" && break
        sleep 0.02
    done
    grep -qx 'populated 0' "$wcg/cgroup.events" || return 1
    rmdir "$wcg"
    flock -u 9
}
# After end_worker: the worker's and allocator's processes reaped
reap_worker() {
    wait "$1"
    if [[ -n $wcg ]]; then
        if [[ -n $worker ]]; then wait "$worker" 2>/dev/null || true; fi
        if [[ -n $allocator ]]; then wait "$allocator" 2>/dev/null || true; fi
        allocator=
    fi
    worker=
}
cleanup() {
    status=$?
    trap - EXIT
    stop_collector || true
    # A controlled session's collector idles in its newest shot's directory,
    # which only a completed session names (session-count): stop it there too.
    if [[ ${session_control:-0} == 1 && -n $collector ]]; then
        for dir in "$root$job".shot-*.raw; do
            [[ -d $dir && ! -e $dir/stop-preview ]] || continue
            { (set -C; printf 'version=1\n' > "$dir/stop-preview.tmp") &&
                mv -T "$dir/stop-preview.tmp" "$dir/stop-preview"; } 2>/dev/null || true
        done
    fi
    if [[ -n $worker ]]; then
        # Let an initialized worker run its verified teardown on a failed RAW
        # acquisition. The outer supervisor still owns bounded cancellation.
        (set -C; printf 'version=1\n' > "$root$job.raw.abort") 2>/dev/null || true
        if [[ $live_pair == 1 ]]; then
            (set -C; printf 'version=1\n' > "$root$job.next.raw.abort") 2>/dev/null || true
        fi
        wait "$worker" 2>/dev/null || true
    fi
    if [[ -n $collector ]]; then wait "$collector" 2>/dev/null || true; fi
    if [[ -n $allocator ]]; then
        kill -TERM -- "-$allocator" 2>/dev/null || true
        wait "$allocator" 2>/dev/null || true
    fi
    if [[ $status != 0 ]]; then
        printf 'stage=%s\nstatus=%s\n' "$stage" "$status" > "$root$job/failed"
        echo "APS photo job failed at $stage; private evidence: $job" >&2
    fi
    exit "$status"
}
trap cleanup EXIT
run_stage() {
    stage=$1; shift
    printf 'APS photo stage: %s\n' "$stage"
    printf '%s\tstart\t%s\n' "$stage" "$EPOCHREALTIME" >> "$root$job/timing.tsv"
    if "$@" > "$root$job/$stage.log" 2>&1; then
        printf '%s\tcomplete\t%s\n' "$stage" "$EPOCHREALTIME" >> "$root$job/timing.tsv"
    else
        return $?
    fi
}
start_allocator() {
    stage=allocator
    take_job_lock
    : > "$root$job/allocator.log"
    worker_cgroup
    setsid bash -c '[[ -z $1 ]] || echo $$ > "$1/cgroup.procs"; shift; exec "$@"' _ "$wcg" \
        env APS_SESSION_CONTROL="$session_control" bash "$here/aps-gpu-allocator-lab.sh" > "$root$job/allocator.log" 2>&1 &
    allocator=$!
    local ready=false
    for attempt in {1..50}; do
        kill -0 "$allocator"
        if grep -Fq 'APS allocator diagnostic: registering android.hardware.graphics.allocator.IAllocator/omarchy_drm_probe' "$root$job/allocator.log"; then
            ready=true; break
        fi
        sleep 0.1
    done
    $ready || { echo 'auxiliary allocator did not register' >&2; return 1; }
}
# This job owns its settings; inherited fault-injection/trace options must not
# accidentally alter capture selection or disable synchronization.
unset APS_RPC_MAP_TRACE APS_GPU_ALLOCATOR APS_AIHD_SDSR APS_RAW_DUMP APS_DEBUG_STOP \
      APS_DECISION_TRACE APS_CL_TRACE APS_CL_SYNC_IMPORT APS_STOCK_DRM \
      APS_CL_REJECT_BINARY APS_AWAIT_ODNN APS_JPEG_OUTPUT APS_CAPTURE_ROTATION APS_JPEG_TZ APS_FOCUS_POINT APS_EV
export APS_CAPTURE_CORE=0 APS_CDSP=1 APS_DEBUG=1 OMARCHY_LOG_PRIORITY=3
ulimit -c 0
pid=$(cat /run/cam-hal-logs/lab.pid)
[[ $pid =~ ^[1-9][0-9]*$ ]] && kill -0 "$pid"
export ENTER_LIBS=/odm/lib64:/vendor/lib64:/vendor/lib64/hw:/system/lib64:/system_ext/lib64
export ENTER_PRELOAD='/system/lib64/omarchy-android-shim.so /system/lib64/omarchy-android-cxx-shim.so'
unset ENTER_CAPS ENTER_KEEP ENTER_UID ENTER_GID
run_stage characteristics timeout --kill-after=5s 15s nsenter -t "$pid" -m -p -r -w -- \
    /opt/oneplus13-camera-stock/bin/enter-android "$root" \
    /data/local/omarchy-aps/cam-aps-snapshot "$camera_index" "$job/camera"
preview_option=--stock-preview-zoom
decision_drm=0
if [[ $mode == night ]]; then preview_option=--stock-night-preview; decision_drm=1; fi
start_collector() {
    collector_raw=${4:-$job.raw}
    stage=raw
    [[ $collector_raw == "$job.raw" ]] || stage=next-raw
    printf '%s\tstart\t%s\n' "$stage" "$EPOCHREALTIME" >> "$root$job/timing.tsv"
    env APS_VERIFY_SHARED_RAW="$verify_shared_raw" APS_SHARED_RAW="$shared_raw" APS_PREWARM="$prewarm" APS_OVERLAP_INIT="$overlap_init" APS_SESSION_CONTROL="$session_control" APS_HAL_PAIR="$hal_pair" APS_LOCK_CAPTURE_AF="$af_lock" APS_REFRESH_DECISION="$refresh_decision" APS_KEEP_PREVIEW=1 APS_PREVIEW_SOCKET="$preview_socket" APS_CAPTURE_ROTATION="$rotation" APS_FOCUS_POINT="$focus" APS_EV="$ev" \
        bash "$here/aps-burst-lab.sh" "$camera_index" "$capture_width" "$capture_height" "$1" "$collector_raw" "$2" "$3" > "$root$job/$stage.log" 2>&1 &
    collector=$!
}
start_worker() {
    stage=decision
    printf 'decision\tstart\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
    worker_cgroup
    setsid bash -c '[[ -z $1 ]] || echo $$ > "$1/cgroup.procs"; shift; exec "$@"' _ "$wcg" \
        env APS_VERIFY_SHARED_RAW="$verify_shared_raw" APS_SHARED_RAW="$shared_raw" APS_PREWARM="$prewarm" APS_OVERLAP_INIT="$overlap_init" APS_SESSION_CONTROL="$session_control" APS_EARLY_RESULT="$early_result" APS_LIVE_PAIR="$live_pair" APS_SESSION_FIRST="$session_first" APS_REFRESH_DECISION="$refresh_decision" APS_GPU_ALLOCATOR=1 APS_AIHD_SDSR="$aihd" APS_JPEG_OUTPUT="$jpeg" APS_JPEG_TZ="$jpeg_zone" APS_CL_TRACE=1 \
        APS_CL_SYNC_IMPORT=1 APS_STOCK_DRM=1 bash "$here/aps-sdk-probe-lab.sh" \
        --photo-worker "$job/camera" "$1" "$job.processed" "$job.raw" "$worker_mode" > "$root$job/process.log" 2>&1 &
    worker=$!
}
preview_directory=$job.preview
if [[ $session_first == 1 ]]; then
    session_option=--stock-sdk-session
    if [[ $front == 1 ]]; then session_option=--stock-sdk-front-session
    elif [[ $hires == 1 ]]; then session_option=--stock-sdk-hires-session
    elif [[ $mode == night ]]; then session_option=--stock-sdk-night-session
    # APS_ANY_LENS=1: one rear session for every zoom, as stock's (the
    # collector takes each shot's lens from its decision).
    elif [[ ${APS_ANY_LENS:-0} != 1 ]] && awk -v zoom="$zoom" 'BEGIN {exit !(zoom >= 3)}'; then
        session_option=--stock-sdk-tele-session
    fi
    start_collector 8 "$session_option" "$zoom"
    preview_name=decision-preview
    [[ $overlap_init == 0 ]] || preview_name=initialization
    # The worker's ART start overlaps the HAL's open: it waits for the
    # collector's configuration itself.
    if [[ $shared_worker == 1 && $overlap_init == 1 ]]; then
        start_allocator
        start_worker "$job.raw/$preview_name"
    fi
    preview_ready=false
    for attempt in {1..400}; do
        if [[ -f $root$job.raw/$preview_name-ready ]]; then preview_ready=true; break; fi
        kill -0 "$collector" || { wait "$collector"; echo 'collector exited before initial preview handoff' >&2; exit 1; }
        sleep 0.05
    done
    $preview_ready || { echo 'initial preview handoff timed out' >&2; exit 1; }
    cmp <(printf 'version=1\n') "$root$job.raw/$preview_name-ready"
    preview_directory=$job.raw/$preview_name
else
    run_stage preview env APS_FOCUS_POINT="$focus" bash "$here/aps-burst-lab.sh" 0 640 480 8 "$job.preview" "$preview_option" "$zoom"
fi
decision_directory=$job.decisions
if [[ $shared_worker == 1 ]]; then
    if [[ -z $worker ]]; then
        start_allocator
        start_worker "$preview_directory"
    fi
    decision_directory=$job.processed
    if [[ $prewarm == 1 ]]; then
        stage=prewarm
        python3 "$here/aps-session-control.py" "$job" "$worker" "$collector" --mode "$mode" --aihd "$aihd_check" --prewarm-start
        if [[ -f $root$job/session-count ]]; then
            [[ $(cat "$root$job/session-count") == 0 ]]
            # The worker's teardown beside the camera's close, the camera
            # back to the app as soon as it is closed.
            end_worker & ender=$!
            wait "$collector"; collector=
            (set -C; printf 'version=1\n' > "$root$job/camera-released.tmp")
            mv -T "$root$job/camera-released.tmp" "$root$job/camera-released"
            reap_worker "$ender"
            grep -Fxq 'APS prewarm closed without capture' "$root$job/process.log"
            grep -Fxq 'APS controlled session completed captures=0' "$root$job/process.log"
            [[ ! -e $root$job.raw/complete && ! -e $root$job.processed/output-1.jpg &&
               -s $root$job.raw/startup/live-preview-complete ]]
            printf 'format=SESSION\ncaptures=0\n' > "$root$job/complete"
            exit 0
        fi
        stage=decision
    fi
    decision_ready=false
    for attempt in {1..400}; do
        if [[ -f $root$job.processed/decision-ready ]]; then decision_ready=true; break; fi
        kill -0 "$worker" || { wait "$worker"; echo 'worker exited before decision handoff' >&2; exit 1; }
        sleep 0.05
    done
    $decision_ready || { echo 'worker decision handoff timed out' >&2; exit 1; }
    cmp <(printf 'version=1\n') "$root$job.processed/decision-ready"
    printf 'decision\tcomplete\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
else
    run_stage decision env APS_STOCK_DRM="$decision_drm" bash "$here/aps-sdk-probe-lab.sh" --decision-mode \
        "$job/camera" "$job.preview" "$job.decisions" "$mode" rear_sat
fi
[[ $session_first == 0 ]] || decision_directory=$job.processed/live-decision
stage=select
python3 - "$root" "$decision_directory" "$zoom" "$aihd_check" "$worker_mode" "$front" "$hires" <<'PY' > "$root$job/selected"
from pathlib import Path
import math, os, re, sys
root, decisions, zoom, aihd, mode, front, hires = sys.argv[1:]
directory = Path(root + decisions)
files = [(int(m[1]), p) for p in directory.iterdir()
         if (m := re.fullmatch(r'decision-([0-9]+)\.tsv', p.name))]
assert files, 'no stock decision'
number, path = max(files)
def pairs(path):
    assert path.stat().st_size <= 65536
    rows = [line.split('\t') for line in path.read_text().splitlines()]
    assert all(len(row) == 2 and row[0] for row in rows)
    result = dict(rows)
    assert len(result) == len(rows)
    return result
d = pairs(path)
r = pairs(directory / f'decision-request-{number}.tsv')
requested = float(zoom)
assert math.isfinite(requested) and 0.6 <= requested <= 120
# A session across lenses (APS_ANY_LENS) may have zoomed before its first
# shot: the decision's own request then holds the zoom.
if os.environ.get('APS_ANY_LENS') == '1' and front != '1' and mode == 'common':
    requested = float(r['zoom_ratio'])
    assert math.isfinite(requested) and 0.6 <= requested <= 120
assert abs(float(r['zoom_ratio']) - requested) < 0.001
# The rear's SAT decisions also carry the ahead-zoom target (not the single
# cameras: the front, Hi-Res's camera 2).
assert front == '1' or hires == '1' or abs(float(r['zoom_ratio_target']) - requested) < 0.001
assert d['previewdecision_capture_mode'] == mode and r['capture_mode'] == mode
physical = d['previewdecision_physical_camera_id']
assert physical in (('1',) if front == '1' else ('0', '2', '3')), 'unimplemented physical-camera capture plan'
frames = int(d['previewdecision_multiframecnt'])
assert 1 <= frames <= 8
if aihd == '1':
    assert physical == '3' and d['previewdecision_feature_type'] == '63' and requested >= 60, 'stock decision does not select inspected AI-HD input'
if mode == 'night':
    assert requested == 1 and physical == '0' and d['previewdecision_request_format'] == '32'
    # Five bracketed DOL frames in dim light; four unbracketed (EV 0) DOL
    # frames, the Photo HDR structure, when the room is brighter.
    dol = d['previewdecision_feature_type'] == '50' and (
        (frames == 5 and d['previewdecision_bracket_mode'] == '25') or
        (frames == 4 and d['previewdecision_bracket_mode'] == '0'))
    burst = frames == 8 and d['previewdecision_feature_type'] == '48' and d['previewdecision_bracket_mode'] == '28'
    assert dol or burst, 'unimplemented night plan; preserved genuine decision'
    assert d['previewdecision_night_total_exptime'] == '0', 'unimplemented night exposure control'
print(str(path)[len(root):])
print(frames)
print('--stock-sdk-night-plan' if mode == 'night' else '--stock-sdk-tele-plan' if physical == '3' else '--stock-sdk-plan')
PY
mapfile -t selected < "$root$job/selected"
[[ ${#selected[@]} == 3 ]]
if [[ $keep_preview == 1 ]]; then
    if [[ $session_first == 0 ]]; then
        start_collector "${selected[1]}" "${selected[2]}" "${selected[0]}"
    fi
    live_ready=false
    for attempt in {1..400}; do
        if [[ -s $root$job.raw/complete && -f $root$job.raw/$raw_ready_marker ]]; then live_ready=true; break; fi
        kill -0 "$collector" || { wait "$collector"; echo 'collector exited before live preview handoff' >&2; exit 1; }
        sleep 0.05
    done
    $live_ready || { echo 'live preview handoff timed out' >&2; exit 1; }
    [[ ! -L $root$job.raw/$raw_ready_marker ]]
    cmp <(printf 'version=1\n') "$root$job.raw/$raw_ready_marker"
    printf 'raw\tcomplete\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
else
    run_stage raw env APS_CAPTURE_ROTATION="$rotation" APS_FOCUS_POINT="$focus" bash "$here/aps-burst-lab.sh" 0 4096 3072 "${selected[1]}" \
        "$job.raw" "${selected[2]}" "${selected[0]}"
fi
[[ -s $root$job.raw/request-decision-fields.tsv ]]
if [[ -n $focus && $session_first == 0 ]]; then
    [[ -s $root$job.preview/focus-result.metadata && -s $root$job.raw/focus-result.metadata ]]
    cmp "$root$job.preview/focus-request.tsv" "$root$job.raw/focus-request.tsv"
fi
if [[ $shared_worker == 1 ]]; then
    stage=process
    printf 'process\tstart\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
    (set -C; printf 'version=1\n' > "$root$job.raw.ready.tmp")
    mv -T "$root$job.raw.ready.tmp" "$root$job.raw.ready"
    if [[ $live_pair == 1 ]]; then
        first_ready=false
        for attempt in {1..600}; do
            if [[ -f $root$job.processed/capture-ready ]]; then first_ready=true; break; fi
            kill -0 "$worker" || { wait "$worker"; echo 'worker exited before first live result' >&2; exit 1; }
            sleep 0.05
        done
        $first_ready || { echo 'first live result timed out' >&2; exit 1; }
        cmp <(printf 'version=1\n') "$root$job.processed/capture-ready"
        printf 'first-result\tready\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
        if [[ $hal_pair == 1 ]]; then
            # Refuse recycling until every checked first-shot wrapper was released.
            python3 - "$root$job.processed/input-wrapper-refs.tsv" <<'PYREF'
import csv,sys
with open(sys.argv[1]) as f: rows=list(csv.DictReader(f,delimiter='\t'))
assert rows and all(r['added']=='0' and r['stock_refs_after']=='0' and r['closed']=='1' for r in rows)
PYREF
            (set -C; printf 'version=1\n' > "$root$job.raw/continue-session")
            stop_collector
            collector_raw=$job.next.raw
            printf 'next-raw\tstart\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
        else
            stop_collector
            wait "$collector"
            collector=
            [[ -s $root$job.raw/live-preview-complete ]]
            start_collector 8 "$session_option" "$zoom" "$job.next.raw"
        fi
        next_ready=false
        for attempt in {1..600}; do
            if [[ -s $root$job.next.raw/complete && -f $root$job.next.raw/live-preview-ready ]]; then next_ready=true; break; fi
            kill -0 "$collector" || { wait "$collector"; echo 'follow-up collector exited before RAW handoff' >&2; exit 1; }
            kill -0 "$worker" || { wait "$worker"; echo 'worker exited during follow-up capture' >&2; exit 1; }
            sleep 0.05
        done
        $next_ready || { echo 'follow-up RAW handoff timed out' >&2; exit 1; }
        cmp <(printf 'version=1\n') "$root$job.next.raw/live-preview-ready"
        printf 'next-raw\tcomplete\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
        (set -C; printf 'version=1\n' > "$root$job.next.raw.ready.tmp")
        mv -T "$root$job.next.raw.ready.tmp" "$root$job.next.raw.ready"
        stage=process-pair
    fi
    if [[ $session_control == 1 ]]; then
        python3 "$here/aps-session-control.py" "$job" "$worker" "$collector" --mode "$mode" --aihd "$aihd_check" --shared-raw "$shared_raw"
        read -r session_count < "$root$job/session-count"
        [[ $session_count =~ ^[1-9][0-9]*$ ]]
        if (( session_count > 1 )); then collector_raw=$job.shot-$session_count.raw; fi
        # Every photo is out: the camera goes back now, while the worker
        # still tears APS down (its DSP models alone take seconds), and the
        # app hears so (camera-released) and reopens its own preview. The
        # worker and allocator end once its run is over (end_worker).
        end_worker & ender=$!
        if [[ -n $collector ]]; then
            stage=live-preview-close
            printf 'live-preview-close\tstart\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
            stop_collector
            wait "$collector"
            collector=
            [[ -s $root$collector_raw/live-preview-complete ]]
            printf 'live-preview-close\tcomplete\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
            (set -C; printf 'version=1\n' > "$root$job/camera-released.tmp")
            mv -T "$root$job/camera-released.tmp" "$root$job/camera-released"
        fi
    fi
    if [[ $session_control == 1 ]]; then reap_worker "$ender"; else wait "$worker"; fi
    worker=
    if [[ $session_control == 1 ]]; then
        grep -Fxq "APS controlled session completed captures=$session_count" "$root$job/process.log"
    fi
    if [[ $live_pair == 1 ]]; then
        cmp <(printf 'version=1\n') "$root$job.next.processed/capture-ready"
        grep -Fxq 'APS shared-client live pair returned two distinct capture identities with fresh decisions' "$root$job/process.log"
    fi
    printf 'process\tcomplete\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
    grep -Fxq 'Stock decision and matched RAW processing completed in one APS session' "$root$job/process.log"
    if [[ $refresh_decision == 1 ]]; then
        grep -Fxq 'Fresh decision and RAW capture used the same open HAL session' "$root$job/process.log"
    fi
    if [[ $session_first == 1 ]]; then
        grep -Fxq 'Capture completed from one HAL session without bootstrap preview' "$root$job/process.log"
    fi
else
    start_allocator
    run_stage process env APS_GPU_ALLOCATOR=1 APS_AIHD_SDSR="$aihd" APS_JPEG_OUTPUT="$jpeg" APS_JPEG_TZ="$jpeg_zone" APS_CL_TRACE=1 \
        APS_CL_SYNC_IMPORT=1 APS_STOCK_DRM=1 bash "$here/aps-sdk-probe-lab.sh" \
        --process-raw "$job/camera" "$job.raw" "$job.processed"
fi
if [[ -n $collector ]]; then
    stage=live-preview-close
    printf 'live-preview-close\tstart\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
    stop_collector
    wait "$collector"
    collector=
    [[ -s $root$collector_raw/live-preview-complete ]]
    printf 'live-preview-close\tcomplete\t%s\n' "$EPOCHREALTIME" >> "$root$job/timing.tsv"
fi
stage=verify
if [[ $mode == night ]]; then
    expected_hdr=1
    [[ $live_pair == 0 ]] || expected_hdr=2
    [[ $session_control == 0 ]] || expected_hdr=$session_count
    [[ $(grep -Fc 'RawNightHDR_RGB_Run, nRet = 0' "$root$job/process.log") == "$expected_hdr" ]] || {
        echo 'night HDR execution did not report success' >&2; exit 1;
    }
fi
format=NV21 suffix=nv21
if [[ $jpeg == 1 ]]; then
    format=JPEG suffix=jpg
    [[ -s $root$job.raw/capture-time-ms && -s $root$job.processed/output-1.jpg ]]
else
    [[ $(stat -c %s "$root$job.processed/output-1.nv21") == 18874368 ]]
fi
if [[ $live_pair == 1 ]]; then
    [[ -s $root$job.next.raw/capture-time-ms && -s $root$job.next.processed/output-1.$suffix ]]
    sha256sum "$root$job.next.processed/output-1.$suffix" > "$root$job/next-output.sha256"
fi
if [[ $session_control == 1 ]]; then
    for ((shot=2; shot<=session_count; ++shot)); do
        [[ -s $root$job.shot-$shot.raw/capture-time-ms && -s $root$job.shot-$shot.processed/output-1.$suffix ]]
        sha256sum "$root$job.shot-$shot.processed/output-1.$suffix" >> "$root$job/session-output.sha256"
    done
fi
sha256sum "$root$job.processed/output-1.$suffix" > "$root$job/output.sha256"
output_width=$capture_width output_height=$capture_height
[[ $hires == 0 ]] || output_width=8192 output_height=6144
printf 'format=%s\nwidth=%s\nheight=%s\noutput=%s.processed/output-1.%s\nstock_quality=unverified\n' "$format" "$output_width" "$output_height" "$job" "$suffix" > "$root$job/complete"
echo "APS photo processing completed: $job.processed/output-1.$suffix"
