#!/bin/bash
# waydroid-render.sh gpu|cpu|status: how Android renders in Waydroid.
#
# The vendor image's Mesa 26.0.8 knows the Adreno 830 only as a placeholder,
# and rendering on the GPU with it hangs the GPU (docs/waydroid.md). Two sets
# of Mesa libraries, mounted over /vendor through Waydroid's overlay:
#   gpu  Mesa 26.2.3 built for Android (scripts/build-waydroid-mesa.sh):
#        freedreno for GL ES and EGL, turnip for Vulkan, its GBM for the
#        gralloc; /opt/oneplus13-waydroid-mesa/gpu
#   cpu  the vendor's own Mesa with the chip-id patch
#        (patch-waydroid-mesa-a830.py), rendering with llvmpipe;
#        /opt/oneplus13-waydroid-mesa/cpu
# Android's buffers stay linear in both (noubwc,notile): the desktop takes
# them without format modifiers. The Android session is stopped first.
set -euo pipefail
base=/opt/oneplus13-waydroid-mesa
overlay=/var/lib/waydroid/overlay/vendor
cfg=/var/lib/waydroid/waydroid.cfg
gpu_files=(lib64/libgallium_dri.so lib64/libgbm_mesa.so lib64/dri_gbm.so
           lib64/egl/libEGL_mesa.so lib64/egl/libGLESv1_CM_mesa.so
           lib64/egl/libGLESv2_mesa.so lib64/hw/vulkan.freedreno.so)

current() {
    if grep -qx 'mesa.libgl.always.software = true' "$cfg"; then echo cpu
    else echo gpu; fi
}
set_software() {
    python3 - "$cfg" "$1" <<'EOF'
import configparser, sys
path, software = sys.argv[1], sys.argv[2] == 'true'
c = configparser.ConfigParser()
c.optionxform = str
c.read(path)
props = c['properties']
if software:
    props['mesa.libgl.always.software'] = 'true'
else:
    props.pop('mesa.libgl.always.software', None)
props['mesa.fd.mesa.debug'] = 'noubwc,notile'
props['debug.mesa.fd.mesa.debug'] = 'noubwc,notile'
with open(path, 'w') as f:
    c.write(f)
EOF
}

mode=${1:-}
case $mode in
    status) echo "$(current) rendering"; exit 0 ;;
    gpu|cpu) ;;
    *) echo 'Usage: waydroid-render.sh gpu|cpu|status' >&2; exit 2 ;;
esac
(cd "$base/$mode" && sha256sum --quiet -c SHA256SUMS)
if waydroid status 2>/dev/null | grep -q 'Session:.*RUNNING'; then
    # The session is the desktop's account's (session-user.sh).
    source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh
    "${as_user[@]}" timeout 60 waydroid session stop || true
fi
for f in "${gpu_files[@]}"; do rm -f "$overlay/$f"; done
(cd "$base/$mode" && find lib64 -type f) | while read -r f; do
    install -D -m644 "$base/$mode/$f" "$overlay/$f"
done
if [[ $mode == gpu ]]; then set_software false; else set_software true; fi
waydroid upgrade -o >/dev/null
sync
echo "Android renders on the $(current | tr a-z A-Z) now"
