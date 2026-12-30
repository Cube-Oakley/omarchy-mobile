#!/bin/bash
# Start the desktop inside the verified OnePlus native Arch root.
set -euo pipefail
case "${1:-}" in
    '') gpu=0 ;;
    --gpu) gpu=1 ;;
    *) echo 'Usage: start-ram-desktop.sh [--gpu]' >&2; exit 2 ;;
esac
[[ $(uname -r) == *-omarchy-oneplus13-probe* ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == 'OnePlus 13 CPH2655 Omarchy USB probe' ]]
case $(stat -f -c %T /) in
    tmpfs) ;;
    ext2/ext3) [[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]] ;;
    *) exit 1 ;;
esac
display_card=''
# The USB-C port (desktop mode, scripts/usbc-dtb.py): with the connector in the
# tree, DisplayPort joins the display, which then waits for DisplayPort's
# chain (the combo PHY, its HPD bridge, the altmode client), all modules.
# Load them before the panel; UCSI and the WCD939x switch with them.
if [[ -e /sys/firmware/devicetree/base/pmic-glink/connector@0 ]]; then
    for module in typec aux-bridge aux-hpd-bridge phy-qcom-qmp-combo pmic_glink_altmode \
                  ucsi_glink wcd939x-usbss; do
        modprobe -d /opt/oneplus13-audio/root "$module" || echo "USB-C: $module not loaded" >&2
    done
fi
# Mainline display (kernel/sm8750-oneplus13-dpu.dts): msm's DSI waits for the
# panel driver, a module; its card has the DSI connector.
dsi_panel=/sys/firmware/devicetree/base/soc@0/display-subsystem@ae00000/dsi@ae94000/panel@0
if [[ -e $dsi_panel ]]; then
    modprobe -d /opt/oneplus13-audio/root panel-oneplus-aa569 || true
    for n in {1..50}; do
        compgen -G '/sys/class/drm/card*-DSI-1' >/dev/null && break
        sleep 0.2
    done
    # Adaptive refresh (LTPO): without new frames the panel refreshes at
    # 1 Hz instead of 120; a new frame shows at once (TE stays at 120 Hz),
    # and the driver refreshes at 120 Hz for a second after brightness
    # changes so they show at once. Older panel modules lack the parameter.
    min_fps=/sys/module/panel_oneplus_aa569/parameters/min_fps
    [[ -w $min_fps ]] && { echo 1 >"$min_fps" || echo "panel minimum refresh not set" >&2; }
fi
for node in /sys/class/drm/card*; do
    [[ ${node##*/} =~ ^card[0-9]+$ ]] || continue
    driver=$(basename "$(readlink -f "$node/device/driver")")
    if [[ -e $node/${node##*/}-DSI-1 ]]; then
        display_card=/dev/dri/${node##*/}
        break
    elif [[ $driver == oneplus13-scanout ]]; then
        display_card=/dev/dri/${node##*/}
        break
    elif [[ $driver == simple-framebuffer ]]; then
        display_card=/dev/dri/${node##*/}
    fi
done
[[ -n $display_card && -c $display_card ]]
! pgrep -x Hyprland >/dev/null
# The desktop's account (session-user.sh); the system services stay root's.
source "$(dirname "$(readlink -f "$0")")/session-user.sh"
mkdir -p "$session_runtime" /run/udev
chown "$session_uid:$session_gid" "$session_runtime"
chmod 700 "$session_runtime"
export XDG_RUNTIME_DIR=$session_runtime
export LIBSEAT_BACKEND=seatd SEATD_SOCK=/run/seatd.sock
if ! pgrep -x systemd-udevd >/dev/null; then
    /usr/lib/systemd/systemd-udevd --daemon
fi
# The session's devices: display and input, and what its account writes
# itself (session/70-omarchy-mobile.rules: the panel's brightness, the torch,
# the infrared transmitter, the dma-buf heap).
for subsystem in drm input backlight leds dma_heap sound video4linux media lirc; do
    SYSTEMD_IN_CHROOT=0 udevadm trigger --subsystem-match=$subsystem --action=add
done
SYSTEMD_IN_CHROOT=0 udevadm settle --timeout=10
if ! pgrep -x seatd >/dev/null; then
    # The seat group may open the display and input (Hyprland as the account).
    nohup env SEATD_VTBOUND=0 seatd -g seat >/run/seatd.log 2>&1 </dev/null &
fi
for n in {1..30}; do [[ -S /run/seatd.sock ]] && break; sleep 0.1; done
[[ -S /run/seatd.sock ]]
# Hyprland's configuration, in the account's home (session-prepare adds the
# shell's mobile.lua to it).
config=$session_home/.config/hypr/oneplus13-hyprland.lua
install -d -o "$session_uid" -g "$session_gid" "$session_home/.config" "$session_home/.config/hypr"
cat >"$config" <<'EOF'
hl.monitor({ output = "", mode = "preferred", position = "auto", scale = 3 })
hl.config({
    general = { gaps_in = 0, gaps_out = 0, border_size = 1 },
    decoration = { rounding = 0, shadow = { enabled = false }, blur = { enabled = false } },
    animations = { enabled = false },
    cursor = { invisible = true, no_hardware_cursors = 1 },
    misc = { disable_hyprland_logo = true, disable_splash_rendering = true,
             disable_watchdog_warning = true },
})
EOF
chown "$session_uid:$session_gid" "$config"
export XDG_SESSION_TYPE=wayland XDG_CURRENT_DESKTOP=Hyprland
export AQ_DRM_DEVICES=$display_card AQ_NO_MODIFIERS=1
if (( gpu )); then
    [[ -c /dev/dri/renderD128 ]]
    [[ $(basename "$(readlink -f /sys/class/drm/renderD128/device/driver)") == adreno ]]
    [[ -r /opt/oneplus13-mesa/lib/libEGL_mesa.so.0 ]]
    export LD_LIBRARY_PATH=/opt/oneplus13-mesa/lib
    export GBM_BACKENDS_PATH=/opt/oneplus13-mesa/lib/gbm
    export __EGL_VENDOR_LIBRARY_FILENAMES=/opt/oneplus13-mesa/share/glvnd/egl_vendor.d/50_mesa.json
    unset GBM_ALWAYS_SOFTWARE LIBGL_ALWAYS_SOFTWARE GALLIUM_DRIVER
else
    export GBM_ALWAYS_SOFTWARE=1 LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe
fi
unset MESA_LOADER_DRIVER_OVERRIDE WAYLAND_DISPLAY DISPLAY HYPRLAND_INSTANCE_SIGNATURE
export HYPRLAND_STARTED_VIA_WRAPPER=1
ulimit -c 0
stupid=()
(( session_uid != 0 )) || stupid=(--i-am-really-stupid)
log=$session_runtime/hyprland.log
# Hyprland raises its own thread to SCHED_RR (frame pacing); as root it could
# by CAP_SYS_NICE, as the account by this limit (prlimit execs: $! stays it).
prlimit --rtprio=95 -- "${as_user[@]}" nohup Hyprland "${stupid[@]}" -c "$config" >"$log" 2>&1 </dev/null &
pid=$!
for n in {1..150}; do
    kill -0 "$pid" || { cat "$log" >&2; exit 1; }
    instances=$(hyprctl instances -j 2>/dev/null || echo '[]')
    if printf '%s' "$instances" | python3 -c 'import json,sys; sys.exit(not json.load(sys.stdin))' 2>/dev/null; then
        printf '%s\n' "$instances"
        exit 0
    fi
    sleep 0.2
done
echo "Hyprland startup deadline exceeded; inspect $log" >&2
exit 1
