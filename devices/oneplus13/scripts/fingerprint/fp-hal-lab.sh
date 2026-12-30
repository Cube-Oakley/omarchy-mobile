#!/bin/bash
# Fingerprint HAL lab: stock's fingerprint HAL and its service managers on
# binderfs, in a RAM-only chroot, for SECONDS seconds (0: until
# `fp-hal-lab.sh stop`). Logs go to /run/fp-hal-logs/.
#   fp-hal-lab.sh DIR [SECONDS]
#   fp-hal-lab.sh stop
#   FP_CREDENTIALS=1 fp-hal-lab.sh DIR 0
# Credential mode requires fp-runtime.py --credentials, libminkdescriptor.so
# and mink-bridge in DIR. It starts the stock credential HALs; it does not
# enroll a credential itself. Files stay in the RAM-only lab, but setting
# RPMB_ALLOW_AUTH_WRITE=1 enables real authenticated secure-storage writes
# through the guarded RPMB listener. Those writes survive a reboot.
# FP_STATE_DIR=/var/lib/omarchy-fingerprint optionally persists encrypted
# templates, credential handles and QTEE files on the native filesystem.
# Its first use migrates the existing RAM state; stop the lab first.
#
# DIR holds fp-runtime.tar (scripts/fingerprint/fp-runtime.py; stock code,
# never committed), libQSEEComAPI.so (fp-qseecom.c), omarchy-android-shim.so
# (fp-shim.c), enter-android, qtee-bridge, and firmware/ with the trusted
# app (uff_gx.elf, or stock's split uff_gx.mdt and .bNN).
#
# - QTEE: qcomtee (with kernel/tee/0001 for the 15 MiB app) and qtee-bridge
#   outside the chroot, its socket bind-mounted in; the HAL's libQSEEComAPI
#   calls reach QTEE through it.
# - The board: oneplus13-fp's /dev/fingerprint_dev.
# - Factory calibration: persist is mounted read-only (noload: no journal
#   replay) just long enough to copy the fingerprint calibration into the
#   chroot's RAM; nothing the HAL writes reaches persist.
# - Every program runs without capabilities (enter-android); the HAL as
#   system (1000), as stock's init starts it.
set -euo pipefail
R=/run/fp-hal
L=/run/fp-hal-logs
Q=/run/omarchy-qtee
M=/opt/oneplus13-audio/root
if [[ ${1:-} == stop ]]; then
    # lab.pid is the namespace's shell; its parent, unshare, takes every
    # program in the namespace with it (--kill-child).
    if [[ -f $L/lab.pid ]]; then
        pid=$(cat "$L/lab.pid")
        parent=$(ps -o ppid= -p "$pid" 2>/dev/null | tr -d ' ')
        # Namespace PID 1 ignores default SIGTERM; killing that namespace
        # init terminates all its children, without leaving old HALs alive.
        kill -KILL "$pid" 2>/dev/null || true
        [[ -z $parent ]] || kill "$parent" 2>/dev/null || true
    fi
    pkill -x qtee-bridge 2>/dev/null || true
    pkill -x qtee_supplicant 2>/dev/null || true
    pkill -x mink-bridge 2>/dev/null || true
    if [[ -n ${pid:-} ]]; then
        for ((i=0; i<50; i++)); do
            kill -0 "$pid" 2>/dev/null || break
            sleep 0.1
        done
        if kill -0 "$pid" 2>/dev/null; then
            echo 'Lab namespace has not stopped; refusing an overlapping restart' >&2
            exit 1
        fi
    fi
    exit 0
fi
if [[ -f $L/lab.pid ]] && kill -0 "$(cat "$L/lab.pid")" 2>/dev/null; then
    echo 'Fingerprint lab is already running; stop it before restarting' >&2
    exit 1
fi
dir=$(readlink -f "$1")
secs=${2:-60}
credentials=${FP_CREDENTIALS:-0}
if [[ $credentials == 1 ]]; then
    [[ -f $dir/libminkdescriptor.so && -x $dir/mink-bridge ]] || {
        echo 'Credential bridge artifacts missing' >&2; exit 1;
    }
fi
grep -qw binder /proc/filesystems || { echo 'no binderfs in this kernel' >&2; exit 1; }
[[ -c /dev/tee0 ]] || modprobe -d $M qcomtee
[[ -c /dev/dma_heap/system ]] || modprobe -d $M system_heap	# the HAL's dma-bufs
[[ -c /dev/fingerprint_dev ]] || modprobe -d $M oneplus13-fp
for i in 1 2 3 4 5; do [[ -c /dev/tee0 && -c /dev/fingerprint_dev ]] && break; sleep 1; done
[[ -c /dev/tee0 ]] || { echo 'qcomtee is not up' >&2; exit 1; }
[[ -c /dev/fingerprint_dev ]] || { echo 'oneplus13-fp is not loaded' >&2; exit 1; }
persist=$(blkid -t PARTLABEL=persist -o device)
[[ $(blockdev --getro "$persist") == 1 ]] || { echo 'persist is writable; refusing' >&2; exit 1; }

mkdir -p "$R" "$L" "$Q" /run/omarchy-fingerprint
chmod 0700 /run/omarchy-fingerprint
if ! mountpoint -q "$R"; then
    mount -t tmpfs -o size=200m,mode=0755 fp-hal "$R"
    tar -xf "$dir/fp-runtime.tar" -C "$R"
    mkdir -p "$R/proc"
fi
if [[ -n ${FP_STATE_DIR:-} ]]; then
    [[ $FP_STATE_DIR == /* && $FP_STATE_DIR != / && $FP_STATE_DIR != /run/* ]] || {
        echo 'FP_STATE_DIR must be an absolute persistent directory' >&2; exit 1;
    }
    mkdir -p "$FP_STATE_DIR"
    state=$(readlink -f "$FP_STATE_DIR")
    chmod 0700 "$state"
    chown 0:0 "$state"
    for subtree in data var/lib; do
        mkdir -p "$R/$subtree" "$(dirname "$state/$subtree")"
        if ! mountpoint -q "$R/$subtree"; then
            if [[ ! -d $state/$subtree ]]; then
                cp -a "$R/$subtree" "$state/$subtree.new"
                mv "$state/$subtree.new" "$state/$subtree"
            fi
            mount --bind "$state/$subtree" "$R/$subtree"
        elif [[ $(stat -c '%d:%i' "$state/$subtree") != $(stat -c '%d:%i' "$R/$subtree") ]]; then
            echo 'Lab is bound to a different state directory' >&2; exit 1
        fi
    done
fi
install -m 0644 "$dir/libQSEEComAPI.so" "$R/vendor/lib64/libQSEEComAPI.so"
install -m 0644 "$dir/omarchy-android-shim.so" "$R/system/lib64/omarchy-android-shim.so"
if [[ $credentials == 1 ]]; then
    [[ -x $R/vendor/bin/hw/android.hardware.gatekeeper-service-qti &&
       -x $R/vendor/bin/hw/android.hardware.security.keymint-service-qti ]] || {
        echo 'Use a fresh lab root with fp-runtime.py --credentials' >&2; exit 1;
    }
    install -m 0644 "$dir/libminkdescriptor.so" "$R/vendor/lib64/libminkdescriptor.so"
fi
[[ ! -f $dir/fp-client ]] || install -m 0755 "$dir/fp-client" "$R/system/bin/fp-client"
[[ -x $dir/fp-touch ]] || { echo 'Missing fp-touch host touch bridge' >&2; exit 1; }
install -m 0755 "$dir/fp-touch" "$R/system/bin/fp-touch"
# Factory calibration, copied into RAM: the HAL's persist directory and
# the Goodix calibration and OTP files the app keeps in persist/data.
mkdir -p "$R/mnt/vendor/persist/fingerprint" "$R/mnt/vendor/persist/data" /run/fp-hal-persist
mount -t ext4 -o ro,noload,nosuid,nodev,noexec "$persist" /run/fp-hal-persist
cp -a /run/fp-hal-persist/fingerprint/. "$R/mnt/vendor/persist/fingerprint/"
cp -a /run/fp-hal-persist/data/cali_data_0.so* /run/fp-hal-persist/data/gf_otp.so* \
    "$R/mnt/vendor/persist/data/" 2>/dev/null || true
umount /run/fp-hal-persist
chown -R 1000:1000 "$R/mnt/vendor/persist"
rm -f "$L"/*.log "$L/lab.pid"

# QTEE's file and time services (Qualcomm's qtee_supplicant from minkipc,
# DIR/mink): the trusted app reads its calibration and keeps its cached
# parameters through them. It runs in a mount namespace of its own where the
# paths the app names (/mnt/vendor/persist, /data/vendor) and the secure
# file system's (/var/lib/tee, /var/lib/qtee_supplicant) are the lab's RAM.
pkill -x qtee_supplicant 2>/dev/null || true
if [[ -x $dir/mink/bin/qtee_supplicant ]]; then
    mkdir -p "$R/data/vendor/persist/data" "$R/var/lib/tee/qtee_supplicant" \
        "$R/var/lib/qtee_supplicant/vendor/tzstorage" /mnt/vendor/persist /data/vendor \
        /var/lib/tee /var/lib/qtee_supplicant "$R/data/vendor_de/0/fpdata" /data/vendor_de
    unshare --mount --propagation private bash -c '
        R=$1 dir=$2
        for p in /mnt/vendor/persist /data/vendor /data/vendor_de /var/lib/tee /var/lib/qtee_supplicant; do
            mount --bind "$R$p" "$p"
        done
        exec env FP_GPFS_ROOT="$R" LD_LIBRARY_PATH="$dir/mink/lib" "$dir/mink/bin/qtee_supplicant"
    ' supplicant "$R" "$dir" > "$L/qtee-supplicant.log" 2>&1 &
    sleep 2
fi
pkill -x qtee-bridge 2>/dev/null || true
"$dir/qtee-bridge" -s "$Q/qseecom.sock" "$dir/firmware" > "$L/qtee-bridge.log" 2>&1 &
for i in $(seq 20); do [[ -S $Q/qseecom.sock ]] && break; sleep 0.2; done
[[ -S $Q/qseecom.sock ]] || { echo 'qtee-bridge did not start' >&2; cat "$L/qtee-bridge.log" >&2; exit 1; }
if [[ $credentials == 1 ]]; then
    pkill -x mink-bridge 2>/dev/null || true
    rm -f "$Q/mink.sock"
    "$dir/mink-bridge" >"$L/mink-bridge.log" 2>&1 &
    for i in $(seq 20); do [[ -S $Q/mink.sock ]] && break; sleep 0.2; done
    [[ -S $Q/mink.sock ]] || { echo 'Mink bridge did not start' >&2; exit 1; }
fi

exec unshare --mount --pid --fork --kill-child=KILL --mount-proc="$R/proc" bash -c '
    set -e
    R=$1 L=$2 Q=$3 secs=$4 enter=$5 credentials=$6
    read -r pid _ < /proc/self/stat
    echo "$pid" > "$L/lab.pid"
    mkdir -p "$R/dev/binderfs" "$R/dev/dma_heap" "$R/properties" "$R/run/omarchy-qtee" \
        "$R/data/vendor/fingerprint" "$R/data/vendor/fingerprint_ori/dump" "$R/data/vendor_de/0/fpdata"
    chown -R 1000:1000 "$R/data/vendor" "$R/data/vendor_de"
    # Android services run as both root and system without DAC capabilities.
    # They must be able to publish their own properties (notably the TA
    # actual calibration result), rather than silently failing property_set.
    chmod 1777 "$R/properties"
    chmod 1777 "$R/data/vendor/fingerprint"	# fp-client (root, no capabilities) keeps its lock here
    # On a second run the recursive chown above also changes the existing
    # mode-0600 client lock. Capability-free root cannot open a system-owned
    # file, and fp-client misleadingly reports another client is running.
    # Preserve its inode (and any flock) while restoring the client owner.
    if [[ -e $R/data/vendor/fingerprint/fp-client.lock ]]; then
        chown 0:0 "$R/data/vendor/fingerprint/fp-client.lock"
    fi
    # fp-client is capability-free root, whereas the HALs use system.
    mkdir -p "$R/data/vendor/omarchy"
    chown -R 0:0 "$R/data/vendor/omarchy"
    chmod 0700 "$R/data/vendor/omarchy"
    mount --bind "$Q" "$R/run/omarchy-qtee"
    mkdir -p "$R/run/omarchy-fingerprint"
    mount --bind /run/omarchy-fingerprint "$R/run/omarchy-fingerprint"
    mount -t binder binder "$R/dev/binderfs"
    # This kernel names no default binder devices: add them through
    # binder-control (BINDER_CTL_ADD, struct binderfs_device).
    python3 -c "
import fcntl, os, struct, sys
fd = os.open(sys.argv[1] + \"/binder-control\", os.O_RDWR)
for name in (\"binder\", \"hwbinder\", \"vndbinder\"):
    fcntl.ioctl(fd, 0xC1086201, struct.pack(\"256sII\", name.encode(), 0, 0))
" "$R/dev/binderfs"
    for b in binder hwbinder vndbinder; do
        chmod 0666 "$R/dev/binderfs/$b"
        ln -sf binderfs/$b "$R/dev/$b"
    done
    node() {	# NAME MODE: a device node in the chroot, as on the host
        local spec; spec=$(stat -L -c "%t %T" "/dev/$1")
        rm -f "$R/dev/$1"
        mknod -m "$2" "$R/dev/$1" c $((0x${spec% *})) $((0x${spec#* }))
    }
    node fingerprint_dev 0666
    node uinput 0666	# for the navigation keys device the HAL creates
    # The touchscreen, for fp-client (finger down over the sensor).
    for e in /sys/class/input/event*; do
        if grep -q "native touch" "$e/device/name" 2>/dev/null; then
            mkdir -p "$R/dev/input"; node "input/${e##*/}" 0400
            ln -sf "${e##*/}" "$R/dev/input/touchscreen"
        fi
    done
    for d in null zero urandom; do
        touch "$R/dev/$d"; mount --bind "/dev/$d" "$R/dev/$d"
    done
    # The HAL (system, not root) allocates its command buffers from the
    # qseecom carveout heaps; qtee-bridge copies dma-bufs into QTEE memory,
    # so the system heap stands in for them.
    spec=$(stat -L -c "%t %T" /dev/dma_heap/system)
    for h in system qcom,qseecom qcom,qseecom-ta; do
        rm -f "$R/dev/dma_heap/$h"
        mknod -m 0666 "$R/dev/dma_heap/$h" c $((0x${spec% *})) $((0x${spec#* }))
    done
    # A small /sys of its own: the device tree and CPUs read-only, and
    # stand-ins for the stock display nodes the HAL reads and writes.
    mkdir -p "$R/sys"
    mount -t tmpfs -o size=1m,mode=0755 fp-hal-sys "$R/sys"
    for d in firmware/devicetree devices/system/cpu; do
        mkdir -p "$R/sys/$d"; mount --bind -o ro "/sys/$d" "$R/sys/$d"
    done
    put() { mkdir -p "$(dirname "$R/sys/$1")"; printf "%s\n" "$2" > "$R/sys/$1"; chown 1000:1000 "$R/sys/$1"; }
    # oneplus13-fp'"'"'s touch and ui_ready attributes, for fp-client.
    mkdir -p "$R/sys/devices/platform/fingerprint"
    mount --bind /sys/devices/platform/fingerprint "$R/sys/devices/platform/fingerprint"
    put kernel/oplus_display/hbm 0
    put kernel/oplus_display/nit_brightness 500
    put kernel/oplus_display/panel_serial_number 0
    put class/backlight/panel0-backlight/brightness 2000
    printf 1 > "$R/properties/vendor.oplus.biometrics.fingerprint.boot_completed"
    printf 1 > "$R/properties/sys.boot_completed"
    printf unlocked > "$R/properties/ro.boot.vbmeta.device_state"
    printf 23893 > "$R/properties/ro.boot.prjname"	# stock CPH2655 project
    ENTER_LIBS=/system/lib64:/system_ext/lib64 "$enter" "$R" /system/bin/servicemanager \
        > "$L/servicemanager.log" 2>&1 &
    ENTER_LIBS=/system/lib64:/system_ext/lib64 "$enter" "$R" /system_ext/bin/hwservicemanager \
        > "$L/hwservicemanager.log" 2>&1 &
    "$enter" "$R" /vendor/bin/vndservicemanager /dev/vndbinder > "$L/vndservicemanager.log" 2>&1 &
    sleep 2
    ENTER_UID=1000 ENTER_GID=1000 "$enter" "$R" /system/bin/fp-touch > "$L/touch.log" 2>&1 &
    if [[ $credentials == 1 ]]; then
        for prop in ro.build.version.release ro.build.version.security_patch ro.vendor.build.security_patch; do
            [[ -s $R/properties/$prop ]] || { echo "Missing stock property $prop" >&2; exit 1; }
        done
        # The listeners were started outside the Android namespace above.
        # Gatekeeper polls this exact string; KeyMint also waits for the
        # captured OS/patch properties installed by fp-runtime.py.
        printf true > "$R/properties/vendor.sys.listeners.registered"
        printf 0 > "$R/properties/vendor.gatekeeper.is_security_level_spu"
        mkdir -p "$R/data/vendor/keystore" "$R/data/vendor/keymint"
        chown -R 1000:1000 "$R/data/vendor/keystore" "$R/data/vendor/keymint"
        ENTER_UID=1000 ENTER_GID=1000 \
            ENTER_LIBS=/odm/lib64:/vendor/lib64:/vendor/lib64/hw:/system/lib64 \
            "$enter" "$R" /vendor/bin/hw/android.hardware.gatekeeper-service-qti \
            >"$L/gatekeeper.log" 2>&1 &
        ENTER_UID=1000 ENTER_GID=1000 "$enter" "$R" \
            /vendor/bin/hw/android.hardware.security.keymint-service-qti \
            >"$L/keymint.log" 2>&1 &
    fi
    ENTER_UID=1000 ENTER_GID=1000 "$enter" "$R" \
        /odm/bin/hw/vendor.oplus.hardware.biometrics.fingerprint@2.1-service_uff \
        > "$L/fingerprint.log" 2>&1 &
    hal=$!
    if [[ $secs == 0 ]]; then
        wait $hal || true
    else
        sleep "$secs"
    fi
    kill -0 $hal 2>/dev/null && echo "HAL running after ${secs}s" || echo "HAL exited"
' lab "$R" "$L" "$Q" "$secs" "$dir/enter-android" "$credentials"
