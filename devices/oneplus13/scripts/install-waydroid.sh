#!/bin/sh
# On the OnePlus 13, as root, after installing the waydroid package: adapt it
# to this phone, as devices/pixel7pro/waydroid/install.sh does for the Pixel:
# the network script without xt_CHECKSUM, only the webcams of the camera
# nodes and no framebuffer or debugfs nodes in the container, one launch per
# session start, Android kept running with no window (suspend_action none) and
# no Android navigation bar; then a camera provider for the webcams and
# working shared storage (the vendor overlay).
# Safe to run again; reinstalling the package undoes it.
set -eu

# The kernel has no xt_CHECKSUM (the netfilter modules are the hotspot's,
# kernel/hotspot.config), and waydroid-net.sh's error trap then tears the
# container's network down. The rule only fills in UDP checksums for DHCP
# clients that cannot cope without them; Android's can.
net=/usr/lib/waydroid/data/scripts/waydroid-net.sh
python3 - "$net" <<'EOF'
import sys
p = sys.argv[1]
s = open(p).read()
old = "-j CHECKSUM --checksum-fill\n"
new = "-j CHECKSUM --checksum-fill || true  # omarchy-mobile: no xt_CHECKSUM\n"
if new in s:
    print("waydroid-net.sh already patched")
elif s.count(old) >= 1:
    open(p, "w").write(s.replace(old, new))
    print("waydroid-net.sh patched")
else:
    sys.exit("waydroid-net.sh: the CHECKSUM rule was not found; check the Waydroid version")
EOF

# The Pixel's patches to Waydroid (devices/pixel7pro/waydroid/install.sh,
# where each is explained), the same here:
# lxc.py binds every /dev/video* (the cameras and the video codec), /dev/fb* and
# /sys/kernel/debug into the container. Android has no driver for our camera
# nodes, and the phone's debug files can reach registers that hang the SoC
# (see docs on bus hangs), so leave all three out.
lxc=/usr/lib/waydroid/tools/helpers/lxc.py
python3 - "$lxc" <<'EOF'
import sys
p = sys.argv[1]
s = open(p).read()
cuts = [
    '    for n in glob.glob("/dev/fb*"):\n        make_entry(n)\n',
    '    for n in glob.glob("/dev/video*"):\n        make_entry(n)\n',
    '    make_entry("/sys/kernel/debug", options="rbind,create=dir,optional 0 0")\n',
]
changed = False
for cut in cuts:
    if cut in s:
        s = s.replace(cut, "".join("    # omarchy-mobile: " + l.lstrip() + "\n"
                                   for l in cut.splitlines()), 1)
        changed = True
if changed:
    open(p, "w").write(s)
print("lxc.py patched" if changed else "lxc.py already patched")
EOF
# Android gets the stock camera's two webcams (adapter/webcam,
# op13-webcam-bridge into v4l2loopback /dev/video20 and 21, as on the
# Pixel) for its V4L2 camera HAL, and only those: the container manager
# also opened every /dev/video* to everyone (mode 777) at each start, the
# camera driver's own nodes included.
python3 - "$lxc" /usr/lib/waydroid/tools/actions/container_manager.py <<'EOF'
import sys
lxc, manager = sys.argv[1], sys.argv[2]
s = open(lxc).read()
marker = "    # omarchy-mobile: the camera bridge's webcams\n"
if marker not in s:
    anchor = '    for n in glob.glob("/dev/dma_heap/*"):\n'
    s = s.replace(anchor, marker + '    for n in ("/dev/video20", "/dev/video21"):\n'
                  '        make_entry(n)\n' + anchor, 1)
    open(lxc, "w").write(s)
s = open(manager).read()
old = '        perm_list.extend(glob.glob("/dev/video*"))\n'
if old in s:
    s = s.replace(old, '        perm_list.extend(glob.glob("/dev/video2[01]"))  # omarchy-mobile: the webcams only\n', 1)
    open(manager, "w").write(s)
print("webcams passed to Android")
EOF
# A session started by `waydroid app launch` keeps that launch as its
# "Android is ready" callback and ran it at every ready, so each time
# Android restarted (a crash) the first app opened again by itself, over
# whatever was in front. Only the first ready launches it now.
users=/usr/lib/waydroid/tools/services/user_manager.py
python3 - "$users" <<'EOF'
import sys
p = sys.argv[1]
s = open(p).read()
old = "        if unlocked_cb:\n            unlocked_cb()\n"
new = ("        # omarchy-mobile: the launch that started the session runs once.\n"
       "        nonlocal unlocked_cb\n"
       "        if unlocked_cb:\n"
       "            callback, unlocked_cb = unlocked_cb, None\n"
       "            callback()\n")
if old in s:
    open(p, "w").write(s.replace(old, new, 1))
    print("user_manager.py patched")
elif new in s:
    print("user_manager.py already patched")
else:
    sys.exit("user_manager.py: the ready callback was not found; check the Waydroid version")
EOF

# Android asks to suspend once none of its windows show, and Waydroid then
# freezes the container (or stops the session with suspend_action = stop),
# so messaging apps receive nothing in the background. suspend_action = none
# leaves Android running: it dozes by itself, and its notifications reach
# the shell through Waydroid's notification bridge.
hardware=/usr/lib/waydroid/tools/services/hardware_manager.py
python3 - "$hardware" <<'EOF'
import sys
p = sys.argv[1]
s = open(p).read()
old = ('        if cfg["waydroid"]["suspend_action"] == "stop":\n'
       '            tools.actions.session_manager.stop(args)\n')
new = ('        # omarchy-mobile: "none" keeps Android running (background apps).\n'
       '        if cfg["waydroid"]["suspend_action"] == "none":\n'
       '            return\n' + old)
if new in s:
    print("hardware_manager.py already patched")
elif old in s:
    open(p, "w").write(s.replace(old, new, 1))
    print("hardware_manager.py patched")
else:
    sys.exit("hardware_manager.py: the suspend action was not found; check the Waydroid version")
EOF

# In single-window mode (waydroid-container.sh) an app launch sets Android's
# policy to hide only the status bar, so Android's navigation bar (a back
# arrow) took the bottom of every app, under the shell's own gestures. Hide
# both, as in multi-window mode.
apps=/usr/lib/waydroid/tools/actions/app_manager.py
python3 - "$apps" <<'EOF'
import sys
p = sys.argv[1]
s = open(p).read()
old = '"policy_control", "immersive.status=*")'
new = '"policy_control", "immersive.full=*")  # omarchy-mobile'
if old in s:
    open(p, "w").write(s.replace(old, new))
    print("app_manager.py patched")
elif new in s:
    print("app_manager.py already patched")
else:
    sys.exit("app_manager.py: the immersive policy was not found; check the Waydroid version")
EOF

# Android's cameras: AOSP's external camera provider built as a 64-bit
# vendor service for the two webcams (adapter/waydroid-camera,
# scripts/build-waydroid-camera.sh), from /opt/oneplus13-waydroid-camera into
# Waydroid's vendor overlay; the image has no provider Oryon can run.
overlay=/var/lib/waydroid/overlay/vendor
camera=/opt/oneplus13-waydroid-camera
if [ -f "$camera/SHA256SUMS" ]; then
    (cd "$camera" && sha256sum --quiet -c SHA256SUMS)
    (cd "$camera" && find vendor -type f) | while read -r f; do
        case $f in
            vendor/bin/*) mode=755 ;;
            *) mode=644 ;;
        esac
        install -D -m "$mode" "$camera/$f" "/var/lib/waydroid/overlay/$f"
    done
    echo "camera provider installed"
fi

# Android's shared storage (/sdcard, photos, downloads): MediaProvider asks
# for the codec list when it starts, and Android 13 always looks for an OMX
# codec store, waiting for as long as the vendor manifest declares one. The
# arm64_only image declares android.hardware.media.omx but has no 64-bit
# service for it, so MediaProvider hung, the storage was never mounted and
# apps could not save a photo. The manifest goes into the overlay without
# that entry, and Codec2 (Android's own software codecs) is used for
# everything (debug.stagefright.ccodec 4, set below; Waydroid's tools set 0,
# OMX only, when the host has no gralloc).
vendor_img=/etc/waydroid-extra/images/vendor.img
if [ -f "$vendor_img" ]; then
    mnt=$(mktemp -d)
    mount -o ro,loop "$vendor_img" "$mnt"
    python3 - "$mnt/etc/vintf/manifest.xml" "$overlay/etc/vintf/manifest.xml" <<'EOF'
import os, re, sys
src, dst = sys.argv[1], sys.argv[2]
s = open(src).read()
omx = re.compile(r'\n[ \t]*<hal format="hidl">\s*<name>android\.hardware\.media\.omx</name>'
                 r'.*?</hal>', re.S)
s, n = omx.subn('', s)
if n != 1:
    sys.exit("vendor manifest: no single media.omx entry; check the vendor image")
os.makedirs(os.path.dirname(dst), exist_ok=True)
open(dst, 'w').write(s)
print("vendor manifest without media.omx in the overlay")
EOF
    umount "$mnt"
    rmdir "$mnt"
fi

# Waydroid's configuration (after `waydroid init`): Android keeps running with
# no window (above), and it renders on the GPU with Mesa 26.2.3 built for
# Android (scripts/build-waydroid-mesa.sh, installed in
# /opt/oneplus13-waydroid-mesa) through waydroid-render.sh, which also keeps
# Android's buffers linear for the desktop. The vendor image's own Mesa
# 26.0.8 hangs this GPU, so without that set Android renders on the CPU
# (llvmpipe); Mesa reads these Android properties as its environment.
cfg=/var/lib/waydroid/waydroid.cfg
render=/usr/local/lib/omarchy-mobile/oneplus13/waydroid-render.sh
if [ -f "$cfg" ]; then
    python3 - "$cfg" <<'EOF'
import configparser, sys
p = sys.argv[1]
c = configparser.ConfigParser()
c.optionxform = str
c.read(p)
c['waydroid']['suspend_action'] = 'none'
if not c.has_section('properties'):
    c.add_section('properties')
props = c['properties']
props['mesa.libgl.always.software'] = 'true'
props['mesa.fd.mesa.debug'] = 'noubwc,notile'
props['debug.mesa.fd.mesa.debug'] = 'noubwc,notile'
props['debug.stagefright.ccodec'] = '4'
with open(p, 'w') as f:
    c.write(f)
print('waydroid.cfg set')
EOF
    if [ -x "$render" ] && [ -f /opt/oneplus13-waydroid-mesa/gpu/SHA256SUMS ]; then
        "$render" gpu
    else
        waydroid upgrade -o > /dev/null
    fi
fi
sync
