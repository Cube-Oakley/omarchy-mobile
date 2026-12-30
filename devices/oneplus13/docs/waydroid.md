# Waydroid on the OnePlus 13 (October 15)

**Status (10:40): Android runs, on the GPU.** Image 86 (probe21) is
installed in boot_a and the container manager starts with the session.
Android 13 boots in about 35 s, its network is validated, and Android apps
open as windows of their own (`waydroid app launch`, class
`waydroid.PACKAGE`) with the Pixel's watcher (density, time zone, keyboard
bridge, notifications). Since 10:40 it renders on the Adreno 830 with Mesa
26.2.3 built for Android (below), a tenth of the CPU time llvmpipe took.
Signal, WhatsApp and microG are installed; registering them is the owner's.

### probe21: the kernel Android needs

`kernel/android-container.config` (PSI, policy routing for IPv4 and IPv6,
netfilter netlink log and queue, conntrack marks, CONNMARK, NFLOG, the socket
match, BPF classifier and action, UDP diag, SOCK_DESTROY; checked against the
Pixel's kernel) with `hotspot.config` and `waydroid.config` on image 83's tree
(`out/linux-op13-p21`), release `7.3.0-rc2-omarchy-oneplus13-probe21`. Those
options change core structures, so every module was rebuilt with it and
installed beside probe20's, which image 83 keeps using:
`scripts/build-release-packages.sh` packages the full module tree (the audio
package's `root/lib/modules/RELEASE`, with the out-of-tree modules in
`extra/`), each flat package's `RELEASE/` folder (Wi-Fi, Bluetooth, haptics,
modem, sensors, thermal, RTC) and the built-in initramfs's modules. The
patched Wi-Fi and Bluetooth modules are rebuilt from their patched copies
(found by matching each installed module's SHA-256 against every build
output: `srcversion` is empty for most of them). The start scripts and
`rtc-clock.py` take a release's own folder when there is one. On probe21
(RAM boot, `out/native-p21/image`, `894728d2...`): display, touch, Wi-Fi,
Bluetooth, mobile data with IMS, audio, the four cameras, sensors,
fingerprint, NFC, haptics, video decode, thermal guards and the RTC all came
up.

### Two more fixes on the way

- Waydroid made its binder nodes itself in a binderfs of its own, in the
  manager's namespace, so `waydroid app launch` here waited for Android's
  service manager for good. `waydroid-container.sh` now makes the
  `anbox-*` nodes in this binderfs and links them into `/dev` first.
- Android's windows showed stripes: the allocator (minigbm on the msm render
  node) gave tiled, compressed (UBWC) buffers that llvmpipe writes as linear.
  `mesa.fd.mesa.debug = noubwc,notile` in `waydroid.cfg` makes them linear.

## Before probe21

The Pixel 7 Pro runs Android apps (Signal, WhatsApp) in Waydroid
(`devices/pixel7pro/waydroid/`). The OnePlus 13 gets most of the way with the
same pieces, but Android does not finish booting yet: it needs kernel options
our image does not have. Nothing starts Waydroid on its own.

## What is in place

- **Packages:** `waydroid` 1.6.3, `lxc` 7.0.0, `python-gbinder`, `libgbinder`,
  `libglibutil`, `python-dbus`, `rsync`, `wget`, from the official Arch Linux
  ARM mirror over Wi-Fi. The phone's package database is from September 25 and
  several files were gone from the mirror, so the current versions were
  resolved in a throwaway copy of the database (`pacman --dbpath /tmp/pacdb
  -Sy`) and installed with `pacman -U`; nothing installed was upgraded.
  `perl` and `gtk3` were marked as provided (`--assume-installed`): the
  command line needs neither (gtk3 is for Waydroid's first-launch window).
- **Images:** Android 13 (LineageOS 20, 2026-09-27) VANILLA system and MAINLINE
  vendor, **`waydroid_arm64_only`**: the Snapdragon 8 Elite's Oryon cores have
  no AArch32, so the Pixel's arm64 images (with 32-bit parts) stop at once,
  `boringssl_self_test32` failing with "Exec format error" and its
  `reboot_on_failure`. Downloaded on the laptop and checked against the OTA
  index's SHA-256 ids; on the phone in `/etc/waydroid-extra/images`.
- **`scripts/waydroid-container.sh`** (`/usr/local/lib/omarchy-mobile/oneplus13/`):
  the Pixel's launcher for this phone. The initramfs keeps the Arch root at
  `/run/arch` here too, so the container manager runs where that root is
  moved onto `/`. Modules load by name from the private tree (`modprobe -d`),
  as there is no `/lib/modules` for this kernel on purpose.
- **`scripts/install-waydroid.sh`:** makes Waydroid's network script tolerate
  a missing `CHECKSUM` target.
- **Netfilter modules for Android's netd:** `kernel/waydroid.config` on top of
  `kernel/hotspot.config` in `out/linux-op13-nat`, modules only (no `=y`
  option added, checked with `olddefconfig`). 22 new modules (raw tables,
  IPv6 NAT and REJECT, owner, BPF, quota, IDLETIMER, CT, CHECKSUM and the
  common matches) in the private module tree with their SHA-256 sums; the 30
  already there rebuilt byte-identical. The socket match needs symbols this
  kernel does not export and was left out.
- **Vendor overlay** (`/var/lib/waydroid/overlay/vendor/lib64/`, the images
  untouched):
  - `scripts/patch-waydroid-mesa-a830.py`: Mesa 26.0.8 in the vendor image
    lists the A830 only as exactly 0x44050000, and this GPU reports
    0xe844050001 (patch 1, fuse 0xe8), so Android's EGL had no screen. The
    row becomes 0xffff44050001, as in the host's Mesa 26.2.3, whose two A830
    rows share one device info.
  - `scripts/patch-waydroid-hwc-threadpool.py`, on top of the Pixel's
    `patch-hwc-hotplug.py` (the hwcomposer is byte-identical): the composer
    aborted at every start ("Binder threadpool cannot be shrunk after
    starting"). Its binder thread sizes the HIDL pool after the main thread
    has started it, a race the Pixel's slower cores lose the other way; the
    call is now a NOP.
  - **Cameras** (October 17): AOSP's external camera provider built as a
    64-bit vendor service (`adapter/waydroid-camera`,
    `scripts/build-waydroid-camera.sh`) for the stock camera's two webcams;
    `install-waydroid.sh` copies it from `/opt/oneplus13-waydroid-camera`.
    Aperture previews and saves photos from the back and the front camera.
  - **Shared storage** (October 17): `/sdcard` was never mounted, so no app
    could save to the gallery. MediaProvider asks for the codec list when it
    starts; Android 13 always looks for an OMX codec store and waits as long
    as the vendor manifest declares one, and the arm64_only image declares
    `android.hardware.media.omx` with no 64-bit service behind it.
    MediaProvider's storage service hung (an ANR every 20 s) and vold never
    mounted the emulated volume. `install-waydroid.sh` puts the image's
    `etc/vintf/manifest.xml` into the overlay without that entry and sets
    `debug.stagefright.ccodec` to 4 in `waydroid.cfg` (Waydroid's tools set 0,
    OMX codecs only, when the host has no gralloc HAL), so Android's Codec2
    software codecs serve every app.

## Findings

- **Android on the GPU hangs the GPU, through Android's own Mesa.** The
  vendor image's Mesa 26.0.8 lists the A830 only as a placeholder ("Totally
  fake, just to get cffdump to work" in its `freedreno_devices.py`): no
  a8xx_gen1 cache and VPC buffer sizes, a 64-pixel tile alignment instead of
  96, none of the A8xx magic registers. The chip-id patch above points this
  GPU at that entry. Retested October 15 on a RAM-booted test kernel with a
  hang dump: SurfaceFlinger's RenderEngine submits (one 128x128 GMEM pass, its
  resolve and the end-of-pass sample count, about 400 command words) hang the
  GPU at once, 19 recoveries in the first 100 s; with Mesa 26.2.3, whose A830
  entry is real, the desktop and 8 GL clients run clean. The first time
  (before probe21) this left SurfaceFlinger stuck in `msm_gem_close` and the
  container unstoppable.
- **Android renders on the GPU with Mesa 26.2.3 (October 15).**
  `scripts/build-waydroid-mesa.sh` builds the host's Mesa with the Android
  NDK (r28c, API 33, Mesa's Android stubs, no LLVM) under the vendor's
  library names: freedreno for EGL, GL ES 1/2 and GBM, turnip for Vulkan.
  libdrm resolves to the vendor's (all 28 functions used are there) and
  libc++ is linked in. `scripts/waydroid-render.sh gpu|cpu` puts that set
  (`/opt/oneplus13-waydroid-mesa/gpu`) or the vendor's patched 26.0.8 with
  llvmpipe (`.../cpu`) into Waydroid's overlay, with the matching
  properties; Android's buffers stay linear (`noubwc,notile`) since the
  desktop takes them without modifiers. SurfaceFlinger then reports
  "GLES: freedreno, Adreno (TM) 830, OpenGL ES 3.2 Mesa 26.2.3". Scrolling
  Settings for 20 s: on the GPU 9% of the eight cores busy, 2373 frames,
  0.13% janky, median frame 5 ms; on the CPU 93% busy, 213 frames, 92% janky,
  median 133 ms. A five-minute soak (570 swipes across Settings, Signal and
  WhatsApp, apps switching every few seconds) had no GPU recovery. GPU is
  the default; `install-waydroid.sh` chooses it when the set is installed.
- **Still missing, all built-in kernel options** (a new image, and every
  private module tree rebuilt against it, since they change `task_struct`,
  `struct net` or the netfilter core):
  - `CONFIG_PSI`: lmkd exits without pressure-stall information, and Android's
    init reboots after four exits ("critical process 'lmkd'"). This is what
    stops the boot now, about 18 s in.
  - `CONFIG_IP_MULTIPLE_TABLES`, `CONFIG_IPV6_MULTIPLE_TABLES`: netd's
    RouteController (policy routing).
  - `CONFIG_NETFILTER_NETLINK` (for NFLOG) and `CONFIG_NF_CONNTRACK_MARK`
    (CONNMARK): netd's strict-mode chains, whose restore failing makes netd
    exit.
  - `CONFIG_XFRM_USER`: netd's XfrmController (not fatal).

## Next

One image with an `android-container.config` fragment (the options above,
checked against the Pixel's kernel), all module trees rebuilt for it, RAM-booted
first; then the Pixel's watcher (density, time zone, keyboard bridge,
notifications, sleep) adapted to the root session. Do not start Waydroid with
GPU rendering with the vendor image's own Mesa (`waydroid-render.sh` handles it).
