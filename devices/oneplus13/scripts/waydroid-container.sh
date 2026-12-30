#!/bin/sh
# On the OnePlus 13, as root: start or stop Waydroid's container manager.
#   waydroid-container.sh start|stop|status
#   waydroid-container.sh watch (started with the manager)
#   waydroid-container.sh autostart (started with the manager: Android's
#     session too, when the desktop's account has androidBackground on)
# The Android session itself is then `waydroid session start` in the desktop
# session (root here), or an Android app's launch. The Pixel's devices/pixel7pro/waydroid/waydroid-container.sh
# explains each step; the differences here:
# - the modules come from the private module tree (modprobe -d), loaded by
#   name: there is no /lib/modules for this kernel, on purpose (nothing
#   loads on demand, so the modem and IPA modules never autoload);
# - the kernel has no nf_tables, so Waydroid's network script takes legacy
#   iptables (as the hotspot does);
# - the initramfs keeps the Arch root at /run/arch as on the Pixel, so the
#   manager runs where that root is moved onto / (LXC's pivot_root otherwise
#   leaves Android's paths under /run/arch).
set -eu
busybox=/proc/1/root/bin/busybox
manager='^/usr/bin/python3 /usr/bin/waydroid container'
modules=/opt/oneplus13-audio/root
# The desktop's account (as session-user.sh, which is bash): Android's session
# and its windows are its; without /etc/omarchy-mobile/session, root's.
session_user=root
[ -f /etc/omarchy-mobile/session ] &&
    session_user=$(sed -n 's/^user=\([a-z_][a-z0-9_-]*\)$/\1/p' /etc/omarchy-mobile/session | head -1)
id "${session_user:-root}" > /dev/null 2>&1 || session_user=root
session_uid=$(id -u "$session_user")
session_gid=$(id -g "$session_user")
session_home=$(getent passwd "$session_user" | cut -d: -f6)
session_runtime=/run/user/$session_uid
# The container's bridge and storage, the host's NAT for it, and the tables,
# matches and targets Android's netd restores rules into when it starts (it
# exits if one is missing, and nothing loads modules on demand here). Built
# from kernel/hotspot.config and kernel/waydroid.config.
wanted='bridge veth overlay fuse iptable_filter iptable_nat iptable_mangle iptable_raw
        ip6_tables ip6table_filter ip6table_mangle ip6table_raw ip6table_nat
        ipt_REJECT ip6t_REJECT ip6t_ipv6header xt_MASQUERADE xt_tcpudp xt_conntrack
        xt_state xt_addrtype xt_mark xt_comment xt_multiport xt_TCPMSS xt_CHECKSUM
        xt_CT xt_owner xt_bpf xt_quota xt_IDLETIMER xt_limit xt_length xt_pkttype
        xt_u32 xt_iprange xt_mac xt_hl xt_helper xt_statistic xt_time'

case "${1:-}" in
start)
    if pgrep -f "$manager" > /dev/null; then
        echo 'container manager already running'
        exit 0
    fi
    mountpoint -q /sys/fs/cgroup || mount -t cgroup2 cgroup2 /sys/fs/cgroup
    mkdir -p /dev/binderfs
    mountpoint -q /dev/binderfs || mount -t binder binder /dev/binderfs
    # Waydroid's binder nodes, made here in this binderfs and linked into
    # /dev. The kernel makes no default nodes (CONFIG_ANDROID_BINDER_DEVICES
    # is empty), and when Waydroid makes them itself it mounts a binderfs of
    # its own in the manager's namespace: Android then ran there while the
    # session's tools on this side waited for its service manager for good
    # ("Waiting for binder Service Manager", as on the Pixel on October 6).
    python3 - <<'PY'
import fcntl, struct
from contextlib import suppress
BINDER_CTL_ADD = (3 << 30) | (264 << 16) | (98 << 8) | 1   # _IOWR('b', 1, 264)
with open('/dev/binderfs/binder-control', 'rb') as control:
    for node in ('anbox-binder', 'anbox-vndbinder', 'anbox-hwbinder'):
        with suppress(FileExistsError):
            fcntl.ioctl(control.fileno(), BINDER_CTL_ADD, struct.pack('256sII', node.encode(), 0, 0))
PY
    for node in anbox-binder anbox-vndbinder anbox-hwbinder; do
        chmod 666 "/dev/binderfs/$node"
        ln -sfn "binderfs/$node" "/dev/$node"
    done
    for m in $wanted; do
        [ -d "/sys/module/$m" ] || modprobe -d "$modules" "$m" 2> /dev/null ||
            echo "module $m did not load" >&2
    done
    # The system bus learns Waydroid's policy (installed after it started).
    dbus-send --system --type=method_call --dest=org.freedesktop.DBus / \
        org.freedesktop.DBus.ReloadConfig 2> /dev/null || true
    setsid -f "$busybox" chroot /proc/1/root /bin/busybox unshare -m /bin/busybox sh -c \
        'B=/bin/busybox; $B mount --make-rprivate / && cd /run/arch && $B mount --move . / &&
         exec $B chroot . /usr/bin/python3 /usr/bin/waydroid container start' \
        > /var/log/waydroid-container.log 2>&1 < /dev/null
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        if pgrep -f "$manager" > /dev/null; then
            setsid -f "$0" watch >> /var/log/waydroid-container.log 2>&1 < /dev/null
            setsid -f "$0" autostart >> /var/log/waydroid-container.log 2>&1 < /dev/null
            echo 'container manager started'
            exit 0
        fi
        sleep 1
    done
    echo 'container manager did not start; see /var/log/waydroid-container.log' >&2
    exit 1
    ;;
watch)
    # The Pixel's watcher (devices/pixel7pro/waydroid/waydroid-container.sh,
    # where each step is explained), for root's session here: single-window
    # mode, density and time zone, the keyboard bridge, photos for Android's
    # pickers, Android asleep or awake as the shell asks, replies and media
    # buttons, and a stopped session after Android restarts.
    # Android runs in Waydroid's single-window mode: each app it shows gets
    # a window of its own (app ID waydroid.PACKAGE), but only the app in
    # front of Android is live; the others keep a picture of their last frame
    # and are in Android's background, as on a phone, so they notify. (In
    # multi-window mode every Android window stayed "on screen" to Android:
    # WhatsApp parked with a chat open neither notified nor held back read
    # receipts, October 6.) Focusing an app's window brings it to the front
    # in Android (the hwcomposer's setFocusedTask).
    #
    # The watcher also keeps Android's density at the shell's scale (3x, 480
    # dpi) and its time zone at the phone's, passes the keyboard bridge's
    # shown/hidden to the shell ($run/android-keyboard), and puts Android's
    # screen to sleep or wakes it as the shell asks ($run/android-power,
    # "awake" while an Android app is in front of a lit screen, else
    # "asleep"), so Android apps are in the background and Android dozes
    # while its apps are out of sight. The same FIFO carries replies typed
    # in the notification shade to the bridge's ReplyReceiver. It waits on
    # LXC's monitor, Android's log and that FIFO, so it costs no wakeups.
    set +e
    pgrep -f "^/bin/sh $0 watch" | grep -v "^$$\$" | grep -q . && exit 0
    lxc='-P /var/lib/waydroid/lxc -n waydroid'
    in_android() { timeout 10 lxc-attach $lxc --clear-env -- "$@"; }
    # Android sees root's binder calls here as uid 1000 (system), and its
    # settings and input-method shell commands accept only root or the shell
    # (settings put failed with a NullPointerException, ime with "non-shell
    # users"), so those run as the shell user (2000).
    in_shell() { timeout 10 lxc-attach $lxc --clear-env -u 2000 -g 2000 -- "$@"; }
    run=$session_runtime/omarchy-mobile
    # The phone's photos and videos for Android apps' pickers (WhatsApp,
    # Signal): each file under ~/Pictures and ~/Videos hard-linked into
    # Android's Pictures/Phone and Movies/Phone. It is the same file system,
    # so nothing is copied, and links whose file is gone go too. (A bind
    # mount there stayed invisible: Android's media provider works in a mount
    # namespace of its own.) Then Android's media index scans its storage in
    # the background. `content` is an app_process tool: it needs the paths
    # and zygote's class path that lxc-attach's clear environment lacks.
    share_photos() {
        share_folder "$session_home/Pictures" "$session_home/.local/share/waydroid/data/media/0/Pictures/Phone"
        share_folder "$session_home/Videos" "$session_home/.local/share/waydroid/data/media/0/Movies/Phone"
    }
    share_folder() {
        src=$1
        dst=$2
        [ -d "$src" ] && [ -d "${dst%/*}" ] || return 0
        owner=$(stat -c %u:%g "${dst%/*}")
        (cd "$src" && find . -type d) | while read -r d; do
            mkdir -p "$dst/$d" && chown "$owner" "$dst/$d" && chmod 2770 "$dst/$d"
        done
        (cd "$src" && find . -type f) | while read -r f; do
            [ "$src/$f" -ef "$dst/$f" ] || ln -f "$src/$f" "$dst/$f"
        done
        (cd "$dst" && find . -type f) | while read -r f; do
            [ -e "$src/$f" ] || rm -f "$dst/$f"
        done
    }
    media_scan() {
        share_photos
        timeout 120 lxc-attach $lxc --clear-env -- /system/bin/sh -c '
            export PATH=/system/bin:/apex/com.android.art/bin:/apex/com.android.runtime/bin
            export ANDROID_DATA=/data ANDROID_ROOT=/system ANDROID_ART_ROOT=/apex/com.android.art
            export ANDROID_I18N_ROOT=/apex/com.android.i18n ANDROID_TZDATA_ROOT=/apex/com.android.tzdata
            export BOOTCLASSPATH=$(tr "\0" "\n" < /proc/$(pidof zygote64)/environ | sed -n "s/^BOOTCLASSPATH=//p")
            content call --uri content://media --method scan_volume --arg external_primary' \
            < /dev/null > /dev/null 2>&1 &
    }
    last_scan=0
    power_requests() {
        fifo=$run/android-power
        while :; do
            mkdir -p "$run" && chown "$session_uid:$session_gid" "$run"
            if [ ! -p "$fifo" ]; then
                rm -f "$fifo"
                mkfifo -m 600 "$fifo"
            fi
            chown "$session_uid:$session_gid" "$fifo"
            # Blocks until the shell writes; a writer closing ends the loop.
            # lxc-attach gets /dev/null for input: it hands its input to the
            # container's root (fchown), and with the FIFO there the shell
            # could no longer write to it.
            while read -r want package title text; do
                case $want in
                # An Android app in front: photos taken since the last scan
                # show in its pickers (at most a scan a minute).
                awake)
                    in_android /system/bin/input keyevent KEYCODE_WAKEUP < /dev/null
                    now=$(date +%s)
                    if [ $((now - last_scan)) -ge 60 ]; then
                        media_scan
                        last_scan=$now
                    fi
                    ;;
                # Android's screen-off black (ColorFade) is drawn into the
                # window of the app in front of it: the keyboard bridge's
                # blank SleepActivity goes in front first, so Waydroid keeps
                # the app's window at its last frame.
                asleep)
                    in_android /system/bin/am start -W --activity-no-animation \
                        -n org.omarchy.mobile.keyboard/.SleepActivity < /dev/null > /dev/null
                    sleep 0.3
                    in_android /system/bin/input keyevent KEYCODE_SLEEP < /dev/null
                    ;;
                # An Android app with its keyboard up left the screen: close
                # the keyboard bridge only (HideReceiver), so the app draws
                # itself at full height for the switcher.
                hide-keyboard)
                    in_android /system/bin/am broadcast -n org.omarchy.mobile.keyboard/.HideReceiver \
                        < /dev/null > /dev/null
                    ;;
                # A reply from the shade: "reply PACKAGE TITLE TEXT", the
                # last two UTF-8 in base64 (keyboard-bridge's ReplyReceiver).
                reply)
                    echo "$package" | grep -qE '^[A-Za-z0-9_.]+$' || continue
                    echo "$title$text" | grep -qE '^[A-Za-z0-9+/=]*$' || continue
                    in_android /system/bin/am broadcast -n org.omarchy.mobile.keyboard/.ReplyReceiver \
                        --es package "$package" --es title64 "$title" --es text64 "$text" < /dev/null > /dev/null
                    ;;
                # A notification dismissed in the shade: gone from Android
                # too, or Waydroid's bridge shows it again when Android starts.
                dismiss)
                    echo "$package" | grep -qE '^[A-Za-z0-9_.]+$' || continue
                    echo "$title" | grep -qE '^[A-Za-z0-9+/=]+$' || continue
                    in_android /system/bin/am broadcast -n org.omarchy.mobile.keyboard/.ReplyReceiver \
                        --es op dismiss --es package "$package" --es title64 "$title" < /dev/null > /dev/null
                    ;;
                # The media card's buttons, from omarchy-mobile-android-media:
                # "media CMD [POSITION_MS]" (keyboard-bridge's MediaReceiver).
                media)
                    case $package in play|pause|toggle|next|previous|seek|test|test-end) ;; *) continue ;; esac
                    echo "${title:--1}" | grep -qE '^(-1|[0-9]+)$' || continue
                    in_android /system/bin/am broadcast -n org.omarchy.mobile.keyboard/.MediaReceiver \
                        --es cmd "$package" --el position "${title:--1}" < /dev/null > /dev/null
                    ;;
                esac
            done < "$fifo"
        done
    }
    keyboard_state() {
        # Written in place: Quickshell's file watch does not follow a rename.
        [ -f "$run/android-keyboard" ] || { : > "$run/android-keyboard"; chown "$session_uid:$session_gid" "$run/android-keyboard"; }
        printf '%s\n' "$1" > "$run/android-keyboard"
    }
    # The focused Android field, as the keyboard bridge logs it (its
    # purpose, the text before the cursor, Android's own answer for a
    # capital), for the phone's keyboard: capitals and corrections there.
    field_state() {
        [ -f "$run/android-field" ] || { : > "$run/android-field"; chown "$session_uid:$session_gid" "$run/android-field"; chmod 600 "$run/android-field"; }
        printf '%s\n' "$1" > "$run/android-field"
    }
    # What Android plays (keyboard-bridge's MediaBridge logs it as JSON) for
    # omarchy-mobile-android-media, the MPRIS player the media card shows;
    # its artwork copied out of the bridge's files as the session's user.
    media_art=0
    media_state() {
        [ -f "$run/android-media.json" ] || { : > "$run/android-media.json"; chown "$session_uid:$session_gid" "$run/android-media.json"; }
        art=$(printf '%s' "$1" | sed -n 's/.*"art":\([0-9][0-9]*\).*/\1/p')
        if [ -n "$art" ] && [ "$art" != 0 ] && [ "$art" != "$media_art" ]; then
            cp "$session_home/.local/share/waydroid/data/data/org.omarchy.mobile.keyboard/files/media-art.png" \
                "$run/android-media-art.png" 2> /dev/null && chown "$session_uid:$session_gid" "$run/android-media-art.png"
            media_art=$art
        fi
        printf '%s\n' "$1" > "$run/android-media.json"
    }
    # Android's system server starting again inside a running container (its
    # watchdog killed it, or it crashed) leaves Waydroid half alive: no app
    # gets a window any more, each `waydroid app launch` waits on the old
    # binder for good (October 7), and once Android had no network after it
    # (October 6). The session stops instead, so the next Android app opened
    # from the shell starts it afresh, and a notification says why. The log
    # is followed from after boot, so the first system server is never seen:
    # any start it shows is a restart.
    as_user() {
        set -- env HOME="$session_home" USER="$session_user" XDG_RUNTIME_DIR="$session_runtime" \
            WAYLAND_DISPLAY=wayland-1 DBUS_SESSION_BUS_ADDRESS=unix:path="$session_runtime/bus" "$@"
        [ "$session_uid" = 0 ] ||
            set -- setpriv --reuid="$session_uid" --regid="$session_gid" --init-groups "$@"
        "$@" < /dev/null > /dev/null 2>&1
    }
    android_restarted() {
        echo "$(date '+%F %T') Android's system server restarted: session stopped" >&2
        as_user gdbus call --session --dest org.freedesktop.Notifications \
            --object-path /org/freedesktop/Notifications --method org.freedesktop.Notifications.Notify -- \
            Android 0 dialog-warning 'Android restarted' \
            'Android stopped after a fault. Open an Android app to start it again.' '[]' '{}' -1
        as_user timeout 60 waydroid session stop
    }
    while pgrep -f "$manager" > /dev/null; do
        lxc-wait $lxc -s RUNNING -t 600 || continue
        for _ in $(seq 150); do
            [ "$(in_android /system/bin/getprop sys.boot_completed 2> /dev/null)" = 1 ] && break
            sleep 2
        done
        in_android /system/bin/setprop persist.waydroid.multi_windows false
        in_android /system/bin/setprop persist.sys.timezone "$(readlink /etc/localtime | sed 's#.*/zoneinfo/##')"
        in_android /system/bin/wm density 480
        # The keyboard bridge's height in dp: the phone keyboard's keys plus
        # its suggestion strip (44) and navigation gap (24), as keyboard/shell.qml.
        keyboard=$(python3 -c '
import json, sys
try: h = json.load(open(sys.argv[1]))["device"]["keyboardHeight"]
except Exception: h = 280
print((h if isinstance(h, int) and 160 <= h <= 500 else 280) + 68)' \
            "$session_home/.local/state/omarchy-mobile/palette.json")
        in_shell /system/bin/cmd settings put global omarchy_keyboard_height "$keyboard"
        # The keyboard bridge's reply listener (replies from the shade) needs
        # notification access.
        in_shell /system/bin/cmd input_method ime enable org.omarchy.mobile.keyboard/.BridgeIme > /dev/null 2>&1
        in_shell /system/bin/cmd input_method ime set org.omarchy.mobile.keyboard/.BridgeIme > /dev/null 2>&1
        in_shell /system/bin/cmd notification allow_listener \
            org.omarchy.mobile.keyboard/org.omarchy.mobile.keyboard.ReplyService > /dev/null 2>&1
        # microG (Cloud Messaging) holds the one push connection for every
        # app; Android's battery saving must leave it alone while it dozes.
        in_android /system/bin/sh -c 'pm path com.google.android.gms > /dev/null &&
            dumpsys deviceidle whitelist +com.google.android.gms > /dev/null'
        mkdir -p "$run" && chown "$session_uid:$session_gid" "$run"
        keyboard_state hidden
        field_state '{"on":false}'
        media_scan
        power_requests &
        power=$!
        lxc-attach $lxc --clear-env -- /system/bin/logcat -T 1 -s OmarchyKeyboard:I OmarchyMedia:I SystemServer:I |
        while read -r line; do
            case $line in
            # First: a field's text may say "shown" or "hidden".
            *'OmarchyKeyboard: field {'*) field_state "${line#*OmarchyKeyboard: field }" ;;
            *OmarchyKeyboard*shown*) keyboard_state shown ;;
            *OmarchyKeyboard*hidden*) keyboard_state hidden ;;
            *'OmarchyMedia: {'*) media_state "${line#*OmarchyMedia: }" ;;
            *'SystemServer: Entered the Android system server'*) android_restarted ;;
            esac
        done
        # logcat ended: the container stopped.
        kill "$power" 2> /dev/null
        keyboard_state hidden
        field_state '{"on":false}'
        media_state '{"state":"none"}'
        sleep 2
    done
    ;;
stop)
    lxc-stop -P /var/lib/waydroid/lxc -n waydroid -k 2> /dev/null || true
    pkill -f "$manager" || true
    pkill -f "^/bin/sh $0 watch" || true
    echo 'container manager stopped'
    ;;
autostart)
    # Android with the desktop (prefs.json androidBackground, Settings →
    # Apps): its messengers (WhatsApp, Signal) then get their messages,
    # through microG's push connection, without an app opened first; the
    # sleep adapter keeps that connection over mobile data while the phone
    # sleeps. Once the desktop's shell is up and the boot's startups have
    # had a minute, the session starts as the shell's account with the
    # shell's environment (as /root/op13-dev/as-desktop.sh). Android's screen
    # then sleeps until one of its apps is in front.
    prefs=$session_home/.config/omarchy-mobile/prefs.json
    python3 -c 'import json, sys; sys.exit(0 if json.load(open(sys.argv[1])).get("androidBackground") is True else 1)' \
        "$prefs" 2> /dev/null || exit 0
    shell_pat='^(/usr/bin/)?quickshell -n -d -p /[^ ]*/\.config/quickshell/omarchy-mobile/shell\.qml$'
    for _ in $(seq 1 60); do
        shell=$(pgrep -f "$shell_pat" | head -1)
        [ -n "$shell" ] && break
        sleep 5
    done
    [ -n "$shell" ] || { echo 'autostart: no desktop shell; Android not started' >&2; exit 0; }
    sleep 60
    lxc-info -P /var/lib/waydroid/lxc -n waydroid -s 2> /dev/null | grep -q RUNNING && exit 0
    env=$(tr '\0' '\n' < /proc/"$shell"/environ | grep -E '^[A-Za-z_][A-Za-z0-9_]*=' | grep -vE '^(PWD|OLDPWD|SHLVL|_)=')
    echo "autostart: starting Android's session ($(date +%T))"
    # shellcheck disable=SC2086
    setsid -f env -i $env setpriv --reuid="$session_uid" --regid="$session_gid" --init-groups \
        waydroid session start > /dev/null 2>&1 < /dev/null
    # Android boots awake, and the shell asks it to sleep only when one of
    # its apps leaves the screen: put it to sleep once booted, unless an app
    # of its is already in front (launched meanwhile; the shell then asks).
    for _ in $(seq 1 60); do
        lxc-attach -P /var/lib/waydroid/lxc -n waydroid --clear-env -- /system/bin/getprop sys.boot_completed \
            2> /dev/null | grep -q 1 && break
        sleep 3
    done
    sleep 5
    # shellcheck disable=SC2086
    front=$(env -i $env setpriv --reuid="$session_uid" --regid="$session_gid" --init-groups \
        hyprctl activewindow -j 2> /dev/null | python3 -c 'import json, sys; print(json.load(sys.stdin).get("class", ""))' 2> /dev/null)
    case $front in
    waydroid.*) ;;
    *)
        fifo=$session_runtime/omarchy-mobile/android-power
        [ -p "$fifo" ] && timeout 2 sh -c 'printf "asleep\n" > "$1"' power "$fifo" &&
            echo "autostart: Android booted, asleep until one of its apps is in front"
        ;;
    esac
    ;;
status)
    pgrep -f "$manager" > /dev/null && echo 'container manager running' || echo 'container manager stopped'
    lxc-info -P /var/lib/waydroid/lxc -n waydroid -s 2> /dev/null || true
    ;;
*)
    echo 'usage: waydroid-container.sh start|stop|status|watch|autostart' >&2
    exit 2
    ;;
esac
