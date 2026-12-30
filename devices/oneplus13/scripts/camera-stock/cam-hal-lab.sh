#!/bin/bash
# Stock camera HAL lab: stock's camera provider (Qualcomm's CamX with OPLUS's
# additions), its gralloc and the service managers on binderfs, in a chroot
# over stock's own files, for SECONDS seconds (0: until `cam-hal-lab.sh stop`
# or one of its programs ends: the provider's health monitor aborts it on a
# stalled pipeline, and the lab ends with it for start-native-camera.sh to
# start again). Logs go to /run/cam-hal-logs/; `stop` leaves a "stopped" mark
# there. Needs stock's camera.ko loaded (kernel/camera-stock).
#   cam-hal-lab.sh DIR [SECONDS]
#   cam-hal-lab.sh stop
#
# DIR holds enter-android (the fingerprint lab's,
# adapter/userspace/fingerprint) and omarchy-android-shim.so built from
# adapter/userspace/camera-stock/cam-shim.c. Stock's files are STOCK (default
# /var/lib/omarchy-stock: system, system_ext, vendor, odm and apex-runtime
# as extracted from the phone's images; stock code, never committed), read
# only, under a RAM layer (overlayfs) where the lab adds its own files.
# Optional in the log directory: props/ (extra properties, one file each),
# camxoverridesettings.txt (CamX's settings, log masks among them) and
# camera-hwconfig.sed (edits to OPLUS's CameraHWConfiguration.config, in
# place of the lab's own beside this script).
#
# - Programs run without capabilities (enter-android), as stock's init runs
#   them: the service managers as root and system, gralloc as system, the
#   provider as cameraserver (1047). In one linker namespace the HALs take
#   the vendor libbinder, whose default driver is vndbinder: the provider,
#   gralloc and OPLUS's camera services register with vndservicemanager.
# - Properties: stock's build.prop files, then the lab's own.
# - The camera nodes, dma-buf heaps (every stock heap name is the system
#   heap) and binderfs are the lab's own /dev; /sys is the host's.
# - Factory camera calibration is a RAM copy of persist/camera (persist is
#   mounted read-only, without journal replay).
set -euo pipefail
R=/run/cam-hal
U=/run/cam-hal-rw
L=/run/cam-hal-logs
STOCK=${STOCK:-/var/lib/omarchy-stock}
# The ADSP's libraries (stock's dsp partition), as the sensor stack has them
DSP=${DSP:-/opt/oneplus13-sensors/hexagon-files/dsp}
# Floors under the CPU clocks: the camera's user raises them while a session
# needs it (cam-bridge.cpp CpuFloor); back to the hardware minimum whenever
# the lab starts or stops, in case a session ended with the lab.
cpu_floors() {
    local policy
    for policy in /sys/devices/system/cpu/cpufreq/policy*; do
        cat "$policy/cpuinfo_min_freq" > "$policy/scaling_min_freq" || true
        chown 1047:1006 "$policy/scaling_min_freq" || true
    done
}
if [[ ${1:-} == stop ]]; then
    mkdir -p "$L"
    touch "$L/stopped"
    rm -f /run/omarchy-aps/ready	# stock photo processing goes with the lab (aps/aps-ready.sh)
    if [[ -f $L/lab.pid ]]; then
        pid=$(cat "$L/lab.pid")
        parent=$(ps -o ppid= -p "$pid" 2>/dev/null | tr -d ' ')
        kill -KILL "$pid" 2>/dev/null || true
        [[ -z $parent ]] || kill "$parent" 2>/dev/null || true
        for ((i=0; i<50; i++)); do
            kill -0 "$pid" 2>/dev/null || break
            sleep 0.1
        done
    fi
    cpu_floors
    exit 0
fi
if [[ -f $L/lab.pid ]] && kill -0 "$(cat "$L/lab.pid")" 2>/dev/null; then
    echo 'Camera lab is already running; stop it first' >&2
    exit 1
fi
dir=$(readlink -f "$1")
secs=${2:-60}
rm -f "$L/stopped"
grep -qw binder /proc/filesystems || { echo 'no binderfs in this kernel' >&2; exit 1; }
grep -qw overlay /proc/filesystems || modprobe overlay
[[ -c /dev/dma_heap/system ]] || modprobe -d /opt/oneplus13-audio/root system_heap
grep -q '^camera ' /proc/modules || { echo "stock's camera.ko is not loaded" >&2; exit 1; }
# CamX picks its chip's libraries and tuning by the SoC ID in soc0.
[[ -e /sys/devices/soc0/soc_id ]] || modprobe -d /opt/oneplus13-audio/root socinfo

mkdir -p "$R" "$U" "$L"
if ! mountpoint -q "$R"; then
    mount -t tmpfs -o size=8g,mode=0755 cam-hal "$R"	# CamX checks /data for room
    mount -t tmpfs -o size=512m,mode=0755 cam-hal-rw "$U"
    # system, vendor and odm take the lab's additions; the rest stays as stock.
    for part in system:system/system vendor:vendor odm:odm; do
        name=${part%%:*} lower=$STOCK/${part#*:}
        mkdir -p "$R/$name" "$U/$name/upper" "$U/$name/work"
        mount -t overlay "cam-hal-$name" \
            -o "lowerdir=$lower,upperdir=$U/$name/upper,workdir=$U/$name/work" "$R/$name"
    done
    for part in system_ext; do
        mkdir -p "$R/$part"
        mount --bind -o ro "$STOCK/$part" "$R/$part"
    done
    mkdir -p "$R/apex/com.android.runtime"
    mount --bind -o ro "$STOCK/apex-runtime/root" "$R/apex/com.android.runtime"
    mkdir -p "$R/proc" "$R/sys" "$R/dev" "$R/properties" "$R/data" "$R/tmp" \
        "$R/mnt/vendor/persist" "$R/linkerconfig"
fi
install -m 0644 "$dir/omarchy-android-shim.so" "$R/system/lib64/omarchy-android-shim.so"
# cam-bridge (adapter/userspace/camera-stock): stock's cameras for the
# desktop's camera engine, at /run/cam-hal/omarchy/camera.sock.
if [[ -f $dir/stub-services ]]; then
    install -m 0755 "$dir/stub-services" "$R/system/bin/stub-services"
fi
bridge=
if [[ -f $dir/cam-bridge ]]; then
    install -m 0755 "$dir/cam-bridge" "$R/system/bin/cam-bridge"
    bridge=/system/bin/cam-bridge
fi
preload=/system/lib64/omarchy-android-shim.so
if [[ -f $dir/omarchy-android-cxx-shim.so ]]; then	# cam-cxx-shim.cpp
    install -m 0644 "$dir/omarchy-android-cxx-shim.so" "$R/system/lib64/omarchy-android-cxx-shim.so"
    preload+=" /system/lib64/omarchy-android-cxx-shim.so"
fi
# Stock GSL on mainline msm (gsl-msm-shim.c) for the provider's own GPU work:
# SAT's fusion of two cameras' frames runs on OpenCL there.
if [[ -f $dir/gsl-msm-shim.so ]]; then
    install -m 0644 "$dir/gsl-msm-shim.so" "$R/system/lib64/gsl-msm-shim.so"
    preload+=" /system/lib64/gsl-msm-shim.so"
fi
# Factory calibration (the modules' stereo, AE sync and SN data), copied into
# RAM: persist is mounted read-only (noload: no journal replay) just long
# enough to copy it; nothing the HAL writes reaches persist.
if [[ ! -d $R/mnt/vendor/persist/camera ]]; then
    persist=$(blkid -t PARTLABEL=persist -o device)
    [[ $(blockdev --getro "$persist") == 1 ]] || { echo 'persist is writable; refusing' >&2; exit 1; }
    mkdir -p /run/cam-hal-persist "$R/mnt/vendor/persist"
    mount -t ext4 -o ro,noload,nosuid,nodev,noexec "$persist" /run/cam-hal-persist
    cp -a /run/cam-hal-persist/camera "$R/mnt/vendor/persist/" 2>/dev/null || mkdir -p "$R/mnt/vendor/persist/camera"
    umount /run/cam-hal-persist
    chown -R 1047:1006 "$R/mnt/vendor/persist/camera"
fi
# Stock's init picks the ODM network manifest at boot (dual SIM here); the
# device manifest includes it.
# (stock links it to OPLUS's /proc/oplusManifest).
if [[ ! -f $R/odm/etc/vintf/manifest/network_manifest.xml ]]; then
    rm -f "$R/odm/etc/vintf/manifest/network_manifest.xml"
    cp "$R/odm/etc/vintf/network_manifest_dsds.xml" "$R/odm/etc/vintf/manifest/network_manifest.xml"
fi
# CamX's settings (log masks among them), when the lab has its own.
if [[ -f $L/camxoverridesettings.txt ]]; then
    install -D -m 0644 "$L/camxoverridesettings.txt" "$R/vendor/etc/camera/camxoverridesettings.txt"
fi
# OPLUS's own settings (odm/etc/camera/CameraHWConfiguration.config), from
# stock's copy each start, edited by camera-hwconfig.sed: the lab's beside
# this script (8K's), or one in the log directory instead for a run.
hwconfig=odm/etc/camera/CameraHWConfiguration.config
hwsed=$L/camera-hwconfig.sed
[[ -f $hwsed ]] || hwsed=$(dirname "$(readlink -f "$0")")/camera-hwconfig.sed
if [[ -f $hwsed ]]; then
    sed -f "$hwsed" "$STOCK/$hwconfig" > "$R/$hwconfig.new"
    mv -f "$R/$hwconfig.new" "$R/$hwconfig"
elif ! cmp -s "$STOCK/$hwconfig" "$R/$hwconfig"; then
    cp "$STOCK/$hwconfig" "$R/$hwconfig"	# a previous run's edit undone
fi
# The last run's logs stay in previous/ (a crashed run's, when the camera
# service restarts the lab).
rm -rf "$L/previous"
mkdir -p "$L/previous"
mv "$L"/*.log "$L/previous/" 2>/dev/null || true
rm -f "$L/lab.pid"
cpu_floors

exec unshare --mount --pid --fork --kill-child=KILL --mount-proc="$R/proc" bash -c '
    set -e
    R=$1 L=$2 secs=$3 enter=$4 preload=$5 dsp=$6 bridge=$7
    read -r pid _ < /proc/self/stat
    echo "$pid" > "$L/lab.pid"
    mount --rbind /sys "$R/sys"
    mount -t tmpfs -o size=4m,mode=0755 cam-hal-dev "$R/dev"
    mkdir -p "$R/dev/binderfs" "$R/dev/dma_heap" "$R/dev/socket"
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
    node() {	# HOST-NODE MODE [LAB-NAME]: a device node in the lab, as on the host
        local spec; spec=$(stat -L -c "%t %T" "/dev/$1")
        mknod -m "$2" "$R/dev/${3:-$1}" c $((0x${spec% *})) $((0x${spec#* }))
    }
    for d in null zero full random urandom; do node $d 0666; done
    # The camera: every V4L2, subdev and media node (stock opens them all).
    for n in /dev/video* /dev/v4l-subdev* /dev/media*; do
        [[ -c $n ]] && node "${n#/dev/}" 0666
    done
    # EVA (msm-eva), which stock'"'"'s camera pipelines run their warp on.
    [[ -c /dev/cvp ]] && node cvp 0666
    # Synx fences (synx-driver), which CamX hands EVA its frames under.
    [[ -c /dev/synx_device ]] && node synx_device 0666
    # The GPU, for CamX'"'"'s own GPU stages (SAT blends two cameras'"'"' frames
    # on OpenCL; without it they failed and the viewfinder showed garbage
    # wherever SAT ran two cameras). Stock libgsl takes its DRM backend only
    # for renderD129; mainline'"'"'s node is renderD128.
    if [[ -c /dev/dri/renderD128 ]]; then
        mkdir -p "$R/dev/dri"
        node dri/renderD128 0666
        ln -s renderD128 "$R/dev/dri/renderD129"
    fi
    # FastRPC to the ADSP: CamX reads the gyro, accelerometer and colour
    # sensor through a direct channel into the sensor hub (a process of its
    # own on the ADSP, loaded from stock'"'"'s DSP libraries). Mainline names
    # the ADSP'"'"'s one node -secure; stock'"'"'s library looks for both.
    if [[ -c /dev/fastrpc-adsp-secure ]]; then
        node fastrpc-adsp-secure 0666
        node fastrpc-adsp-secure 0666 fastrpc-adsp
    fi
    [[ -d $dsp ]] && mkdir -p "$R/vendor/dsp" && mount --bind -o ro "$dsp" "$R/vendor/dsp"
    # dma-buf heaps: stock allocates from Qualcomm heaps by name; the system
    # heap stands in for each (the camera context banks are IO-coherent).
    for h in system qcom,system qcom,system-uncached system-uncached qcom,display \
             qcom,camera qcom,camera-uncached qcom,video qcom,ubwcp; do
        node dma_heap/system 0666 "dma_heap/$h"
    done
    mkdir -p "$R/data/vendor/camera" "$R/data/vendor/camera_dump" "$R/data/misc/camera" \
        "$R/data/vendor/camera/persist" "$R/data/vendor/camera/offlinelog"
    chown -R 1047:1006 "$R/data/vendor/camera" "$R/data/vendor/camera_dump" "$R/data/misc/camera"
    # The offline logs of CamX (a folder of text per session, about 6.5 MB
    # each) get a small file system of their own: the CamX recycler turns
    # itself off on a large one ("Disable feature due to file system size"),
    # and in the 8 GB above they were RAM that was never given back (1 GB by
    # the evening of October 19). On 64 MB it recycles, or skips when full.
    # What an older lab left beneath goes first.
    find "$R/data/vendor/camera/offlinelog" -mindepth 1 -delete
    mount -t tmpfs -o size=64m,mode=0777,uid=1047,gid=1006 cam-hal-log "$R/data/vendor/camera/offlinelog" \
        || echo "offline logs stay on the large file system" >&2
    # Properties start afresh: a past run'"'"'s (debug log masks, say) must not
    # outlive it.
    find "$R/properties" -mindepth 1 -delete
    chmod 1777 "$R/properties" "$R/tmp"
    # Stock'"'"'s build properties, as its init loads them (later files win);
    # the lab'"'"'s own follow.
    for prop in system/build.prop system_ext/etc/build.prop vendor/build.prop odm/build.prop; do
        [[ -f $R/$prop ]] || continue
        while IFS== read -r key value; do
            [[ $key =~ ^[A-Za-z0-9_.-]+$ && ${#value} -lt 92 ]] || continue
            printf %s "$value" > "$R/properties/$key"
        done < <(grep -vE "^\s*(#|import|$)" "$R/$prop")
    done
    printf sun > "$R/properties/ro.board.platform"
    printf qcom > "$R/properties/ro.hardware"
    printf 23893 > "$R/properties/ro.boot.prjname"	# stock CPH2655 project
    # The device manifest is per SKU (vendor/etc/vintf/manifest_sun.xml):
    # without it the service managers know no vendor HAL.
    printf sun > "$R/properties/ro.boot.product.vendor.sku"
    # OPLUS shake detection (parks the lenses on drops) reads the gyro through
    # Android'"'"'s sensor service, absent here: its manager crashes without it.
    printf true > "$R/properties/persist.vendor.camera.debug.sds.disable"
    # Result metadata through the result queue (FMQ), as for the cameraserver
    # of Android: the clients read it (cam-hal.h ResultQueue). Inline through
    # binder, about 200 KB a result held slow motion to a quarter of its
    # rate. 4 MB: room for a few slow-motion frames when a client lags (the
    # HAL sends metadata inline itself while the queue lacks room).
    printf 4194304 > "$R/properties/ro.vendor.camera.res.fmq.size"
    # Shared memory (the session'"'"'s message queues) through memfd: mainline has
    # no ashmem.
    printf true > "$R/properties/sys.use_memfd"
    printf 1 > "$R/properties/sys.boot_completed"
    printf 1 > "$R/properties/vendor.oplus.camera.boot_completed"
    for f in "$L"/props/*; do [[ -f $f ]] && cp "$f" "$R/properties/"; done
    # Readers run as other users than the setters (the provider waits on the
    # ready flags of the service managers): the shim writes property files
    # world-readable, as Android'"'"'s properties are.
    ENTER_LIBS=/system/lib64:/system_ext/lib64 "$enter" "$R" /system/bin/servicemanager \
        > "$L/servicemanager.log" 2>&1 &
    ENTER_LIBS=/system/lib64:/system_ext/lib64 "$enter" "$R" /system_ext/bin/hwservicemanager \
        > "$L/hwservicemanager.log" 2>&1 &
    "$enter" "$R" /vendor/bin/vndservicemanager /dev/vndbinder > "$L/vndservicemanager.log" 2>&1 &
    sleep 2
    # Services stock'"'"'s camera libraries look up but the lab does not run,
    # as stubs: libbinder retries a missing one for 5 s per lookup
    # (OPLUS'"'"'s osensemanager, hundreds of times), and OPLUS'"'"'s camera open
    # asks for its charger HAL twice, 5 s each, 0.5 s apart (11 s per open).
    if [[ -f $R/system/bin/stub-services ]]; then
        ENTER_LIBS=/vendor/lib64:/system/lib64 "$enter" "$R" /system/bin/stub-services osensemanager \
            vendor.oplus.hardware.charger.ICharger/default=vendor.oplus.hardware.charger.ICharger \
            > "$L/stub-services.log" 2>&1 &
    fi
    ENTER_UID=1000 ENTER_GID=1003 ENTER_LIBS=/odm/lib64:/vendor/lib64:/vendor/lib64/hw:/system/lib64 "$enter" "$R" \
        /vendor/bin/hw/vendor.qti.hardware.display.allocator-service > "$L/allocator.log" 2>&1 &
    sleep 1
    # As stock'"'"'s init: SYS_NICE (23, real-time threads) and IPC_LOCK (14).
    # OMARCHY_LOG_PRIORITY (Android'"'"'s numbers, 2 verbose) lowers the shim'"'"'s
    # log floor (warnings) for a run.
    # Standard input: a FIFO held open for writing by itself, so a read of it
    # waits forever. OPLUS has a thread read laser focus (ToF) events from a
    # descriptor that stays 0 without the sensor, and loops while read gives
    # 0 bytes: on /dev/null it spun a whole core for as long as the lab ran
    # (and cost 8K video a frame in four).
    rm -f "$L/provider.stdin"
    mkfifo -m 0600 "$L/provider.stdin"
    ENTER_KEEP=OMARCHY_LOG_PRIORITY ENTER_CAPS=14,23 ENTER_PRELOAD=$preload ENTER_UID=1047 ENTER_GID=1006 ENTER_LIBS=/odm/lib64:/vendor/lib64:/vendor/lib64/hw:/vendor/lib64/camera:/system/lib64 \
        "$enter" "$R" /vendor/bin/hw/vendor.qti.camera.provider-service_64 > "$L/provider.log" 2>&1 \
        0<> "$L/provider.stdin" &
    if [[ -n $bridge ]]; then
        mkdir -p "$R/omarchy"
        rm -f "$R/omarchy/camera.sock"
        chown 1047:1006 "$R/omarchy"
        chmod 0755 "$R/omarchy"
        ENTER_KEEP="OMARCHY_LOG_PRIORITY OCAM_STATS" ENTER_UID=1047 ENTER_GID=1006 ENTER_LIBS=/vendor/lib64:/system/lib64 \
            "$enter" "$R" "$bridge" > "$L/bridge.log" 2>&1 &
    fi
    if [[ $secs == 0 ]]; then
        wait -n || true
        echo "lab: a service ended at $(date +%T); the lab ends with it" >> "$L/lab.log"
    else
        sleep "$secs"
    fi
' lab "$R" "$L" "$secs" "$dir/enter-android" "$preload" "$DSP" "$bridge"
