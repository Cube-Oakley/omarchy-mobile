#!/bin/bash
# aps-ready.sh: make the OnePlus 13's stock photo processing (OPLUS's APS:
# HDR, Night, AI zoom) available to Omarchy Camera, or say why it is not.
#
# Installed in /opt/oneplus13-camera-stock/aps by install-camera-aps.sh and
# run by start-native-camera.sh once the camera lab's bridge is up. It checks
# what the processing needs (the camera lab, the CDSP and its FastRPC
# context, coherent GPU imports), stages the runtime into the lab and writes
# /run/omarchy-aps/ready, which the camera reads before every shot. A missing
# prerequisite removes that file instead: the camera then shows "Basic photo"
# and takes the camera driver's own photos.
#
#   aps-ready.sh          check, stage, publish
#   aps-ready.sh --off    withdraw (the camera falls back at once)
set -euo pipefail
aps=$(cd -- "$(dirname -- "$0")" && pwd)
ready=/run/omarchy-aps/ready
mkdir -p /run/omarchy-aps
chmod 0755 /run/omarchy-aps
fail() { rm -f "$ready"; echo "Stock photo processing unavailable: $*" >&2; exit 1; }
[[ ${1:-} != --off ]] || { rm -f "$ready"; echo 'Stock photo processing withdrawn'; exit 0; }

(cd "$aps" && sha256sum --quiet -c SHA256SUMS) || fail 'installed files differ from SHA256SUMS'
pid=$(cat /run/cam-hal-logs/lab.pid 2>/dev/null) || fail 'the camera lab is not running'
[[ $pid =~ ^[1-9][0-9]*$ ]] && kill -0 "$pid" 2>/dev/null || fail 'the camera lab is not running'
[[ -d /run/cam-hal/data && -S /run/cam-hal/omarchy/camera.sock ]] || fail 'the camera bridge is not up'

# The AI passes and Night's denoiser run on the CDSP, through FastRPC's
# unsigned context with the interrupted-call fix (kernel/camera-stock/cdsp,
# kernel/fastrpc 0004-0006), started once a boot.
bash "$aps/cdsp-start.sh" || fail 'the CDSP did not start'
cdsp=
for r in /sys/class/remoteproc/remoteproc*; do
    [[ $(cat "$r/name") == cdsp && $(cat "$r/state") == running ]] && cdsp=yes
done
[[ -n $cdsp ]] || fail 'the CDSP is not running'
[[ -c /dev/fastrpc-cdsp && $(cat /sys/module/cdsp_fastrpc_dt/parameters/context 2>/dev/null) == 2 ]] ||
    fail "the CDSP's FastRPC unsigned context is not bound"
grep -q '^fastrpc_cdsp_release ' /proc/modules || fail 'the CDSP FastRPC driver with the release fix is not loaded'

# HDR's GPU imports, coherent (kernel/camera-stock/gpu).
if ! grep -q '^msm_coherent_import ' /proc/modules; then
    module=$aps/modules/$(uname -r)/msm-coherent-import.ko
    [[ -f $module ]] || fail "no msm-coherent-import for $(uname -r)"
    insmod "$module" || fail "msm-coherent-import does not load on $(uname -r)"
fi
[[ -c /dev/msm-coherent-import ]] || fail 'no /dev/msm-coherent-import'

# The runtime, into the lab (its /run/cam-hal outlives lab restarts, not boots).
dest=/run/cam-hal/data/local/omarchy-aps
mkdir -p "$dest/cltrace"
chmod 0755 "$dest" "$dest/cltrace"
# The desktop's account (session-user.sh) runs the camera app: its preview
# sockets go in a folder of its own, never among the lab's files. The
# collector connects as root without capabilities (enter-android), so as the
# folder's group: root, which the sockets inherit (setgid); others are out.
session=/usr/local/lib/omarchy-mobile/oneplus13/session-user.sh
session_uid=0 session_gid=0
[[ -f $session ]] && source "$session"
mkdir -p "$dest/sockets"
chown "$session_uid:0" "$dest/sockets"
chmod 2710 "$dest/sockets"
# That account starts the supervisor through pkexec and the root entry point.
launcher=
(( session_uid == 0 )) ||
    launcher=', "launcher": ["/usr/bin/pkexec", "/usr/local/sbin/oneplus13-root", "camera-supervisor"]'

stage() {	# SOURCE TARGET MODE
    cmp -s "$1" "$2" && return
    install -m "$3" "$1" "$2.new"
    mv -f "$2.new" "$2"
}
for f in cam-aps-burst cam-aps-snapshot; do stage "$aps/runtime/$f" "$dest/$f" 0755; done
for f in aps-sdk-shim.so aps-art-shim.so aps-vendor-shim.so aps-cxx-shim.so aps-worker-loader.so aps-shared-buffer.so; do
    stage "$aps/runtime/$f" "$dest/$f" 0755
done
stage "$aps/runtime/aps-sdk-probe.jar" "$dest/aps-sdk-probe.jar" 0644
stage "$aps/runtime/aps-linker-config.py" "$dest/aps-linker-config.py" 0644
for f in libOpenCL.so aps-gsl-drm-probe.so; do stage "$aps/runtime/cltrace/$f" "$dest/cltrace/$f" 0755; done
# Stock's own pieces (never in git): the camera unit SDK and the OpenCL clone.
stage "$aps/stock/ocs-sdk.jar" "$dest/ocs-sdk.jar" 0644
stage "$aps/stock/libCLorig.so" "$dest/cltrace/libCLorig.so" 0644

tmp=$(mktemp /run/omarchy-aps/ready.XXXXXX)
cat > "$tmp" <<EOF
{"version": 1,
 "supervisor": "$aps/helpers/aps-photo-supervisor.py",
 "livePreview": true, "session": true, "prewarm": true$launcher,
 "environment": {"APS_PIPELINE": "1", "APS_FAST_SHUTTER": "1", "APS_DRM_ASYNC_SUBMIT": "1",
                 "APS_CL_COHERENT_IMPORT": "1", "APS_OVERLAP_INIT": "1", "APS_SHARED_RAW": "1",
                 "APS_SESSION_FIRST": "1", "APS_REFRESH_DECISION": "1", "APS_SHARED_WORKER": "1",
                 "APS_FULLSIZE_RAW": "1", "APS_ANY_LENS": "1", "APS_ANY_LENS_TELE": "1",
                 "APS_CLASSPATH_FILE": "$aps/stock/art-classpath.sh"}}
EOF
chmod 0644 "$tmp"
mv -f "$tmp" "$ready"
echo "Stock photo processing ready ($ready)"
