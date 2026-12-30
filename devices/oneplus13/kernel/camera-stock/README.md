# Stock camera stack on Linux

This is the October 15–16 driver log. See [the camera guide](../../docs/camera.md)
for the later processing, GPU, Hi-Res, zoom and video results.

Stock's photos come from the Snapdragon's Spectra ISP (IFE, IPE, BPS, OFE)
run by Qualcomm's CamX/CHI camera HAL with OPLUS's tuning and algorithms. All
of it ships on the phone: the HAL and the OPLUS libraries in vendor/odm, the
ICP firmware (`CAMERA_ICP_*`), and the kernel driver as `camera.ko` (plus
`synx-driver.ko` and `msm-mmrm.ko`) for stock's 6.6 GKI. The probe asks
whether that stack can run on our mainline kernel.

## Step 1: the driver builds (October 15)

`build.sh KERNEL_TREE OUT` fetches the driver as OnePlus publishes it for
the OnePlus 13 (`OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750`,
`vendor/qcom/opensource/camera-kernel`, pinned) and the downstream headers it
needs (`OnePlusOSS/android_kernel_oneplus_sm8750`, pinned), patches it and
builds `camera.ko` (5.3 MB) against our tree. It links against our probe21
kernel and needs only `videodev` and `mc`.

- `probe.mk`: the features. ISP, ICP, JPEG, sensors, interconnect and
  OPLUS's changes on; CESTA clock voting (`USE_CLK_CRM_API`), direct RPMh
  writes, LLCC staling, MMRM and every secure-camera option off. Synx fences
  came later (step 7: build.sh passes `TARGET_SYNX_ENABLE`).
- `compat/cam_mainline_compat.h` (force-included): what 7.x renamed or
  removed since 6.6 (`in_irq`, `del_timer*`, the GPIO array helpers, I3C's
  private transfers, string symbol namespaces), stubs for secure-camera SCM
  calls, unnamed dma-bufs, and no I3C or CCI thread priority boost here.
- `compat/cam_compat_heap.c`: Android's in-kernel dma-heap allocation
  (`dma_heap_find`, `dma_heap_buffer_alloc`) on mainline's system heap code;
  the secure, UBWC-P and SVM heaps are absent.
- `compat/linux`, `compat/soc/qcom`: small shims for downstream headers
  (ION constants, `of_get_named_gpio` on GPIO descriptors, DDR type, camera
  sub-parts all present, no buffer lending to other VMs); Gunyah, DMA
  attribute and secure-buffer headers come from the downstream kernel.
- `0001`: source fixes, each marked "Mainline probe" in the code: the step
  1 build fixes (`dma_fence`'s lock and void signal, dropped attachment DMA
  attributes, a copy-paste slip in the eeprom error path) and those below.

## Step 2: a device tree, and the driver binds (October 15)

`dt/make-dts.py SRC TREE` (SRC: `OUT/src/vendor/qcom/opensource` from
build.sh) writes `sm8750-oneplus13-stockcam.dts` into our kernel tree: our
board's tree, then stock's `sun-camera.dtsi` and OnePlus's production overlay
(`dodge_camera_overlay_common_T1.dtsi`, the actuator PID tables), translated:

- Stock's SoC nodes sit on a bus of their own (`stockcam-bus`, one address
  and size cell, as downstream's `soc`). Stock's `&soc` sets one-cell
  addresses on mainline's two-cell `soc@0`; every SoC node's `reg` was then
  misread and the image reset before its console.
- Interconnect paths gain mainline's tags (ACTIVE_ONLY for register access,
  ALWAYS for data). Without them the paths were read a cell off.
- Downstream names for mainline's LDO, PMIC GPIO, QUP and pin-function
  labels; binding headers under downstream names (`dt/include`); OnePlus's
  LDO constraint overrides dropped (1.100 V is between mainline's 8 mV steps).
- `stockcam-glue.dtsi`: the camera GDSCs as regulators (stock's drivers take
  GDSC `*-supply`s; `compat/cam_gdsc_regulator.c` bridges them to camcc's
  power domains); mainline CAMSS, CCI and the board's camera regulators off.
- `stockcam-after.dtsi`: no CESTA (`enable-cam-drv`): CPAS votes clocks and
  bandwidth through mainline's drivers.

`scripts/prepare-probe-dtb.py --camera` keeps stock's two ICP firmware
carveouts. Stock's tree already reserves each context bank's hand-mapped
IOVA ranges with mainline's `iommu-addresses`, so the banks keep their DMA
API domains (IO buffers go through the DMA API, as on stock).

Driver changes for the bind (in `0001` or `compat/`):

- Stock's Bazel build defines `CONFIG_SPECTRA_*` and OPLUS's feature flags
  for every file (`probe.mk` spells them out) and builds OPLUS's sensor,
  EEPROM, OIS and actuator additions (now in Kbuild).
- The camera NoC's QoS is TrustZone's: `compat/cam_compat_scm.c` makes the
  downstream-only SCM call (service 0x18, call 0x0a) as an SMCCC SiP call;
  a SmartQoS payload goes in TZ memory.
- No fault handlers on DMA API domains; DMA masks of 36 bits (stock's IO
  regions end by 2^36, mainline's aperture is 48 bits); region release
  unmaps the buffer, not the whole region (mainline warns at the hole).
- Reload safety: CCI's mode nodes and CPAS's camnoc node by
  `of_get_child_by_name` (`of_find_node_by_name` puts the node it starts
  from: a second load freed the CCI node under the devtree lock and reset
  the phone); the GDSC bridge has no module owner (its consumers are in the
  same module).
- `udev/60-persistent-v4l.rules` (to `/etc/udev/rules.d`): `v4l_id` skips
  stock's nodes. Opening the ICP node boots its firmware, and udev opened
  nodes during the bind, before their ops were set (an ICP oops; ICP's open
  now refuses that too).

Result (image test95, RAM boot): every block binds: CPAS, 5 CDMs, 3 IFEs and
2 lite, the CSIDs, 6 CSIPHYs, 3 CCIs with the sensors, actuators, EEPROMs and
OISes on them (and the AON front camera's on I2C 3), 2 ICPs, IPE, OFE, JPEG
and the TPGs: "All components bound successfully, Spectra camera driver
initialized".

## Step 3: the ICP firmware boots (October 15)

The kernel reads firmware in init's root (the initramfs): the probe copies
`CAMERA_ICP.*` and `CAMERA_ICP_1.*` (split `.mdt` + `.bNN` from the phone's
firmware partition; never in git) there, with `CAMERA_ICP.mbn` linked to the
`.mdt` (mainline's MDT loader finds the `.bNN` segments from that name).
With the request manager open (that sets up the memory manager), opening an
ICP node loads the firmware through PAS: both ICPs boot
(`CICP.FW.8.0-00009`, "FW download done successfully") and talk HFI. The
firmware reports that synx (Qualcomm's hardware fences over IPCLite) is not
up; step 7 brings it up.

## Step 4: stock's camera HAL sees all four cameras (October 15)

`scripts/camera-stock/cam-hal-lab.sh` runs stock's camera provider
(`vendor.qti.camera.provider-service_64`: Qualcomm's CamX and CHI with
OPLUS's layers) with its gralloc and the service managers in a chroot over
stock's own files (copied to the phone's `/var/lib/omarchy-stock`, read
only), the way the fingerprint lab runs stock's fingerprint HAL. Nothing of
Android boots: four programs and their libraries. With every block below
fixed, the HAL probes all four sensors through our kernel and exposes five
cameras (the four, and the logical multi-camera stock's zoom switches
between); `ICameraProvider/vendor_qti/0` is registered.

| Sensor | ID | Slot |
| --- | --- | --- |
| main (`dodgemain`) | 0x9186 | 0 |
| ultrawide (`dodgeultrawide`) | 0x38e5 | 1 |
| telephoto (`dodgetele2`) | 0x8202 | 2 |
| front (`dodgefront`, AON on I2C 3) | 0x615 | 3 |

What it took, in order:

- `camera_extension.ko` (OPLUS, `vendor/oplus/kernel/camera`): the HAL asks
  each sensor for its camera ID with OPLUS's `CAM_OEM_GET_ID`, which only
  this module answers (it hooks camera.ko's subdevice ops). `extension.Kbuild`
  builds it as `camera_extension_modules.bzl` does.
  `extension-log-newline.patch` ends its log lines: its format put a space
  after each message's newline, so every record stayed open for a
  continuation, and when nothing else logged after the ToF driver's resume
  line the console flush at the end of every system resume
  (`console_resume_all`, `pr_flush(1000)`) waited out its full second
  (October 20; wakes 1.2 s instead of 0.2 s with the Wi-Fi chip parked).
- `socinfo` (mainline's, loaded): CamX picks its chip libraries and tuning by
  `/sys/devices/soc0/soc_id` (618).
- Libraries: `/vendor/lib64/hw` on the provider's and gralloc's search path
  (OPLUS's extension layer and the mapper live there).
- Properties: stock's `build.prop` files (`vendor.gralloc.enable_snapalloc=1`
  enables the mapper extension CamX needs), the vendor SKU (`sun`, for
  `manifest_sun.xml`), the ODM network manifest stock's init picks at boot,
  shake detection off (`persist.vendor.camera.debug.sds.disable`: it reads
  the gyro through Android's sensor service).
- `adapter/userspace/camera-stock/cam-shim.c`: property reads through
  `__system_property_get`; OPLUS's release-build log suppression bypassed (for
  the lab's logs); OPLUS's sensor looper polls time out instead of waiting on a
  looper that was never set up.
- Sensor supplies on mainline's 8 mV LDO steps (`make-dts.py`): stock asks
  2.900 V (L3M) and 3.100 V (L16B), which mainline cannot set; each off-step
  request becomes the range of the steps either side.
- TrustZone's camnoc QoS call can be parked (WAITQ_SLEEP) when another SCM
  call is in flight; `cam_compat_scm.c` resumes it.
- Factory calibration (`persist/camera`) as a RAM copy.

## Step 5: a client opens a camera (October 15)

`adapter/userspace/camera-stock/cam-client` (AOSP's frozen camera AIDL,
stock's own proxies; `fetch-aidl-tools.sh`, `build-client.sh`) lists the
provider's cameras with OPLUS's characteristics (0: the logical zoom camera
over 3, 2 and 4; 1 front 3280x2464; 2 main, 3 ultrawide, 4 tele, 4096x3072
each) and opens one: `HAL3Open` succeeds, `configureStreams` gives a
YCbCr 4:2:0 stream with eight stock gralloc buffers. The lab needs memfd
for the session's message queues (`sys.use_memfd`; mainline has no ashmem).

The first request ends the provider: OPLUS's realtime pipeline
(`RealtimeDefault0`, every camera) has an EVA warp node
(`com.qti.node.evawarp`), and EVA, Qualcomm's computer-vision engine, has no
driver here (`/dev/cvp`). CamX's `disableEvaWarp` does not remove the node.

## Step 6: EVA (October 15)

`eva/`: OnePlus's `eva-kernel` (msm-eva) as stock builds it for SM8750
(`eva-probe.mk`, `eva-kernel-mainline-7.3.patch`, `compat/`), with:

- `0001-clk-qcom-add-the-SM8750-EVA-clock-controller.patch` for our kernel
  tree: `evacc-sm8750`, laid out as `videocc-sm8750` with EVA's PLL, rates,
  GDSCs and resets from downstream's `evacc-sun.c`. It loads before
  camera.ko: the GDSC bridge provides EVA's GDSCs as regulators.
- `stockcam-eva.dtsi` (included by `make-dts.py`): the clock controller and
  stock's EVA node with the non-secure context bank only;
  `prepare-probe-dtb.py --camera` keeps `cvp_mem`. The `evass` firmware
  (PAS 26, stock's vendor/firmware) goes beside the ICP's.
- The GDSC bridge takes regulator modes (FAST = hardware control through
  `dev_pm_genpd_set_hwmode`): IPE, OFE and EVA hand their cores to the
  firmware that way.

What the lab needed besides: OPLUS's flash LEDs as flash subdevices
(`stockcam-glue.dtsi` gives the flash nodes their trigger names;
`compat/cam_compat_flash.c` stands in for downstream's QTI flash LED hooks),
`CAP_SYS_NICE` for CamX's realtime threads (`enter-android`'s `ENTER_CAPS`),
one libc++ template instance OPLUS's EIS library expects
(`cam-cxx-shim.cpp`), and the mapper declared as registered.

## Step 7: synx and IPCLite (October 15)

CamX gives EVA its frames under synx fences (Qualcomm's fences shared
between the CPU and the firmwares), and the EVA firmware will not create a
session without synx: it keeps its fence table in IPCLite's shared memory.
`synx/`: OnePlus's `synx-kernel` (`synx-driver.ko`, and `ipclite.ko` as
stock's) on the 7.x `dma_fence` API (inline fence locks, void signal, the
four-argument `dma_fence_array_create`; `synx-kernel-mainline-7.3.patch`),
built by `synx.Kbuild` without hardware fences. `stockcam-ipclite.dtsi` is
stock's IPCLite node: `global_sync_mem` (kept by `prepare-probe-dtb.py
--camera`), TCSR mutex 11 for IPCLite and 10 for synx's table, and the
compute IPCC at 0x443000 (mainline's `qcom,ipcc` driver) for the APSS,
CDSP, EVA and ICP doorbells. camera.ko and msm-eva are built with synx.
Load order: ipclite, synx-driver, evacc-sm8750, camera.ko,
camera_extension.ko, msm-eva. Both firmwares then report synx up.

## Step 8: frames (October 15)

Stock's streams are on-demand: CamX's stream buffer manager ignores buffers
sent with requests and asks for them (HAL buffer management,
`requestStreamBuffers`), as the HAL's characteristics say. `cam-client` now
works both ways. The main camera then streams through stock's whole realtime
pipeline (IFE, IPE, OFE, EVA, OPLUS's 3A and tuning): 60 of 60 1920x1440
YCbCr 4:2:0 frames, no errors, at about 14 fps including startup (image
test104, RAM boot). The buffer is NV12 with the chroma plane at row 1472
(rows aligned to 64). The picture is exposed, white-balanced and denoised as
stock's preview. The other four cameras (0, the logical zoom camera; 1,
front; 3, ultrawide; 4, tele) stream the same way, 30 of 30 frames each,
no errors.

## Step 9: the sensor hub, the preview rate, colour (October 15)

- CamX's non-camera sensors (gyro, accelerometer and the rear colour sensor
  OPLUS's white balance reads) come through a FastRPC direct channel into the
  ADSP's sensor process (`libsns_direct_channel_skel.so` from stock's DSP
  libraries, bound into the lab as `/vendor/dsp`). That needed the lab's
  FastRPC node, eight sessions on the ADSP's sensor context bank as stock
  has (`kernel/sm8750-oneplus13-sensors.dts`; the sensor daemon holds one)
  and `kernel/fastrpc/0002`: stock's FastRPC library shares its buffers
  through MMAP with no flags, which mainline refused. The colour sensor then
  reads 2990 K under a warm lamp and the gyro streams.
- Logging cost the frame rate: CamX's verbose logs (gigabytes in `/run`
  within minutes) held the pipeline to 15 fps. The shim now prints warnings
  and up (`OMARCHY_LOG_PRIORITY` for more, passed by `ENTER_KEEP`) and the
  lab's properties start afresh each run. Preview then runs at 26 to 28 fps
  in a dim room (exposure-bound).
- `cam-client capture ... preview` asks for a viewfinder stream
  (implementation-defined, GPU texture): stock gives UBWC NV12
  (`0x7fa30c06`). The YUV still stream is NV21 (chroma V first): read as NV12
  its colours swap (a warm lamp turns blue).

## Step 10: photos (October 15)

`cam-client photo ID W H FRAMES OUT`: a W x H viewfinder runs FRAMES frames
for the 3A to settle, then one request with stock's still template fills a
full-size JPEG stream too (4096x3072 on main, ultrawide and tele), as an app
takes a photo. The viewfinder must keep running after that request: the
still takes the frames that follow it. The JPEG's size is in the trailer at
the end of the stream's buffer size (`ANDROID_JPEG_MAX_SIZE`); dma-bufs have
no read(), so it is mapped. Main and tele photos come 0.7 s after the
request, about 3 to 4.5 MB, white-balanced for the warm lamp by the colour
sensor, with small print readable at 100%.

## Step 11: Omarchy Camera on stock's stack (October 15)

`adapter/userspace/camera-stock/cam-bridge` runs in the lab beside the
provider (started by `cam-hal-lab.sh` as cameraserver) and serves the camera
bridge protocol (`overlay/mobile/camera/src/stockbridge.h`) at
`/run/cam-hal/omarchy/camera.sock`. The camera engine
(`overlay/mobile/camera`) uses it when it is there (`StockCamera`, beside
the libcamera backend): viewfinder frames come as NV21 dma-bufs (linear,
YCbCr for the GPU, chroma rows at 64) that the viewfinder imports as R8 and
GR88 EGL images and converts in a shader (`shaders/yuv.*`); photos are
stock's own JPEGs (still template, EXIF orientation); the logical back camera
zooms itself (0.6x to 20x, switching lenses inside the HAL), so the app
shows zoom stops (0.6x, 1x, 3x, 10x) and leaves the preview unscaled.
`cam-hal.h` is shared by cam-client and the bridge.

Opening a camera took 11.7 s: OPLUS's camera open asks twice for its
charger HAL (5 s each, 0.5 s apart); the shim now answers that lookup at
once (1.6 s). Settings follow the app: tap to focus (AF regions and a
trigger, sent once), zoom ratio, and the photo's orientation. At 10x the
viewfinder and the 12.5 MP photo read a scope's calibration sticker across
the room.

## Step 12: video (October 15)

In video mode the bridge configures a third stream beside the viewfinder:
1920x1080 YCbCr 4:2:0 for the video encoder (BT.709, stock's VIDEO_RECORD
template), which stock delivers as linear NV12 with its chroma at row 1088.
The viewfinder turns 16:9 to match. Its frames go to the engine only while
recording (`OCAM_RECORD`), as dma-bufs like the viewfinder's; the engine
maps them, hands them to the recorder (GStreamer, the Iris encoder through
`v4l2h264enc`, High profile now that the recorder asks the encoder's caps)
and gives them straight back. Frames are stamped with the sensor's time
(boot clock, moved onto the monotonic clock the recorder runs on).

Measured in the app: 294 frames in 9.8 s (29.9 fps, two gaps over 50 ms),
19 Mbit/s H.264 High at level 4.2, Opus sound from the microphone.

The first recordings hung at the end with empty files. The muxer waits for
every stream, and the microphone stream never started. WirePlumber's V4L2
monitor had probed the camera stack's `cam-req-mgr` and `cam_sync` video
nodes, and after that its event queue no longer handled new streams. That
affected playback streams too. `audio/wireplumber/wireplumber.conf.d/
60-oneplus13-no-v4l2.conf` turns the V4L2 monitor off.

## Step 13: a boot service (October 15)

`scripts/camera-stock/install-camera-stock.sh` installs our builds as
`/opt/oneplus13-camera-stock`:
- modules for the running kernel release;
- the lab's programs and shims (`enter-android` compiled on the phone);
- the lab script;
- SHA256SUMS.

Stock's files stay in `/var/lib/omarchy-stock` and `/opt/oneplus13-camera-fw`.
On a tree with `stockcam-bus`, `start-native-camera.sh` does this:
1. Loads the camera clock controllers early.
2. After 40 s of uptime, checks the package.
3. Copies the ICP and EVA firmware into init's root.
4. Loads the six modules.
5. Runs the lab, and again when it ends by itself (Step 18).

A cold RAM boot of test105 had the bridge serving five cameras at 56 s of
uptime. Every other service came up as well (microphone, IMS, fingerprint,
Wi-Fi, Bluetooth). The front preview is now mirrored, and photos stay as
the camera sees them.

The idle cost is about 312 MB of provider memory after a session, 70 MB of
lab tmpfs, and no CPU apart from OPLUS's drop detection, which polls for
gyro events once a second. The shim now folds repeated log lines and
writes properties readable by all, so the lab's chmod loop is gone.

## Step 14: flash (October 15)

`camera.ko` drives the flash through LED triggers that downstream's flash
driver attaches to:
- `torchN` and `flashN` carry each channel's current in mA;
- the switch turns the light on and off.

Mainline's flash LED took none of them, so nothing lit.
`compat/cam_compat_flash.c` now turns the triggers into calls on mainline's
flash LED (`white:flash`, both channels as one, found by device name; not
every LED class device has `name` set, so matching on it oopsed). The torch
uses brightness, and the flash is a strobe at the channels' summed current.

The bridge maps the client's flash mode (off, auto, on, torch) to AE's flash
modes or the torch. Before a flash photo it runs Android's precapture
sequence. Measured from the LED's sysfs state:
- tap at 490.70 s;
- pre-flash (torch, about 200 mA) from 490.95 to 491.38 s;
- main flash (1.2 A) from 491.51 to 491.74 s.

The app has a flash button (Flash off/auto/on; Light on/off in video) on
cameras with a flash.

The precapture sequence needs AE states. Result metadata goes to a result
queue (FMQ) that the lab's clients do not read, and arrives inline only once
that queue has filled. The lab now sets `ro.vendor.camera.res.fmq.size` to
1 byte, so the HAL sends all metadata inline from the first frame. Its
fallback warning on every frame is folded by the shim, which now counts
lines that differ only in numbers as one. Streaming used to log about
100 KB/s into `/run`; it now logs about 115 bytes/s.

The HAL also lists scene modes 5 (night) and 18 (HDR), extended video
stabilisation, 10-bit output and high-speed video (`cam-client list`). The
scene modes do nothing here. `CAM_SCENE=5` and `18` stills of the same
scene took the same 0.6 s as a normal still and matched it to the decimal:
mean level 105.2 to 105.4, with the same 0.39 % clipped. Night and HDR need
OPLUS's own operation modes and vendor tags, its app-side processing, or a
multi-frame merge of our own.

## Step 15: sleep (October 15)

The suspend adapter suspends on battery, so the owner approved a test of
production suspend (the ICC floor, USB unbound, RTC wakes) with the stack
loaded. Two 62 s sleeps passed (same boot, suspend_stats 2/0). The next
camera open then reset the SoC, three times out of four. With the kernel log
streamed to the laptop, three faults turned up one after another.

1. About 0.7 s into the open, the ADSP's sensor process failed
   `listener_hexagon.c: Assertion prevCtx == notify` for the camera
   provider's FastRPC process (`frpck_2_<pid>`), and an ADSP crash resets
   this SoC. The freezer interrupts the provider's FastRPC listener call
   (-ERESTARTSYS); mainline sends the restarted call to the DSP a second
   time, where downstream restores the interrupted context.
   `kernel/fastrpc/0003` does the same.
2. With that fixed, the camera streamed after the sleeps. About 2 s in, the
   ICP firmware reported an IPE hardware failure, and the ICP's SMMU context
   (stream 0x1800) faulted at addresses outside every ICP region (about
   40 000 faults) until the SoC reset. A suspend powers the camera down
   underneath the firmware. The patch now registers a PM notifier per ICP
   that, before suspend and with no context open, shuts the firmware down
   as userspace's close does; the next acquire boots it again.
3. IPE still failed with freshly booted firmware. The camera clock
   controller's PLLs are configured once, at probe, and IPE's clock comes
   straight from PLL1, whose rate follows IPE's. After a suspend the clock
   framework still holds the old rate and does not set it again.
   `kernel/power/0007` configures every idle PLL again on resume and gives
   it back its rate.

With all three, a short session after the sleeps ran clean. A longer one
(app preview) still failed about 6 s in, with IPE fetching through garbage
addresses until the SoC reset. The garbage looks like EVA's output (CamX
feeds IPE EVA's motion/warp data). EVA's clock controller (`evacc`, our
port) and `videocc` write their PLLs and their power domains' settings
(DLY_ACCU_RED_SHIFTER_DONE) only at probe; both now write them again on
resume (`eva/0001`, `power/0008`).

Since then: two sleeps, then 15 s of app preview, a photo and 8 s of video,
with no SMMU fault and no reset. One photo's multi-frame blend (MFSR) timed
out on IPE and recovered, and the photo still saved. The same session
without a sleep (three photos and a video) had none. A camcc register dump
before and after a sleep matched apart from power state. The LLCC slice
attributes, which mainline also programs only at probe, are untested
(reading LLCC from /dev/mem faults).

The residual was not a sleep bug. After every test sleep, the wake script
left the display off, and with the display off nothing held MMCX above the
LOW_SVS that camcc's device tree asks. Mainline sets no voltage per clock
rate; stock's camcc tables put IPE at up to NOMINAL (475 MHz LOW_SVS, 575
SVS, 675 SVS_L1, 825 NOMINAL), and a dump caught IPE at about 665 MHz.
Under-volted, IPE failed most multi-frame blends (MMF_PLUS MFSR:
ProcessHWFailure, bus read errors, ETIMEDOUT), often with an SMMU fault
storm from stream 0x1800 and sometimes a SoC reset. With the display on,
its own vote held MMCX at NOM_L1 and hid it. The proof, on one boot after a
sleep: display off, four of four photos failed; display on, none failed
and pm_genpd showed MMCX at 320 instead of 64.

`kernel/power/0009` asks NOMINAL of camcc's MMCX and MXC devices, and
`eva/0002` does the same for evacc (EVA's top 1650 MHz is NOMINAL in
stock's table); genpd applies it only while each controller is in use.
Iris needs nothing: mainline's video driver votes per rate from its OPP
table. `power/0010` then made camcc's vote follow its clock rates (stock's
camcc tables): LOW_SVS through preview, up to NOMINAL for captures; 12 of
12 screen-off photos clean. `eva/0003` does the same for EVA (LOW_SVS at
rest, SVS_L1 at its 1500 MHz). After a sleep, display
off: eight of eight photos clean, MMCX at 256. test105's image went to
boot_a (marked successful); the fix itself is a module in the private tree.

The evening's other experiments ruled things out along the way, and none
of them is kept (the msm-eva release at suspend was taken out again): MXC held at retention through sleep (rpmhpd floor), clearing
flip-flop retention on the camera's, EVA's and video's power domains,
restoring camcc and evacc before genpd's noirq power-on (which does happen
before their resume callbacks), loading the stack after a sleep, and CamX
without EVA (`disableCVPDriver`), without its warp or without its fences.
camcc, both CAMNOCs, the MMNOC QoS, the SMMU's camera context banks and the
LLCC slice table all read the same before and after a sleep. A suspend that
aborts just before platform sleep was clean only because the display came
back on. The out/arc-floor bring-up module cannot floor MXC either: its
sleep-only vote replaces rpmhpd's own, and on MXC it lowered the vote under
video's and EVA's, camcc's PLL6 failed to lock, and the phone hung in its
next sleep.

## Step 16: 4K and 60 fps video, stabilisation (October 16)

The bridge's OPEN carries the video stream's size, frame rate and
stabilisation (`stockbridge.h`); CAMERA lists what each camera offers
(`OCAM_VIDEO_4K`, `_60`, `_STABILIZE`, from the stream configurations, the
AE target ranges and the stabilisation modes). The frame rate also goes into
`configureStreams`' session parameters, as Android's apps do: without them
the HAL kept its 30 fps sensor mode. The app offers 1080p30, 1080p60, 4K30
and 4K60 (back camera; the front has 1080p30 and 60) and stabilisation on
(stock's video default); the recorder picks H.264 level 4.2, 5.1 or 5.2 and
raises the bitrate with the pixels a second (100 Mbit/s cap).

4K frames now go to the encoder without a copy (`v4l2h264enc
output-io-mode=dmabuf-import`, the camera's dma-buf with its NV12 layout as
video meta, back to the bridge when GStreamer lets go of it): copying held
4K to about 25 fps. Iris refused the first imports (QBUF EINVAL): its plane
size pads the chroma rows (12533760 bytes for 4K), so the buffer's whole
dma-buf size is passed. At 1080p Iris first took imported frames and
returned none, wedging the encoder until a reboot: the caps said framerate
0/1 (with the real rate it encodes every size imported; at 0/1 it also
assumes 30 fps and doubles the bitrate at 60). Every size now goes without a
copy. Measured, frames in the files: 1080p30 29.6 fps, 1080p60 60.0, 4K60
60.0, 4K30 27.9 (in a dark room: the exposure at 30 fps's limit leaves the
frame a little longer; the HAL delivers the same to the viewfinder);
bitrates 19, 40, 75 and 101 Mbit/s. `OCAM_STATS=1` for the lab prints the
bridge's frame counts.

## Step 17: slow motion, not there yet (October 16)

The HAL lists high-speed video (`cam-client list`): 1080p and 720p at 120,
240 and 480 fps on the main camera (logical 0 and physical 2), 120 on the
front, batch size 1. The bridge opens them in `CONSTRAINED_HIGH_SPEED_MODE`
(both streams 1080p, AE [fps, fps] in the session parameters, no
stabilisation), which OPLUS's layer maps to its slow-motion mode 0x800D:
`CameraHWConfiguration.config` gives it sensor mode 5 on the main sensor
("slow motion main 240fps", 2048x1152). Requests go in bursts of fps / 30 in
one `processCaptureRequest`, the viewfinder in each burst's first, as
Android's high-speed request lists (CamX: "batch size 4 for fps 240").

- On the logical camera the session takes requests and fails them
  (ERROR_REQUEST): SAT's multi-camera stage runs out of buffers
  ("PortTargetBuffer_RealTimeMCX ... setup internal stream buffer failed").
  The bridge opens the logical camera's physical main lens instead (the
  member of the same focal length), where frames come.
- The sensor runs at 240 fps (60 batch triggers a second in the request
  manager's debug), but CamX submits only 13 to 26 batches a second to the
  ISP ("No any request to schedule at EOF" for the rest), so a "240 fps"
  file holds about 50 frames a second; 120 fps gives about 30. The IPE logs
  "DMI_STATUS polling timed out" on each frame at its lowest clock
  (332.5 MHz: the ICP's clock scaling does not raise it); forced clocks
  (`/sys/kernel/debug/camera/icp*/icp_debug_clk`, IPE 575 and OFE 586 MHz)
  end those and double the batches, still short. The provider's threads are
  not saturated; inter-frame power collapse off changed nothing.
- Closing a 120 fps session once made CamX's health monitor abort the
  provider (`RealTimeMCX_DestroyJobs`).
- The GPU hung twice during 240 fps sessions: "Timeout waiting for GMU OOB
  set GPU_SET" (the GMU not answering a power-up), then hangcheck recovery,
  and Hyprland aborts on the reset (`glGetGraphicsResetStatus`; the desktop
  watchdog starts it again). No GMU timeouts in any earlier boot's log nor
  in this boot's 1080p/4K video and photos before the high-speed tests: the
  high-speed session's traffic (bandwidth votes per request through RPMh,
  say) is the suspect.

- Asking for the light processing Android's high-speed apps ask for (noise
  reduction, edges and face detection off, fast tonemap, shading and hot
  pixels) lifts that to 37 of 60 batches a second at 120 fps and 34 at 240;
  with the IPE and OFE clocks forced as well, 44 and 41. Holding the focus
  (AF auto, no trigger) changed nothing. No GPU timeouts in these runs.

- CamX's own cap on requests in flight (`maxHalRequests` in
  `camxoverridesettings.txt`; the lab installs one from
  `/run/cam-hal-logs/camxoverridesettings.txt`) is what the batches wait on:
  at 24 a 240 fps session served all 60 batches a second, once. That run's
  provider crashed when the session closed ("Client trying to use after
  releasing the ImageBuffer" on the MCTFE stats ports), and every later
  session at 18, 20 or 24 crashed within its first requests (a segfault
  before "pSensorFrameDurationTime must be valid pointer"), the bridge's
  old build or one that drained its requests before closing alike. 32 fails
  the session's configuration. 16 runs, with no gain over the default
  (32 batches at 240 fps against 39 without the setting; runs vary by about
  ten). Without the stock app's own settings the queue cannot go deeper.
- The other batching settings CamX's settings library names change nothing
  beyond run-to-run noise (served batches a second at 240 / 120 fps, with
  light processing): default 29 / 34; `overrideMaxPipelineDelay` 1, 3 and 5:
  37 / 40, 38 / 37, 35 / 42; `enableInitDepBatchProcessing` FALSE / TRUE:
  35 / 40, 30 / 35; `numberOfCHIThreads=12`: 33 / 35. None crashed the
  provider or timed out the GPU (October 16, image test107).
- What stock does differently, from its configuration: slow video is the
  generic recorder use case (preview and recorder streams) on a physical
  lens (main, ultrawide or tele, never the logical camera) in operation mode
  1, constrained high speed, 1080p at 240 fps and 720p at 480
  (`odm/etc/camera/config/camera_unit_config`), as the bridge does. The one
  extra is a resource boost: `CameraHWConfiguration.config`'s `CamPerflist`
  runs `ORMS_ACTION_CAMERA_SLOW_1080P` (or `_720P`) for 0x800D sessions,
  OPLUS's performance service, absent here. Floors set by hand instead
  (served batches a second at 240 / 120 fps): CPUs at their maximum 35 / 37
  (no change); the camera blocks' clock override (debugfs
  `camera/clk/*/clk_lvl_control`, NOM or TURBO; 7 clears it, 0 is refused)
  with the ICP clocks forced, 43-46 / 44-46; a 16 GB/s DDR vote
  (`icc_boost`, a renamed `kernel/tools/icc-hold.c`) alone 32 / 42, with the
  clocks 44 / 46; queue depth 16 with the clocks 43 / 44. So clocks lift it
  to about three quarters (180 frames a second at "240", 90 at "120", with
  gaps where batches drop) and nothing reachable goes past that.
- OPLUS's 120 fps video mode (`video_120fps`, operation mode 0x80AE in
  `camera_unit_config`) is not in this device's `CameraHWConfiguration.config`
  and no camera lists a normal-mode range above 60 fps
  (`com.oplus.available.stream.fps.ranges`; `cam-client vendor stream.fps ID`
  prints it whole now): a 0x80AE session opens but runs at 60.

So the app does not offer it yet (`OMARCHY_CAMERA_SLOWMO=1` adds "Slow-mo"
formats); the recorder already stretches time to play at 30 fps, silent.

## Step 18: the service starts again (October 16)

When a program of the lab dies (the provider, aborted by CamX's health
monitor, say) the lab ends (`wait -n`; the PID namespace takes the rest) and
`start-native-camera.sh` starts it again, up to ten times a boot;
`cam-hal-lab.sh stop` leaves a mark that stops that. A killed provider:
cameras back 17 s later. The engine connects again when the camera opens.
The last run's logs stay in `/run/cam-hal-logs/previous/`.

## Step 19: three lenses at once (October 16)

The logical back camera (ID 0, `LOGICAL_MULTI_CAMERA`) fills streams from
its physical cameras in the same requests: `cam-client lenses 0 1920 1440 40
OUT 2 3 4` configures a YUV stream per lens (`Stream.physicalCameraId`: 2
main, 3 ultrawide, 4 tele) and gets all three in every request, 30 fps each
once running (33.3 ms between shutters), no errors. So pictures from every
lens at once (a wide frame with the main lens' detail in it, say) need no
more than this from the HAL; the merge would be ours.

## Open questions at this checkpoint

1. Slow motion (Step 17): CamX's requests in flight cap the batches, and
   more than 16 crash the provider. The session runs CamX's full realtime
   graph (EVA warp, face detection, every stats node), whose depth over its
   latency caps the batches at that queue. Stock's app likely picks a
   lighter graph through OPLUS settings: a logcat of a stock slow-motion
   recording (usecase, pipelines, session parameters, operation mode) on
   Android would say which. Other candidates: the clocks CamX asks the ICP
   for (a batch's budget, not a frame's?), the missing sensors' lookups.
1. The HAL's sensor links (CamX's NCS): most of its errors are stock's own
   setting, not gaps. `CameraHWConfiguration.config` turns off the front
   flicker (36) and colour (33) sensors, the "explorer" gyro (39), shake
   detection (41) and light (7) (`DisableNCSSensorList4qsee*`); the rear
   TCS3449 (`rgb_rear`, `flicker_rear`, `ambient_light_rear`), `wise_rgb`,
   `ois_system`, the gyro and accelerometer are found on the sensor hub
   (CamX's NCS info logs: `logInfoMask=0xFFFFF800000`). The laser (TOF8801)
   is not: "Failure getting TOF sensor module address", and the hub has no
   `tof` type; how stock feeds it to CamX is open.
1. Night and HDR (OPLUS's modes, or our own merge of full-size YUV frames). In
   stock's app, preview results carry `com.oplus.preview.feature_type` and
   `com.oplus.preview.super_night_scene` (and `turbo_raw_scene`,
   `anc_raw_scene`, `night_total_exptime`, `multi_frame_count`). For a night
   feature type, the still request echoes the scene value as
   `com.oplus.supernight.mode` (int[]); HDR goes through
   `com.oplus.preview.capture.hdrMode`. Untried: whether the HAL needs OPLUS's
   session mode for these to act. Those `com.oplus.preview.*` keys are not HAL
   vendor tags: OPLUS's framework service on Android computes them from HAL
   metadata (`com.qti.stats_control.night_detected`, the night EV levels).
   The HAL has `com.oplus.supernight.mode`, `night.offline.r2y`,
   `ainight.snapshot.size` and `supernight.reprocess.cropRegion`, but the
   night, HDR and portrait processing itself is ArcSoft's in odm
   (`libarcsoft_turbo_fusion_raw_super_night.so`, `..._hdr_raw.so`,
   `..._raw_portrait_super_night.so`), run by OPLUS's algorithm service
   (`libaps*`) on RAW frames. So stock's night mode means driving those
   libraries from our own process (no headers) or our own multi-frame merge.
   The APS native lifecycle and isolated Mesa graphics probes now run;
   see [algorithm processing](../../docs/camera-algorithms.md) for commands,
   measured failures and the remaining RAW/buffer/CDSP work. Later APS tests delivered
   processed stills. See [the camera guide](../../docs/camera.md). cam-client runs inside the lab
   with `nsenter -t $(cat /run/cam-hal-logs/lab.pid) -m -p -r -w` and
   `enter-android /run/cam-hal`. OPLUS's app-side photo modes (see
   docs/camera-plan.md), drop detection (gyro events through a sensor
   service).
