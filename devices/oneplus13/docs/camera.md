# OnePlus 13 camera pipeline

The [Quickshell camera app](../../../overlay/mobile/apps/camera/shell.qml)
talks to a C++ Qt module, [OmarchyCamera](../../../overlay/mobile/camera/).
Two different kernel configurations fed that module during development.
For [Omamobile](../omamobile/README.md), start with the Linux drivers
and the libcamera package patch.

| Path | How a frame reaches the app | Good first use |
| --- | --- | --- |
| [Linux camera drivers](#check-the-linux-drivers) | Sensor → C-PHY or D-PHY → CAMSS → V4L2 → libcamera simple pipeline and software ISP → Qt | Bring up a lens on another SM8750 kernel, including [Omamobile](omamobile.md). |
| [Stock camera stack](#stock-camera-stack) | OnePlus camera drivers → Qualcomm CamX/CHI HAL → camera bridge → Qt, with an OPLUS APS worker for processed stills | Study stock processing, including HDR, Night, Hi-Res and long zoom. Requires matching proprietary components. |

The hardware has one owner at a time. The [boot service](../scripts/start-native-camera.sh)
checks the device tree. The stock configuration disables the mainline
camera nodes. In userspace [CameraSession](../../../overlay/mobile/camera/src/camerasession.cpp)
selects the bridge when available and libcamera otherwise. Losing APS
on a stock build leaves the HAL available for **Basic photo**. Switching
to the other kernel configuration is a separate operation.

## What the development build demonstrated

The following results come from the October 2026 CPH2655 tests. The
[experiment log](camera-algorithms.md) includes measurements, failures and
retests. Later entries supersede some of the early limits.

| Test | Result and scope |
| --- | --- |
| [Four cameras](camera-plan.md) | The CAMSS path delivered frames through libcamera from main LYT-808, tele LYT-600, ultrawide S5KJN5 and front IMX615. The stock path also provided zoom transitions, tap focus, flash and video. |
| [Processed stills](camera-algorithms.md#stock-jpeg-exif-and-ultra-hdr-output) | Real Turbo HDR, [Night](camera-algorithms.md#genuine-night-mode-session-raw16-dol-and-stock-jpeg) and stock JPEG output ran under Linux. The tests checked the encoded image, EXIF and Ultra HDR gain maps. |
| [120× zoom](camera-algorithms.md#hybrid-raw-decision-and-seven-frame-capture-october-16) | The telephoto path captured seven Hybrid RAW frames. [AI-HD](camera-algorithms.md#last-close-fix-validated-ai-hd-and-hdr-regression-checkpoint) ran the encoder, UNet, decoder, blending and final enhancement. The lens is 3× optical. Digital reconstruction can invent detail. [Text accuracy against a known target](camera-baseline.md) remains an open test. |
| [Hi-Res](camera-algorithms.md#stocks-hi-res-session-traced-october-18) | The main camera produced 8192×6144 output. Bright scenes used three full-resolution RAW16 frames. Dim plans used binned inputs and APS upscaling. Some dim cases used an injected light index to exercise the decision logic. |
| [Video](camera-algorithms.md#video-stocks-stabilisation-pipeline-october-17-evening) | Short 1080p and 4K clips at 30 and 60 fps, plus [8K HEVC at 30 fps](camera-algorithms.md#8k-video-and-a-provider-thread-that-spun-a-core-october-18). Sustained recording needs more testing. |
| [Slow motion](camera-algorithms.md#slow-motion-at-its-full-rate-the-hals-compressed-batches-october-18) | The app recorded short 120, 240 and 480 fps clips (480 at 720p). Saved frame counts and lighting flicker confirmed distinct exposures. |
| [Other modes](camera-algorithms.md#pro-mode-manual-iso-shutter-white-balance-focus-and-ev-october-18) | The source includes manual exposure, DNG, a motion photo writer, panorama, portrait, document scan, QR, long exposure, dual view, tilt-shift and hyperlapse. Some modes use local algorithms. Each log entry describes the implementation and its limits. |

The results establish execution of specific stock algorithms. Matching
OxygenOS image quality, feature coverage and latency remains unverified.

### What changed after the first video failures

- A [240 fps test](camera-algorithms.md#slow-motion-still-hangs-the-gpu-now-and-then-october-18)
  hung the GPU. On the later build, all 90 short repeats passed, 45 with
  the GPU held awake and 45 without. The app keeps the
  [GPU awake](../../../overlay/mobile/camera/src/gpuawake.h) at 120 fps
  and above as a precaution. The repeats do not isolate a cause.
- A dual-view recording failed with an [Iris watchdog error](camera-algorithms.md#the-video-codecs-firmware-watchdog-october-18).
  The phone rebooted during the following sweep. The full sweep passed
  after reboot and 20 more dual-view recordings ran without that error.
  The relationship between the watchdog and reboot remains uncertain.

## Build on a computer

From the repository root, with no phone attached, use a C++20 compiler,
CMake 3.21+, Ninja, pkg-config, Python 3.11+, Qt 6.5+ (Core, Gui, Quick,
Qml, Concurrent and the `qml` runner), EGL, GLESv2, libjpeg-turbo 3+
and libcamera. The host build used libcamera 0.7.2. Exiv2 and GStreamer
with the app, tag, video and allocators libraries enable additional features.

```sh
devices/oneplus13/scripts/check-camera-host.sh
```

This runs synthetic APS checks, builds the Qt module in a new ignored
directory, checks that stabilization reduces jitter on a simulated pan
and instantiates an inactive camera session and viewfinder offscreen.
Set `QML6` to the Qt 6 `qml` executable if needed.

To use this port's libcamera changes, pass the
[libcamera v0.7.2 source archive](https://gitlab.freedesktop.org/camera/libcamera/-/archive/v0.7.2/libcamera-v0.7.2.tar.gz)
as an argument. This also requires Meson, patch, Python PLY, Jinja2,
PyYAML and the build dependencies of the
[package recipe](../adapter/camera/libcamera/PKGBUILD).

```sh
BUILD_JOBS=4 devices/oneplus13/scripts/check-camera-host.sh /path/to/libcamera-v0.7.2.tar.gz
```

[stage-libcamera.sh](../scripts/stage-libcamera.sh) checks SHA-512 for the archive and all 31 local inputs. It gathers patches 0001–0021 from the OnePlus 7 Pro, 0022–0025
from the Pixel 7 Pro, 0026–0027 and the four tuning files from this
port. The test stages the resulting libraries in its own build directory.
It [checks each sensor](../tests/camera-sensors.cpp) against libcamera's
gain helpers, pixel pitch and installed IPA profiles. The IMX615 check
includes the corrected 64× gain at code 1008. These are software checks,
so color calibration and exposure on a handset are still needed.
For a packaging-only checkout, the same helper accepts the archive and
a new destination directory. Keep the repository layout intact.

To run just the [APS tests](../tests/test_camera_aps.py) without Qt or
a compiler, use the standard library.

```sh
python3 -B -m unittest discover -s devices/oneplus13/tests -p 'test_camera_*.py'
```

These tests exercise the log checks and session protocol with synthetic
inputs. Physical capture, GPU processing and image quality need a handset.

## Check the Linux drivers

Use a local Linux Git repository containing
[`5225b8eec4c9`](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/commit/?id=5225b8eec4c9bb21aecff6295fab6346a3c3738e)
(7.3-rc2), ARM64 kernel build dependencies and `aarch64-linux-gnu-`
tools. Each run exports a fresh tree under `devices/oneplus13/out/`
and needs about 2 GiB. The original checkout is untouched.

```sh
devices/oneplus13/scripts/check-camss.sh /path/to/linux
```

The [script](../scripts/check-camss.sh) applies all 47 [CAMSS patches](../kernel/camera/camss/)
and 15 [sensor patches](../kernel/camera/sensors/) in numerical order.
It compiles the affected SCM, PHY and CAMSS objects, two lens drivers
and three sensors. For all four, supply the matching stock module file
as the second argument.

```sh
devices/oneplus13/scripts/check-camss.sh /path/to/linux \
  /private/path/com.qti.sensormodule.dodgeultrawideS.bin
```

The [S5KJN5 generator](../scripts/camera/s5kjn5-cphy-tables.py) decodes
initialization and mode 12 from the **S** variant. Verify the module on
your unit first. Never commit the generated header or substitute a table
from a different module. This compile check produces driver objects only.
A bootable system also needs board integration, power, clocks, IOMMU and
firmware support.

The [base camera tree](../kernel/sm8750-oneplus13-camss.dts),
[main](../kernel/sm8750-oneplus13-camss-main.dts) and
[tele](../kernel/sm8750-oneplus13-camss-tele.dts) descriptions show the
wiring. The [libcamera notes](../adapter/camera/libcamera/README.md)
explain gain, lens control and initial tuning. The [sensor log](camera-plan.md)
covers 19.2 MHz clocks, C-PHY, mirror orientation, RAW row integrity and
the separate per-unit shading and color steps. After a failed stream,
unloading CAMSS once stalled storage behind an interconnect vote.
Use a recovery plan before testing a new graph.

## Stock camera stack

This path uses a native Linux desktop and a separate Android userspace
for the stock HAL and image processing. Waydroid is an optional consumer.
The stock Android camera app is unnecessary for the desktop UI.

### Source map

1. **Kernel and board.** [build.sh](../kernel/camera-stock/build.sh) pins
   the [OnePlus modules](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750/tree/d50b305f7da9e14715a25120a4ac7b1a4b8b97c3)
   and [kernel headers](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8750/tree/6028f47faddaa27700f8dd3a1d83906ea8f27170).
   It produces `camera.ko`, `camera_extension.ko`, `ipclite.ko`,
   `synx-driver.ko` and `msm-eva.ko` against an already built matching
   kernel. See [board translation](../kernel/camera-stock/dt/make-dts.py),
   [EVA](../kernel/camera-stock/eva/), [power patches 0007, 0009 and 0010](../kernel/power/)
   and the [driver log](../kernel/camera-stock/README.md).
2. **Provider and bridge.** [cam-hal-lab.sh](../scripts/camera-stock/cam-hal-lab.sh)
   sets up the isolated runtime. [cam-bridge.cpp](../adapter/userspace/camera-stock/cam-bridge.cpp)
   connects the provider to [StockCamera](../../../overlay/mobile/camera/src/stockcamera.cpp)
   over `/run/cam-hal/omarchy/camera.sock`. The [protocol](../../../overlay/mobile/camera/src/stockbridge.h)
   transfers commands, frame metadata and buffer descriptors. Track leases
   and fences when changing preview, recording or lens selection.
3. **Processed stills.** [aps-ready.sh](../scripts/camera-stock/aps-ready.sh)
   checks prerequisites and publishes `/run/omarchy-aps/ready`.
   [StockApsJob](../../../overlay/mobile/camera/src/stockapsjob.cpp) talks to
   the [supervisor](../scripts/camera-stock/aps-photo-supervisor.py).
   [cam-aps-burst.cpp](../adapter/userspace/camera-stock/cam-aps-burst.cpp)
   collects the requested frames. [ApsRawCapture.java](../adapter/userspace/camera-stock/ApsRawCapture.java)
   and the [worker sources](../adapter/userspace/camera-stock/) run the
   vendor decisions and processing through ART. Follow the
   [result checks](../scripts/camera-stock/aps_result_check.py) before
   accepting a completed shot.
4. **DSP and GPU.** The [FastRPC series](../kernel/fastrpc/) and
   [CDSP-only build](../kernel/camera-stock/cdsp/README.md) address
   leaked references after interrupted work. A separate
   [coherent import module](../kernel/camera-stock/gpu/) handles GPU
   ownership. Two useful findings were the [A830 UBWC layout](camera-algorithms.md#feature-64-fixed-stock-gl-never-learned-the-a830s-ubwc-mode-october-19)
   and [missing GPU access for the provider](camera-algorithms.md#sats-blend-had-no-gpu-the-provider-never-had-one-october-19).
5. **Other clients.** [VideoRecorder](../../../overlay/mobile/camera/src/videorecorder.cpp)
   and the [Iris notes](video.md) cover recording. The [webcam](../adapter/webcam/README.md)
   and [Waydroid](../adapter/waydroid-camera/README.md) adapters expose
   front and rear streams to other apps.

### Inputs that stay local

The desktop checks above need none of the following. Reproducing the
stock path requires a matching, independently prepared system. All paths
below are relative to `devices/oneplus13/` unless absolute.

| Input | Where the code expects it |
| --- | --- |
| Built kernel, configuration, generated headers and symbol versions | `out/linux-op13-stockcam`. Include early CDSP memory reservations via [prepare-probe-dtb.py](../scripts/prepare-probe-dtb.py). A late overlay cannot reserve that memory. |
| Android NDK r28c and matching AOSP headers | `out/android-ndk/` and `out/aidl-tools/`. [aidl-gen.sh](../adapter/userspace/camera-stock/aidl-gen.sh) lists the interface versions. [build-client.sh](../adapter/userspace/camera-stock/build-client.sh) targets the platform C++ ABI. |
| Java and GPU build inputs | `out/tools/{android,ecj,r8}.jar` and `out/mesa-a830/mesa-26.2.3/include`. Check [the SDK build](../adapter/userspace/camera-stock/build-aps-sdk-probe.sh) and [OpenCL wrapper](../adapter/userspace/camera-stock/build-aps-cl-trace.sh). |
| Matched Android libraries, firmware, model files, tuning and calibration | Host `out/fp-survey/` with system, vendor and APEX trees. Handset `/var/lib/omarchy-stock` and `/opt/oneplus13-camera-fw`. The runtime also requires the phone's `ocs-sdk.jar` and `art-classpath.sh`. |

### Link the Android clients on a computer

This optional step checks the Android side of the build. It uses the
**system and vendor partitions only** from your own matching stock
firmware. Do not use or share a userdata image. Work inside
`devices/oneplus13/` with a private, ignored `out/` directory.

The [staging helper](../adapter/userspace/camera-stock/stage-link-libs.sh)
extracts only the [eleven client libraries](../adapter/userspace/camera-stock/client-libs.txt),
OpenCL and the two Bionic libraries from the runtime APEX. It needs
`dump.erofs` with `--cat` support (tested with erofs-utils 1.9.4),
`readelf` and `unzip`. It checks that the libraries are AArch64.
The tested system, vendor and runtime images all used EROFS. Other
image layouts need separate preparation.

Start with matching `system_a.img` and `vendor_a.img` files under
`out/partitions/`. If you have a raw stock super image instead, this
extracts those partitions locally without mounting them.

```sh
mkdir -p out/partitions
lpunpack -p system_a -p vendor_a /private/path/super.img out/partitions
```

The following commands assume the NDK, Android API jar, ECJ, R8, Mesa
OpenCL headers and ARM64 cross compiler above are present. The first
script downloads Android build tools and AOSP headers. The rest run
locally without the phone. Use a fresh build directory.

```sh
set -e
src=adapter/userspace/camera-stock
bash "$src/fetch-aidl-tools.sh" out/aidl-tools
STOCK=$("$src/stage-link-libs.sh" out/partitions/system_a.img out/partitions/vendor_a.img)
export STOCK
bash "$src/build-client.sh" out/cam-client
bash "$src/build-aps-sdk-probe.sh" out/aps-sdk
bash "$src/build-aps-cl-trace.sh" out/aps-cl
```

The output includes ARM64 ELF clients, shims, a DEX jar and a local
OpenCL wrapper. Keep the outputs private. Linking checks dependencies
at build time. Runtime binding, DSP services and sensors require the
full device environment. In particular, the app-side SDK uses the
handset's `com.oplus.camera.unit.sdk.jar` as `ocs-sdk.jar` and the
stock `BOOTCLASSPATH` and `DEX2OATBOOTCLASSPATH` values from a trusted
local `art-classpath.sh`. Those inputs are specific to the Android
installation. Never source a classpath script from an untrusted archive.

### Kernel modules and deployment

For a kernel-only build from this directory, point `KERNEL_TREE` at a
prepared tree. Use new output directories. The first command fetches the
pinned repositories if absent. The second expects all six FastRPC patches.

```sh
BUILD_JOBS=4 bash kernel/camera-stock/build.sh "$KERNEL_TREE" out/stock-camera
bash kernel/camera-stock/cdsp/build-release-fix.sh "$KERNEL_TREE" out/cdsp-release
```

The [stock package installer](../scripts/camera-stock/install-camera-stock.sh)
and [APS installer](../scripts/camera-stock/install-camera-aps.sh) modify
the phone over SSH. They describe the deployment layout and assume the
private staging inputs already exist. They are unsuitable for a fresh
handset. Keep the source and module hash checks intact. The original CDSP
module was reproduced with GCC 16.1 and binutils 2.47 on the matching
kernel tree. A compiler change alone can alter that module's hash.

### Where a maintainer can help

- The [main-lens zoom workaround](camera-algorithms.md#the-white-viewfinder-the-main-lenss-in-sensor-zoom-mode-october-19)
  maps stock feature 74 to 50 to avoid a white preview. Recover the extra
  2–3× detail while keeping preview color correct.
- Extend the short high-speed and dual-view tests to longer recordings.
  Check GPU power transitions and encoder recovery after suspend.
- Repeat short captures across all lenses, then cancellation, rapid lens
  changes, suspend/resume and low memory. Check for stale buffers, missing
  color, accumulating DSP mappings and failed provider teardown. A valid
  JPEG alone cannot prove that the intended APS branch ran.

Use synthetic targets or a test chart. Keep all raw images, EXIF, traces
and logs on the test system. Share aggregate timing and failure counts.
