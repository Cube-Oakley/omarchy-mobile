# OnePlus 13: stock's camera algorithms (night, HDR, super-resolution)

Start with the [camera guide](camera.md) for the final configuration, source
map and later fixes. These dated notes record experiments, including failures
and superseded approaches. Paths under `out/` and on the test handset refer
to private artifacts. Labels such as `artifact-012` and `run-002` replace
local digests and identifiers. Equal labels preserve comparisons. They
cannot be used as checksums. Build scripts retain their actual source pins.

## October 16 checkpoint

The goal was to run the stock Night, HDR, super-resolution and AI passes
in Omarchy Camera.

At this checkpoint stock Turbo HDR, telephoto HDR, seven-frame
Hybrid RAW at 120×, and the stock AI-HD encoder/UNet/decoder/blending pipeline
all process real captures under native Linux in the isolated camera lab.
The AI-HD stage completes in roughly 1.5–2.1 seconds on the saved oscilloscope
capture, returning a 4096×3072 image. This is actual stock model execution;
image-quality parity with the stock app remains unverified.

A FastRPC last-close reference cycle retained about 2 GiB of DSP address
space after earlier interrupted runs, preventing the AI encoder from loading.
The leak is diagnosed and reclaimed, and a permanent close-path fix now runs
in the diagnostic CDSP driver. Three deliberately interrupted QNN jobs leave
zero orphan contexts, followed by exact numerical QNN and full AI-HD passes.
The launcher also now preserves more than 16 explicitly requested environment
variables, fixing silently dropped GPU/DSP settings.

Capture planning now follows the stock 120× Hybrid RAW decision, including
six precollect frames and its prepared seventh RAW frame. A transitional
`aps-photo-lab.sh` job now completes fresh preview → stock decision → RAW →
processed NV21 at both 1× and 120×. It uses separate preview/RAW sessions.
The native StockCamera backend now has opt-in integration, tested headlessly
at 1× and 120× with preview recovery and cancellation. The installed camera
plugin has not been replaced or enabled with this prototype. Stock JPEG also passes
fresh 1×/120× jobs, preserving EXIF and the Ultra HDR gain map, with recorded
capture time and all four right-angle orientations. The full QML module also
passes private captures at 3×, 30× and 120×. A genuine night-mode session now
captures and processes its five-frame RAW16 HDR and eight-frame dark-scene
plans with stock JPEG/gain maps. Missing AIS processing metadata was isolated
and corrected; broader scenes and matched stock quality remain unvalidated.
Stock APS now stays initialized between each job's decision and processing.
An opt-in native viewfinder receives live preview during processing, with
hidden Adreno GPU rendering verified for Photo, Night and 120×. Initial setup
still uses separate sessions, and another shutter remains unavailable until
completion. Bounded adaptive autofocus now waits for actual lock instead of
assuming a fixed number of frames guarantees it. See the latest checkpoints
for measured timings, build identities and outstanding integration work.

**Full parity remains unfinished.** Remaining work includes stock-reference
quality comparisons, production capture integration in Omarchy Camera,
night and other modes, production service/kernel packaging, and broader
reliability/performance validation. Earlier sections preserve failure history;
use the latest checkpoints below for current results. Private pixels and
proprietary artifacts stay in ignored `out/` or private phone archives and
must not be committed.

## Where stock runs them (October 16)

Not in the camera HAL. The HAL (CamX, already running in the camera lab)
delivers frames; OPLUS's camera app runs the algorithms in its own process:

- **OplusCamera** (`/product/app/OplusCamera`) uses the shared library
  `com.oplus.camera.unit.sdk` ("OCS", OPLUS's camera unit SDK:
  `my_product/product_overlay/framework/com.oplus.camera.unit.sdk.jar` and
  `...sdk.adapter.jar`, extracted from the October 12 `super.img` into
  `out/aps-survey/parts`, decompiled with jadx 1.5.1 into
  `out/aps-survey/jadx-com.oplus.camera.unit.sdk*`).
- Its `com.oplus.ocs.camera.consumer.apsAdapter.APSClient` drives "APS"
  (OPLUS's algorithm processing system) through JNI:
  `system_ext/lib64/libAPSClient-cmd-jni-extension.oplus.so` (a public
  system_ext library), which `dlopen`s `/odm/lib64/libAlgoProcess.so` (the
  APS core, 6.6 MB) into the app's process.
- The APS core and `libAlgoInterface.so` (59 MB: the algorithm table, night
  EV lists `AINIGHT_EV_LIST*`, HDR, bokeh) load the algorithm plugins in
  `/odm/lib64`: ArcSoft's `libarcsoft_turbo_fusion_raw_super_night.so`
  (106 MB), `libarcsoft_turbo_hdr_raw.so`, `libapsultrahdr.so`, OPLUS's
  `libaiboost_sr.so`/`libaiboost_qnn_sr.so` (super-resolution, Hexagon NPU
  through QNN), `libSuperRaw.so`, bokeh, beauty and more.
- Their needs: gralloc buffers (mapper 4.0, `libgralloc.qti`), camera
  metadata, Qualcomm's offline camera AIDL
  (`vendor.qti.hardware.camera.offlinecamera`), GLES/EGL (stock's are
  Adreno/KGSL; here Mesa built for Android, as Waydroid uses), and for the AI
  models the CDSP/NPU (QNN HTP over FastRPC; numerical execution now verified
  in the isolated diagnostic described below).
- `libsuperNight.oplus.so` (system_ext) is a MediaTek leftover (it loads
  `libsuperNight_mtk.so`), not this phone's path. `vendor/bin/loadalgo` is
  Qualcomm's secure-PD loader, unrelated.

## The client protocol

`APSClient` natives: `createClient(Object)`, `destroyClient()`,
`transact(int code, Map in, Map out)` plus typed ones (`algoInit`,
`addFrameBuff`, `processImages`, `setParameters`, `stop`, `unint`,
`exchangeBuffer`, `releaseBuffer`, `attach/detachPreviewSurface`).
`APSClientWrapper` sends transact codes: 2 create, 3 destroy, 4 init,
5 uninit, 6 addFrameBuff, 7 processImages, 8 previewDecision, 9
addPreviewFrameBuff, 11 setRequestMetadata, 12/13 attach/detach preview
surface, 14 stop, 15 clear, 16 releaseBuffer, 17 getRuntimeInfo, 18
setEnableAPSPipeline, 19 setEnableAPSAlgoNode, 20 beforeCapture,
22 startCapture, 23 getAPSVersion, 24 getDumpAlgoList,
26 executeDeferJob, 27 collectFluencyData. The JNI library
turns the maps into the core's structures and calls it through a table
(`gAPSAdapterOps`) of `libAlgoProcess.so` symbols.

## Progress

1. **The APS core loads in the camera lab** (October 16): a small NDK test
   (`out/aps-survey/aps-load.c`) `dlopen`s `libAlgoProcess.so` and
   `libAlgoInterface.so` with the lab's libraries in system-first order
   (vendor-first fails: system `libgraphicsenv` needs the system
   `libbase`), and finds `createClient`, `captureCreateClient`,
   `ApsAlgoFuncEntry`, `APSProcessCaptureFrames`, `addPreviewFrameToAPS`,
   `setOnTransactCallback`, `setRequestActionCallback`.

## October 16 follow-up: native APS lifecycle and real Mesa rendering

**Full stock processing is not ported.** This initial checkpoint established
a reproducible native APS diagnostic and an isolated GLES path. Actual
mirror processing was subsequently verified as documented below. The
existing Omarchy camera service remains unchanged.

### Recovered failure

The uncommitted ART experiment was further along than the original note:
`out/aps-survey/probe/`, and on the phone `/root/op13-dev/artrun.sh`,
`art-lab-setup.sh`, `/tmp/art-run.log` and `/tmp/art-crash.log`.
It loaded the OCS SDK and called `APSClient.connect(2)`, then aborted with
`JNI DETECTED ERROR IN APPLICATION: obj == null`. The stack passes through
`convertJMap2NMap` in the extension JNI library (+0x7b05c), its `onTransact`
(+0x76eec), and `ApsCallbackSetUxThread::callbackToCamUnit` in APS. This
happens during the startup scheduling callback, before image processing.
It does not establish an HDR or NPU failure. The earlier config decode also
failed its caller check; the experiment fell back to APS switch version 2.

### Native command ABI

`adapter/userspace/camera-stock/aps-probe.cpp` uses `libAlgoProcess.so`'s
exported `onTransact`, not the JNI library. Its inspected signature is:

```cpp
using Map = std::map<std::string, std::vector<std::string>>;
int onTransact(int code, Map &in, Map &out);
void setOnTransactCallback(int (*callback)(int, Map &, Map &));
void setRequestActionCallback(void (*callback)(int, Map *, Map *));
```

These are Android platform libc++ (`std::__1`) containers, not glibc's
libstdc++ or unmodified NDK libc++ (`std::__ndk1`). The build helper follows
the existing camera client's platform-header setup. Exported `g_Key*`
strings provide the command keys; the probe checks their expected spelling.
This is a private ABI inspected on CPH2655_16.0.10.501, with core SHA256
`2703cca48249c5a30648c8a018981b6a9b09da5e2474ff4fc412ae509ec94eda`.
The returned protocol version alone is not a firmware/ABI compatibility check.

Measured as cameraserver UID 1047 on the running mainline kernel:

- Code 23 returns `V001.000.000`.
- Code 24 returns **41 preview and 97 capture registry entries**, even
  without creating a client. Capture includes `algo_hdr`, `algo_raw_hdr`,
  `algo_supernight`, `algo_ai_night`, `algo_ai_sr`, `algo_raw_sr`,
  `algo_turbo_hdr`, `algo_hybridraw`, `algo_aimoon` and `algo_superairaw`.
  This is the library's registry, not a list of operational device features.
- Code 2 returns `create_result_INT_BASIC_ = 0`; code 3 returns 0 and exits
  normally. Lifecycle also passes with the private Mesa setup below.
- Both callbacks must be registered. Omitting the request-action callback
  causes a null indirect call at `app_cmd_create` +0x5f8 (library +0x2b9964).
  Request 14 asks for `jni_data_bool_heif_appflag`; the native probe answers
  0 because it has no Java HEIF encoder.
- **The callback implementation is deliberately incomplete.** JVM attach
  requests (8) receive no fake `JNIEnv`; the core reports `env is NULL`
  twice during lifecycle. Detach (9) needs no action. Unknown actions fail
  the diagnostic. Buffer/metadata callbacks must be implemented before
  feeding any images. Do not copy these lifecycle callbacks into production
  and interpret them as working processing callbacks.

Use **vendor-first** library order with the existing C++ shim. The initial
system-first load test was enough for `dlopen`, but selected a failing
MediaTek mapper fallback during lifecycle. Vendor-first plus
`omarchy-android-cxx-shim.so` resolves the system EGL `libbase::Join` needs
and selects `mapper.qti.so`. It still reports the unavailable mapper V4
before falling back to V5. Missing gamma JSON and preview-decision enum
warnings remain; no claim is made that tuning initialization is complete.

### Accelerator tests: check output, not just return codes

`aps-runtime-probe.c` tests an EGL pbuffer clear/readback and an OpenCL
kernel that transforms 64 integers and checks every returned value.

| Test in camera lab | Observed result |
|---|---|
| Stock EGL initialization | Reports success |
| Stock GLES clear/readback | Fails: empty renderer, black pixel instead of red, no GL error |
| Stock OpenCL enumeration/context | Reports one GPU and creates a context |
| Stock OpenCL kernel/readback | API calls return success, but output verification fails |
| Installed Android Mesa EGL/GLES | Pass: `Adreno (TM) 830`, red pixel readback |
| CDSP/NPU | No CDSP remoteproc or FastRPC device; only ADSP and modem running |

The stock GPU tests show an unusable path in the current lab. They do not
by themselves identify the exact internal driver failure. `/dev/kgsl-3d0`
is absent; mainline exposes `/dev/dri/renderD128`. The lab's `libgsl.so`
matches its stock copy, so this result is not from a replaced GSL stub.

`scripts/camera-stock/aps-probe-lab.sh --mesa ...` enters a **private mount
namespace** within the lab, overlays vendor libraries with the already
installed `/opt/oneplus13-waydroid-mesa/gpu` package, gives that process
`ro.hardware.egl=mesa`, and exposes DRM. The production provider retains its
Adreno property and original libraries. Tests have a 30-second timeout and
five-second kill grace. A busy overlay is left for namespace teardown,
with its temporary backing directory reported rather than removed while
in use.

Mesa warns that its selected gralloc does not support `lock_ycbcr`. The
passing RGBA pbuffer test **does not prove** stock YUV/UBWC import, fence
handling, shaders used by APS, or stock OpenCL compatibility. The installed
Mesa package provides GLES/Vulkan, not an OpenCL replacement.

### Reproduce

From the repository root, using the existing local stock extraction and NDK:

```sh
bash devices/oneplus13/adapter/userspace/camera-stock/build-aps-probes.sh \
    devices/oneplus13/out/aps-probes
```

Copy `aps-probe` and `aps-runtime-probe` from that output directory to the
phone's `/run/cam-hal/data/local/omarchy-aps/`, readable/executable by UID
1047. Run the helper on the phone as root, or send it through the existing
USB SSH wrapper:

```sh
devices/oneplus13/out/native-probe17/arch-session/ssh \
    'bash -s -- --inventory' < devices/oneplus13/scripts/camera-stock/aps-probe-lab.sh
devices/oneplus13/out/native-probe17/arch-session/ssh \
    'bash -s -- --lifecycle' < devices/oneplus13/scripts/camera-stock/aps-probe-lab.sh
devices/oneplus13/out/native-probe17/arch-session/ssh \
    'bash -s -- --mesa --egl' < devices/oneplus13/scripts/camera-stock/aps-probe-lab.sh
```

Use `--egl` or `--opencl` without `--mesa` for the stock-driver negative
tests. Nonzero exit means the test failed; retain its log. Local evidence
is in `out/aps-probes/{inventory,lifecycle,egl,opencl,mesa-egl,mesa-lifecycle}.log`.
The programs are diagnostics, intentionally outside the production camera
installer and boot service. Proprietary code/configuration stays in `out/`.

### Feasibility and next implementation boundary

The architecture is viable: native Omarchy UI → camera bridge → stock
CamX plus an isolated Bionic APS worker, on the native Linux kernel. The
worker need not run the stock camera APK. However, **all stock features
cannot yet be promised**, and increasing the zoom slider is not a port of
stock super-resolution.

1. **Extend the verified processed still to HDR/night/SR before adding modes.** The current bridge
   configures YUV preview plus JPEG stills (or YUV video). Add a separate
   experimental RAW/YUV burst client, preserving full result metadata,
   physical camera IDs, exposure/gain, timestamps and buffer fences. Match
   stock's session settings and APS init parameters; acquire a stock capture
   trace for HDR/night/SR instead of guessing tag values. Existing
   `ApsInitParameter`, `APSClientWrapper` and `ApsParameters` decompilations
   are local protocol references.
2. **Finish native ownership/callbacks and offline processing.** Implement
   buffer import/release, metadata translation, asynchronous completion and
   errors. Either provide the genuine JNI environment where required or
   implement the equivalent native buffer operations; no fake pointers.
   Validate Qualcomm offline camera RAW-to-YUV and allocation/fence behavior
   before attempting ArcSoft's burst pipeline.
3. **GLES path now has a proven starting point.** Validate actual HAL
   buffers against Mesa's mapper/import path. Separately identify which
   plugins require OpenCL and supply a working implementation or a
   stock-supported CPU/GLES path. A GLES success cannot substitute for that.
4. **AI processing requires separate CDSP bring-up.** Stock has QNN HTP
   V79 stubs and skeletons; neither their presence nor an available CPU
   backend makes the stock SR models runnable. Bring up CDSP, its firmware,
   FastRPC domain and matching model runtime, then verify a real inference.
   Qualcomm describes the host/stub/FastRPC/skeleton dependency in its
   [Hexagon runtime explanation](https://www.qualcomm.com/developer/blog/2026/10/how-ai-models-reach-hexagon-npu-qairt-fastrpc-hexagon-explained).
5. **Expose only demonstrated features.** Compare stock versus native
   results on the same scene, check ghosting/exposure/focus and memory use,
   then add capability flags and UI modes. HDR gain-map output, video HDR,
   slow motion and still HDR are separate validation targets. Slow motion
   still has the independently documented CamX pipeline/queue problem.

## October 16 continued: real Java/JNI lifecycle and camera metadata

The owner confirmed the target is **full stock feature and quality parity**,
preferably in Omarchy Camera, with the stock APK as an acceptable fallback.
That target remains unfinished. No HDR/night/SR image has passed through APS,
and no image-quality comparison has been made. Production camera binaries,
boot services, kernel and firmware were not changed during these experiments.

### The original ART startup failure is understood and bypassed

The scheduling callback (code 11) calls `ApsUtils.isSystemCamera()`, which
dereferences a null Android application Context through `getPackageName()`.
The exception comes through `CameraPerformance.setThreadValue()` and
`APSClientCallback.processSetUxThread()`. Vendor JNI then ignores the pending
exception and aborts in `convertJMap2NMap`. This is **not** evidence of an
uninitialized HashMap or an accelerator failure.

`aps-sdk-shim.c` skips only that Android scheduling hint in this standalone
host. It leaves the real SDK's Java/JNI conversion, JVM attach/detach and
image callbacks intact. Other callbacks delegate to the original symbol;
this delegation is not yet verified with image-processing callbacks.
Normal Linux scheduling remains in effect. The runner checks both core and
JNI library hashes; this is a private, firmware-specific ABI.

The second independent startup problem was library loading: adding
`/apex/com.android.art/lib64` to `LD_LIBRARY_PATH` loaded ART again in the
default namespace, beside the proper ART namespace. `JVM_NativeLoad` then
hit a null Runtime. Keep APEX libraries out of `ENTER_LIBS` and use the
generated stock linker configuration. Keep the full stock BOOTCLASSPATH,
including `oplus-framework.jar`; add OCS and the harness to it so JNI is
loaded as a platform component. Removing OPLUS framework or using an
isolated application classloader fails for separate reasons.

Measured with the repository Java/C probe on the phone:

- `connect(2) = 0`, version `V001.000.000`, `destroy(2) = 0`, exit 0.
- Java/JNI registry query returns 41 preview and 97 capture entries. Code
  24 requires `getdumpalgolist_params_INT_BASIC_` = 0 or 1; an empty input
  map does not enumerate algorithms.
- Exceptions are printed locally and exit nonzero. Uncaught exceptions
  otherwise enter Android's absent system_server crash-reporting path.
- Gralloc, gamma JSON and preview-decision warnings still occur. Successful
  lifecycle is not successful processing.

### Actual metadata, without disturbing the active camera

`cam-aps-snapshot.cpp`, built by `build-client.sh`, reads characteristics
without opening a capture session or replacing the provider callback. It
exports validated native metadata, the full provider tag registry, and the
OPLUS-specific APS name/ID map embedded in characteristics. Public physical
IDs use their own device's characteristics; hidden IDs use the logical
device's `getPhysicalCameraCharacteristics()`.

The rear logical camera snapshot contains:

| Camera | Metadata bytes | Entries |
|---|---:|---:|
| Logical index 0 | 220,568 | 186 |
| Physical 3 | 219,480 | 195 |
| Physical 2 | 216,848 | 195 |
| Physical 4 | 216,040 | 194 |

The embedded APS map contains **1,271 name/ID pairs**. It is different from
simply listing every provider vendor tag. Files are created exclusively,
never overwritten. A `.complete` marker is written last; partial snapshots
without it must not be consumed. This is static metadata only, not burst
frames or per-frame capture results.

The Java probe's `--metadata PREFIX` imports the snapshots into real
`CameraCharacteristics`, using the validated same-firmware
[CameraMetadata Parcel format](https://android.googlesource.com/platform/frameworks/av/+/master/camera/CameraMetadata.cpp).
It checks pixel dimensions and APS tag-map consistency. This establishes a
native HAL → Java metadata path without fabricated native pointers.

### Capture initialization: vendor namespace and Binder now working

The saved `--init PREFIX APS_ALGORITHM` test uses the genuine Java/JNI client,
real static metadata and the nonempty APS vendor map. The earlier run with
the registry label `algo_rotate_mirror` returned zero and exited normally,
but selected no algorithm. Real capture identifiers require the **`aps_`**
prefix (`aps_algo_rotate_mirror`), as defined by the stock SDK's ParameterKeys.
The harness now rejects bare registry labels and checks the corresponding
registry entry. Command acceptance alone does not establish node execution.

- The correct vendor-map key is
  `algoinit_vendorTagIds_STRING_BASIC_ARRAYVALUE_`. The core dereferences
  the first vector element before dispatching each key. Supplying an empty
  String array segfaults at `libAlgoProcess.so + 0x2ba2d0`, even though the
  Java wrapper only checks for null. Use the actual exported map.
- `CameraMetadataNativeWrapper` is an optional legacy lookup: JNI falls
  back to `APSClient.getMetadataPtr(Object)`. The harness checks that this
  real SDK fallback returns a nonzero pointer for imported metadata.
- Merely creating a vendor namespace did not fix Binder: the original
  default preload exported `AServiceManager_*` wrappers. APS bound to those
  wrappers, whose `RTLD_NEXT` reached **system** Binder. This explained the
  offline-service wait even when a direct private-namespace lookup worked.
- `aps-art-shim.c` retains the existing compatibility code but renames its
  four Binder wrappers so they cannot intercept APS. The private vendor shim
  retains those wrappers, has `DF_1_GLOBAL`, and explicitly depends on
  `libbinder_ndk.so` so its `RTLD_NEXT` can reach vendor Binder. A separate
  global C++ shim supplies the already-used libbase compatibility symbols.
- `aps-linker-config.py` adds the configured `omarchy_aps` namespace, sharing
  only Bionic libraries with default. `aps-worker-loader.c` routes APS and
  vendor SP-HAL loads there, starts its vendor Binder thread pool, and checks
  both allocator and offline-service lookup. ART remains system-first.
  The helper mounts the generated config privately, without remapping the
  lab's Binder devices or editing its shared linker config.
- Logs now show both services found and `mapper.qti.so` loaded, with no
  MediaTek fallback or offline lookup wait. The mapper-V4 warning remains
  despite successful mapper-V5 buffer allocation; actual offline RAW-to-YUV
  processing is still untested.
- Ultra HDR still reports missing `compressNV21External` and
  `applyGainmapExternalAPI`; the extracted library has other JPEGR/gainmap
  exports. Whether these missing exports are required for this firmware's
  selected path is unresolved. No replacement stubs were added.

`aps-worker-buffer.c` allocates through vendor `libnativewindow`, converts
through ART's genuine HardwareBuffer JNI APIs, and maps through the vendor
mapper again. `--buffers` verifies every RGBA and YUV420 sample, plus plane
geometry and unlock fences. Both formats pass. This does not establish EGL
buffer import or algorithm output. Lifecycle/init evidence is saved in
`out/aps-sdk/worker-{init,buffers}.log`.

### Real YUV capture and verified SDK input

`cam-aps-burst.cpp` opens a bounded experimental session without replacing
the provider callback. It saves complete result metadata, request and static
metadata, any returned physical-camera results, and canonical planar I420
samples. It keeps all buffers until the session closes. Unlike the generic
test-client callback, it refuses timed-out fences, unread FMQ payloads,
duplicate metadata tags, HAL errors and missing final results. Sensor and
shutter timestamps must match, and exposure time and sensitivity must exist.

Native handles are imported with the documented VNDK
`AHardwareBuffer_createFromHandle(..., CLONE, ...)` C API; actual mapper
plane/pixel strides are used. No private GraphicBuffer C++ layout or presumed
NV12/UBWC offsets are used. A fresh output directory is mandatory, and its
`complete` manifest is written last. The runner refuses an active Omarchy
camera socket connection and requires the lab's existing inline-metadata
configuration. It does not change camera services or their properties.

The first test captured three 640×480 frames after 12 warmup requests:
frames 12–14, 8,333,327 ns exposure, ISO 465, matching timestamps about
33.3 ms apart. The exported image was visually checked for correct color
and recognizable scene detail. Warmup count alone is **not** evidence that
AE/AF converged. That first test used default preview requests. The collector
now uses 12 preview requests followed by genuine STILL_CAPTURE requests,
explicitly requesting JPEG orientation zero. It saves both request templates.
This is still not a recovered stock HDR/night/SR capture plan.

`ApsFrameInput.java` reconstructs actual CaptureRequest/CaptureResult objects
from these same-firmware files, preserving frame number and sensor metadata.
It replays I420 into new vendor HardwareBuffers, then reads back and compares
every sample. All three frames pass, and the SDK's metadata-pointer accessor
works on the resulting CaptureResults. Logs: `out/aps-sdk/burst-v1.log` and
`frames-v1.log`; private captured images stay under ignored `out/aps-sdk/`.
This diagnostic copy path establishes correctness; production should pass
owned buffers directly and avoid the disk/CPU copies.

The full-resolution repeat also passes: three **4096×3072** frames, with
all 56,623,104 YUV samples checked across the three images and matching
CaptureResult metadata accessible to the SDK. Evidence:
`out/aps-sdk/burst-full-v1.log` and `frames-full-v1.log`. Negative fixtures
with a mismatched timestamp and truncated pixel file both exit 1 with the
expected validation error, before allocating the input image. Linker-config
generation rejects duplicate namespaces and missing system sections; runner
argument checks, builds and `git diff --check` pass. Provider PID 2965 and
bridge PID 2970 remain alive, with the bridge socket listening after tests.

### First genuine APS transform: exact output verified

`ApsProcessProbe.java`, invoked through `--process`, hosts APSClient on a real
HandlerThread and registers the SDK BufferCallback interface. Capture results
arrive through the stock JNI → APSClientCallback → EventHandler path. All
image/JVM callbacks remain genuine; only the earlier Context-dependent
scheduling hint is skipped. Input ownership is retained through destruction.

The test selects **`aps_algo_rotate_mirror`**, sends one imported real still
with matching CaptureResult, and requests horizontal mirroring. It requires
the expected timestamp, dimensions, packed NV21 layout, no reported error,
and exact equality of every sample against an independently computed mirror
of the input. Symmetric inputs that cannot distinguish mirroring from
passthrough are rejected. `complete` is written only after output verification
and successful uninit/destroy/event-loop shutdown. This tests a single frame
from the saved burst, not multi-frame fusion.

Observed results:

| Input | Result |
|---|---|
| 640×480 real still | Exact horizontal mirror; all 460,800 samples match |
| 4096×3072 real still | Exact horizontal mirror; all 18,874,368 samples match; exit 0 |
| Earlier preview-only result | Refused before APS init: required orientation metadata absent |

Full-resolution evidence: `out/aps-sdk/process-still-full-v2.log`; input and
output remain private on the phone at `burst-still-full-v1` and
`process-still-full-v2` under `/data/local/omarchy-aps/`. Small-image output and
independent pixel comparison are retained locally in `out/aps-sdk/`.

Important recovered protocol details:

- The registry's `16:algo_rotate_mirror` is a label, while capture lists need
  `aps_algo_rotate_mirror`. The wrong name silently returned valid image data
  without selecting the node. Debug logs now prove node 16 registers and runs.
- APS requires `buffer_input_stride` and `buffer_input_scanline`. Without
  them it returned repeated-row corruption with successful API results.
  `yuvLayout()` derives geometry from actual mapper planes and rejects
  unsupported layouts. The 640×480 allocation is NV21 with stride 640 and
  **512** scanlines; 4096×3072 has stride 4096 and 3072 scanlines.
- `mirror_enable` is numeric text (`"1"`) on this native path. `"true"`
  caused an uncaught `std::invalid_argument` in `stoi`. The isolated worker
  exited 134; no systemd core was available, and memory was ample. Changing
  only that value removed the abort.
- The node reads **ANDROID_JPEG_ORIENTATION (0x70003)** from capture-result
  metadata. Preview-only results lacked it, so the real node logged
  `get angle is null!` and returned unchanged pixels. Still requests with
  orientation zero produce the genuine HAL field and enable processing.
  The harness refuses missing orientation instead of manufacturing it.
- Code 7's nonnegative result is an image-memory estimate, not a zero-only
  success code: 640×480 returned 0, 4096×3072 returned 18, matching the core's
  logged MiB count. Output verification and teardown determine test success.
- `resultinfo_algoInterface_init_done` belongs to preview pipeline node
  notification; capture-only init emits no such event. Capture commands use
  the core's queue. Requiring this preview callback prevented all submission.
- `APS_DEBUG=1` enables stock diagnostics through privately copied/bound
  properties. Production properties remain unchanged. This exposed genuine
  bypasses that ordinary error-level output did not explain.

Next implementation at this checkpoint: recover preview-decision/capture-plan
context and bring up HDR/RAW burst processing (see the newer checkpoint below).
Even the successful mirror run logs
missing `captureProcessDataInfo` for its identity/sequence; that context can
matter for more complex algorithms. RAW capture, tuning/session parameters,
burst selection, GPU buffer import, OpenCL and CDSP/QNN remain unfinished.
The mirror node is a CPU path and supplies no accelerator or quality-parity
evidence. Optional gamma JSON and Ultra HDR export warnings also remain.

CDSP is not necessarily a new driver port: the local `out/linux-op13-p21`
tree already contains SM8750 CDSP PAS, memory and FastRPC nodes in
`sm8750.dtsi`, and the reference MTP enables them with `cdsp.mbn` and
`cdsp_dtb.mbn`. The built config has `QCOM_Q6V5_PAS=m` and `QCOM_FASTRPC=m`.
Our device leaves the CDSP remoteproc disabled. A device-specific firmware,
reserved-memory and context-bank audit followed by a controlled test boot
is the next hardware step; successful boot and QNN inference are untested.

### Stock configuration, RAW10 decisions and transport checkpoint

The stock SDK configuration decode failure is resolved without replacing the
decoder or modifying proprietary binaries. Its native stack check expects
`UpdateHelper.getValidConfigData` → `getConfigString` → `OplusStringJNI.getString`.
Calling `getConfigString` reflectively failed with `match trace failed`;
reflectively invoking the normal `getValidConfigData(Context, String)` entry
works. The diagnostic supplies a `ContextWrapper` implementing only
`getFilesDir`, using a new empty temporary directory so no stale RUS update is
selected. The genuine loader reads `/odm/etc/camera/config/oplus_camera_algo_switch_config`.
`--config NEW_FILE` saves normalized JSON after checking required fields;
the Android parser accepts the stock file's comments.

Recovered config: file version **15.001**, APS version **6**, APS mode **1**
(full), 20 capture modes. Rear `common` enables 24 algorithms, including
`aps_algo_ai_sr`, `aps_algo_ice_ainr`, `aps_algo_hybridraw`, `aps_algo_turbo_hdr`,
`aps_algo_merge_hdr`, `aps_algo_mfnr`, CFR and mask refinement. Legacy
`aps_algo_hdr`, `aps_algo_raw_hdr` and `aps_algo_supernight` are disabled in
this mode. Choosing algorithm names merely because they sound like the
desired feature would therefore select the wrong stock pipeline.

`ApsProcessProbe --decision` now loads this config, connects with version 6,
initializes the actual enabled rear-common list, and replays saved real
capture results through command 8. It passes measured zoom and current
`MemAvailable` bytes, with common-mode feature flags explicitly set. The
SDK's returned key/value array contains repeated keys; stock converts it
with last-value-wins semantics. The diagnostic does the same, logs duplicates,
and saves sorted response TSVs alongside the exact configuration used.

Evidence in ignored `out/aps-sdk/`:

- `config-v2.log`: genuine decode and clean process exit.
- `decision-v2.log`: mirror-only initialization produced an empty algorithm
  list, one YUV frame, even though the scene label said MFNR.
- `decision-v3.log`: real config changes the same three metadata replays to
  **five RAW10 frames (format 37)**, four precollected/ZSL frames, bracket
  mode 25, feature 48, scene 34, `ALGO_TURBO_HDR_DAYTIME_NOLINT`, and
  `aps_algo_turbo_hdr,aps_algo_cfr,aps_algo_mask_refine`. All code-8 calls and
  uninit/destroy return successfully. No HDR pixels were submitted or produced.
- Full initialization also reaches ODNN/QNN HTP and fails opening FastRPC
  domain **3**: no CDSP device, `DspTransport.createUnsignedPD failed`, backend
  setup error 14001. This is now an observed runtime dependency, not only
  a library-string inference. Command success does not imply backend health.

Decision limitations: this is metadata replay with a minimal application
parameter map, not a validated stock shutter sequence. `sequenceid=0`,
capture surface/intent `-1`, and `g_seStep has not been initialized` remain.
The core initializes EV step from real static metadata in preview-frame
processing or `startCapture`; static capture init alone does not populate it.
The complete preview context, `beforeCapture`, sequence identity, vendor
request tags and precollection still need reconstruction. The UI must not
advertise HDR based on these decision responses.

`cam-aps-burst ... --raw10` now checks the advertised format/size, requests
RAW10/SENSOR, rejects HAL format substitution, retains buffers through close,
and copies packed rows using the mapper's actual byte stride. No private
native-handle geometry is guessed. Both single-frame and five-frame runs
passed at **4096×3072**, after 12 preview warmup requests followed by still
requests. Mapper: one plane, row stride **5120 bytes**, pixel stride **0**.
The complete manifest records `format=RAW10`, `dataspace=SENSOR`; request,
static and full merged result metadata accompany each capture.

`burst-raw10-v1.log` records the one-frame test. Its 15,728,640-byte payload
unpacks to 12,582,912 samples, 962 distinct values, range 62–1023, no zero
samples; this checks nonconstant packed data, not color or quality parity.
`burst-raw10-v2.log` records five matched frames (12–16). The Java/JNI
transport now accepts RAW10 or I420 manifests and allocates corresponding
vendor buffers. `raw10-frames-v1.log` verifies every byte of all five RAW10
payloads after vendor → Java → vendor round-trip and verifies real result
metadata access through the stock SDK. The mirror diagnostic rejects RAW
input; `process-still-full-v4.log` rechecks the exact full-resolution YUV
mirror after this transport extension.

Reproduction (in the existing idle lab, after building/staging the tools):

```sh
bash aps-sdk-probe-lab.sh --config /data/local/omarchy-aps/NEW-config.json
APS_DEBUG=1 OMARCHY_LOG_PRIORITY=3 bash aps-sdk-probe-lab.sh --decision \
  /data/local/omarchy-aps/main0-tags /data/local/omarchy-aps/burst-v1 \
  /data/local/omarchy-aps/NEW-decision
bash aps-burst-lab.sh 0 4096 3072 5 /data/local/omarchy-aps/NEW-raw --raw10
bash aps-sdk-probe-lab.sh --frames /data/local/omarchy-aps/NEW-raw
```

The five-frame raw collector validates ordinary HAL captures only. It does
**not** yet implement the decision's four-frame ZSL precollection, bracket
mode 25, or the stock request-tag sequence. Do not feed this dataset to
Turbo HDR while claiming it matches a stock capture plan.

CDSP audit started: the captured stock live DT and mainline `sm8750.dtsi`
agree on CDSP reserved memory `0x9d200000 + 0x1900000` and DTB memory
`0x9eb00000 + 0x80000`, and sampled compute context-bank stream IDs match.
Stock assigns different `pd-type` values to compute banks (1, 7, 9).
The existing ADSP-specific FastRPC selection patch accepts only types 1–3
when enabled; it must not be blindly enabled for CDSP. Firmware segment
fit, all context banks and device boot remain to be checked. No kernel,
device tree, firmware, production service or UI changes were deployed.

Next work: reconstruct and validate preview/precollection/`beforeCapture`
context, collect exactly the requested RAW sequence, and process it through
the selected stock nodes. In parallel architectural terms, CDSP/FastRPC/QNN
and functional GPU/OpenCL imports remain necessary for AI parity. Compare
real outputs against matched stock reference captures before integrating
features into Omarchy Camera.

### APS 6 parallel capture processing checkpoint

The version passed to `APSClient.connect(int)` matters beyond Java callbacks.
`APSClientWrapper.create` reads `getAlgoSwitchVersion()` and sends it in
transact code 2. Core logs prove that version 2 creates `APSManager`, while
version 6 creates `APSCaptureManager`. Earlier mirror successes used version
2; they did not prove that the newer parallel capture path worked.

`--process` now defaults to the decoded stock version **6**, while retaining
the mirror-only algorithm selection for an independently checkable result.
`--process-legacy` preserves the earlier version-2 baseline. `--process-v6`
is an alias for the default. New completion manifests record `aps_version`.

On the genuine version-6 path, the original one-frame parameters omitted
`capture_frame_count`, `capture_request_num` and `meta_index`. The first test
logged **capture frameNum: 0**, missing orientation during processing, and
returned pixels that failed the exact mirror comparison. The corrected
single-frame diagnostic passes all three fields as 1 and issues the SDK's
`beforeCapture` command after `startCapture`, before adding the real buffer.
No result metadata is fabricated.

Evidence: `out/aps-sdk/process-v6-v3.log` and `process-v6-v4.log` both exit 0
and pass all **18,874,368** samples. Logs show `APSCaptureModeManager`
constructing its pipeline, executing parallel `rotateMirror` INIT/PROCESS,
and using the real metadata orientation 0. The core reads the real static
AE compensation step **1/6** during `startCapture`. The `v4` completion
manifest explicitly records `aps_version=6`. This extends verification to
the capture manager needed for stock HDR/AI features; it still does not
verify those algorithms or the stock shutter sequence.

The stock producer discards `beforeCapture`'s integer result. This firmware
returns **-1** even while the native call invokes preview-decision hooks;
the diagnostic preserves and prints that result rather than treating it
as proof of success. Exact output pixels and completed teardown remain the
success criteria. Capture-trigger strategy lookup warnings and the missing
preview configuration warning during teardown remain unresolved. They
cannot be dismissed merely because this CPU transform works.

Initialization, processing and decision parameters now include measured
`MemAvailable` and `MemTotal` bytes from `/proc/meminfo`. Without these, the version-6 start
hook logged `isLowMemory:1, availMem 0, totalMem:0`, which could alter the
real capture plan. Stock `ApsUtils.getTotalMemory` also reports bytes.
Total memory must be supplied at initialization, as
`ApsPreviewAdapterImpl.init` does; setting it only on `startCapture` left
the native total at zero. `process-v6-v6.log` verifies `isLowMemory:0`,
available memory 11,204,714,496 bytes, native total 14,866,000,000 bytes,
and the exact APS 6 full-resolution mirror PASS after the correction.

Firmware preparation advanced without changing the running device:
`out/aps-sdk/cdsp-audit/image/` contains CDSP files extracted from the
preserved `out/root-stock-20261012T054257.055213Z/partitions/modem_a.img`.
`load-audit.json` records MDT and segment hashes, sizes and load offsets.
All 14 loadable CDSP segments have the Qualcomm relocatable flag; their
combined memory span is exactly **0x1900000**, fitting the existing region
at **0x9d200000**. All nonempty split-segment sizes match the ELF headers.
The DTB payload has a **0x74dc** span within the **0x80000** region at
**0x9eb00000**. Its linked address is 0x9f200000, but it is relocatable;
the kernel's `mdt_loader.c` offsets it from the minimum linked address.
These are load-layout checks, not authentication, remoteproc boot or QNN
inference tests. The next hardware step still requires context-bank and
firmware/runtime compatibility checks followed by a controlled test boot.

### CDSP boot and native FastRPC checkpoint

The missing accelerator now boots with the original stock firmware. See
[`kernel/camera-stock/cdsp/README.md`](../kernel/camera-stock/cdsp/README.md)
for the guarded modules, exact addresses/hashes and recovery state.

The load-layout audit above did not establish that those regions were
registered in the running kernel. The current boot preparation merged the
two disabled-CDSP regions into `stock@9d200000`, leaving the remoteproc's
memory phandles unresolved. `prepare-probe-dtb.py --cdsp` now retains and
checks both regions and global-sync. A runtime overlay alone cannot restore
the early reserved-memory registry. The original tree was reproduced exactly
without this flag; with it, the same physical memory stays reserved.

RAM-only kernel build **#164**, image hash `8ca770b8…`, boot
`run-007`, keeps CDSP disabled until the guarded
module is explicitly loaded. The original **#163/test107** remains in
`boot_a`; nothing was flashed. CDSP booted in about 140 ms, published its
GLINK channels, and survived a controlled stop/start. ADSP and modem remained
running. With only the stock-matched root FastRPC bank enabled, native
capability reads returned unsigned PD support **1**, architecture **0x8c79**,
six 128-byte HVX units and an 8 MiB VTCM page. These are firmware reports,
not performance or inference results.

The stock `libcdsprpc.so` also reads the essential capabilities through the
mainline ABI. An independent Bionic build of the already-pinned Qualcomm
FastRPC source does too. Its first probe exhausted the deliberately single
context because the private probe lacked `/dev/dma_heap/system`, causing
`rpcmem_init` to open another RPC descriptor as its allocation fallback.
Providing the real DMA heap resolved that; there was no leaked context.
Stock optional driver-error-code attribute **257** returns 0xe, whereas the
upstream library reports success/value 0 for its unsupported optional
features. The harness reports that difference separately from required DSP
capabilities. No DSP replies are replaced or hardcoded.

The lab was backed up before reboot and restored. This exposed an implicit
ART prerequisite: Android init normally derives `ro.product.cpu.abilist*`
from the partition properties. The SDK runner now derives those values from
the captured `ro.system.product.cpu.abilist*` in its **private** property copy.
It also requires the Java harness's explicit completion line because
`app_process` can exit zero before entering Java. The original failed restore
attempt produced no image and is not counted as a pass.

A fresh **4096×3072** YUV capture after CDSP/FastRPC startup passed, followed
by genuine **APS 6** processing and exact mirrored-pixel comparison on that
fresh frame. Evidence: `out/cdsp-probe/{boot-cdsp-v1,fastrpc-root-boot-v1,
capabilities-v1,stock-rpc-caps-v2,upstream-rpc-caps-v2,burst-cdsp-v1}.log` and
`out/aps-sdk/process-cdsp-fresh-v1.log`. The SDK worker still has no CDSP
device exposed: these successful camera tests exercise its CPU mirror path,
while the separate capability probe exercises DSP transport.

**Updated unsigned-user checkpoint:** Bank 2 now creates the exact stock DSP
shell and returns ASID 4. Two experimental FastRPC patches add unsigned
DMA-buf heap growth (`0004`) and stock DSP queue signaling (`0005`). Native
heap map/unmap and signal lifecycle tests passed. The original QNN V79 DSP
library and queue now load; the former backend initialization errors are gone.
Numerical inference remains untested. The full APS trial has a late native
teardown FORTIFY error, so it is not a clean end-to-end pass. The runner now
fails on that error even when Java already printed its completion marker.

The isolated driver is selected while CDSP is offline. Live RPMsg channel
rebinding crashed CDSP once; controlled stop/start recovered it. ADSP and modem
stayed running and kernel taint stayed at 4608. All production boot/module
packages remain unchanged. See [the detailed checkpoint and reproduction
constraints](../kernel/camera-stock/cdsp/README.md). Current evidence is
`out/cdsp-probe/signal-driver-v1/` and
`out/aps-sdk/decision-cdsp-signal-v1.log`.

A fresh 4096×3072 capture and the original APS 6 CPU mirror operation also
passed with the signal driver active (all 18,874,368 samples matched). This
regression worker did not expose CDSP and is not an AI result.

**Still untested:** numerical QNN execution, HDR/night/SR image processing,
stock context pools and concurrent sessions. GPU/OpenCL compatibility and
stock-quality image comparison also remain open. No AI-enhanced result or
stock feature parity is claimed from successful loading and queue creation.

### Stock APK fallback assessment

The extracted APK is `com.oplus.camera`, version `6.070.215` (code 60000),
minimum API **35** (Android 15), target API 36. The current Waydroid image is
Android 13/API 33. This exact APK cannot be installed normally there without
upgrading the Android environment. Lowering its manifest version would not
supply its missing framework APIs. OPLUS framework/SDK integration, the
camera service connection and GPU/NPU support would still be needed.
The manifest marks the OCS shared library optional; that does not establish
that the desired stock processing works without it. No APK installation or
Waydroid system change was made.

### Reproduce the saved Java work

```sh
bash devices/oneplus13/adapter/userspace/camera-stock/build-aps-sdk-probe.sh \
    devices/oneplus13/out/aps-sdk
bash devices/oneplus13/adapter/userspace/camera-stock/build-client.sh \
    devices/oneplus13/out/cam-client
```

Stage `aps-sdk-probe.jar`, `aps-sdk-shim.so`, `aps-art-shim.so`,
`aps-vendor-shim.so`, `aps-cxx-shim.so`, `aps-worker-loader.so`,
`cam-aps-snapshot`, `cam-aps-burst`, `aps-linker-config.py` and the
original `com.oplus.camera.unit.sdk.jar` (named `ocs-sdk.jar`) under
`/run/cam-hal/data/local/omarchy-aps/`. The SDK runner requires the existing
ART lab's stock APEX mounts, `/var/lib/omarchy-stock/linkerconfig`, and
`/root/op13-dev/art-classpath.sh` (override with `APS_CLASSPATH_FILE`). These
were recovered from Opus's setup; automatic ART provisioning after a fresh
lab start is not yet implemented. Do not reuse the old `artrun.sh`, which
edits the shared linker configuration and adds conflicting APEX paths.

```sh
devices/oneplus13/out/native-probe17/arch-session/ssh \
    'bash -s -- --lifecycle' < devices/oneplus13/scripts/camera-stock/aps-sdk-probe-lab.sh
devices/oneplus13/out/native-probe17/arch-session/ssh \
    'bash -s -- --inventory' < devices/oneplus13/scripts/camera-stock/aps-sdk-probe-lab.sh
```

On the phone, export a snapshot with a fresh output prefix:

```sh
export ENTER_LIBS=/odm/lib64:/vendor/lib64:/vendor/lib64/hw:/system/lib64:/system_ext/lib64
export ENTER_PRELOAD='/system/lib64/omarchy-android-shim.so /system/lib64/omarchy-android-cxx-shim.so'
timeout 20s nsenter -t "$(cat /run/cam-hal-logs/lab.pid)" -m -p -r -w -- \
    /opt/oneplus13-camera-stock/bin/enter-android /run/cam-hal \
    /data/local/omarchy-aps/cam-aps-snapshot 0 /data/local/omarchy-aps/new-main
```

Then run the SDK helper with `--metadata /data/local/omarchy-aps/new-main`.
Use `--init /data/local/omarchy-aps/new-main aps_algo_rotate_mirror` for bounded
metadata-backed init/uninit, or `--buffers` for synthetic buffer transport.

Collect and validate real frames while Omarchy Camera is closed (use a new
output directory each time):

```sh
devices/oneplus13/out/native-probe17/arch-session/ssh \
    'bash -s -- 0 640 480 3 /data/local/omarchy-aps/new-burst' \
    < devices/oneplus13/scripts/camera-stock/aps-burst-lab.sh
devices/oneplus13/out/native-probe17/arch-session/ssh \
    'bash -s -- --frames /data/local/omarchy-aps/new-burst' \
    < devices/oneplus13/scripts/camera-stock/aps-sdk-probe-lab.sh
devices/oneplus13/out/native-probe17/arch-session/ssh \
    'APS_DEBUG=1 OMARCHY_LOG_PRIORITY=3 bash -s -- --process /data/local/omarchy-aps/new-main /data/local/omarchy-aps/new-burst /data/local/omarchy-aps/new-mirrored' \
    < devices/oneplus13/scripts/camera-stock/aps-sdk-probe-lab.sh
```

The tested snapshot prefix is `main0-tags`; evidence logs are in
`out/aps-sdk/` and exploratory logs in `out/aps-jni/`. Proprietary files and
decompilations remain ignored. The SDK helper uses a private mount namespace
and a 35-second timeout with five seconds' kill grace. It is not part of
the camera installer or boot service.

### Stock QNN numerical execution and worker lifetime checkpoint

On the same diagnostic RAM boot and `signal-driver-v1` binding, the genuine
`/odm/lib64/libQnnHtp.so` now executes a quantized `ElementWiseAdd` graph on
HTP. `qnn-probe.c --add` uses two UINT8 inputs, one output, shape 1×4×4×4,
scale 1 and offset 0. Three distinct input pairs produce all **192 exact
expected outputs**. No CPU backend is loaded. Context, device, backend and
logger release return zero; the process exits zero. Evidence:
`out/qnn-probe/add-v3.log`. This is a numerical accelerator test, not a
stock camera model or image-quality comparison.

The SDK header ABI matters. The stock provider reports core **2.18.0**,
backend **5.25.0**, build `v2.25.17.241017130936_18858`. The probe uses genuine
2.18 headers from Qualcomm SDK **2.25.0.240728**; the SDK's runtime libraries
are not deployed. The private downloaded archive has checksum
`artifact-001`.
Tensor client buffers must be null at graph tensor creation and attached
for execution only; the earlier attempt returned tensor error 7004.

```sh
bash devices/oneplus13/adapter/userspace/camera-stock/build-qnn-probe.sh \
  devices/oneplus13/out/qnn-probe/sdk/qairt/2.25.0.240728 \
  devices/oneplus13/out/qnn-probe/build
# Stage qnn-probe in the existing camera lab, then:
devices/oneplus13/out/native-probe17/arch-session/ssh \
  'bash -s -- --add' < devices/oneplus13/scripts/camera-stock/qnn-probe-lab.sh
```

Two separate lifetime failures were distinguished:

- Standalone QNN returned into unmapped library code during native exit,
  after all explicit API cleanup returned zero. On-phone core analysis and
  disassembly located the return address at QNN +0x8f2bc, immediately after
  its internal `dlclose` call. The core's mappings no longer contained QNN.
  Loading the stock backend with `RTLD_NODELETE` preserves the executable
  mapping through process exit and resolves this failure. It does not skip
  explicit API cleanup. Private evidence: `unload-stack-v2.txt`,
  `init-core-v2.log`, `add-v2.log` and `add-v3.log`. The two test cores were
  inspected on the phone and deleted; no core was transferred to the host.
- APS command 5 and `destroy` return while its native command queue and
  ODNN cleanup are still running. ODNN's unload thread waits three seconds.
  Immediate process exit raced QNN destruction and produced FORTIFY's
  destroyed-mutex error. Early QNN initialization did not fix this and its
  experimental helper was removed. A five-second diagnostic grace confirmed
  the race; that fixed delay has also been removed.

`aps-worker-lifetime.c`, compiled against Bionic headers into the private
vendor shim, now observes the genuine ODNN init/unload thread routines. It
forwards all other thread creation unchanged. The single-cycle diagnostic
waits up to 25 seconds for the expected cleanup routine and resource release; it
cannot mistake an empty fd table before asynchronous init for completion.
The exact APS core/JNI hashes are checked by the runner. Decision trials
`decision-cdsp-await-v2.log` and `v3.log` exit cleanly; v3 also confirms no
CDSP descriptors remain after ODNN unload. The resource check requires the CDSP fd table to be empty before native
exit. Its marker, the Java marker, zero exit status, and absence of late
native fatal errors are all required. This deliberately requires explicit
resource release; it does not treat process termination as successful
algorithm cleanup.
This observer is a bounded same-firmware diagnostic, not a general daemon
shutdown API. Persistent/multishot worker lifecycle still needs validation.

The new `--capture-context PREFIX FRAME_DIRECTORY NEW_OUTPUT_DIRECTORY`
diagnostic compares decisions before and after stock `startCapture` and
`beforeCapture`, then cancels the unfinished capture with command 15 before
uninit. It submits no image buffers. Real static metadata initializes the
AE compensation step to **1/6** and subsequent decision sequence IDs advance
from **0 to 1**. This scene still selects five RAW10 frames, four precollected
frames and Turbo HDR/CFR/mask refinement. EV lists remain zero; logs show
`hdr_detected=0`, so zero EVs alone do not establish a broken bracket plan.
Capture intent/surface remain -1 and a complete stock shutter sequence is
still unverified.

This reaches actual ArcSoft Turbo HDR initialization/preprocessing, including
`libarc_htp_driver_skel.so` loading on CDSP. Its method-2 clock-setting RPCs
return `0x80000401`; optional OEM library searches fail, and stock GPU code
reports device access failure. These are follow-up diagnostics, not verified
root causes of camera-model failure. No HDR output exists yet. Starting and
immediately uninitializing without cancellation left pending capture work;
the captured negative trials are `capture-context-v1.log` through `v4.log`.
Do not count algorithm init return codes or saved decision TSVs as image
processing success.

Capture-context cleanup remains **unresolved**: `capture-context-v7.log`
returns 1 after the 25-second bound with ODNN's unload thread complete but
a CDSP descriptor still open. Stock command 15 cancels the pending capture,
but `AlgoUnitStatusMgr::getAllowUninitLocked()` remains false after this
start-without-images sequence. The descriptor belongs to a process that
loaded ArcSoft's additional DSP skeleton; merely sleeping longer did not
fix it. This is an incomplete diagnostic shutter transaction, not proof
that a correctly completed Turbo HDR capture cannot work.

Two additional resource-check experiments were removed: a C++ exit callback
ran before some library finalization, and an ELF finalizer in the preloaded
worker did not run on this ART exit path. Neither can certify final resource
release. The retained check runs explicitly before returning from Java.
The native exit status and late-fatal guard still validate the process exit
separately. Private negative evidence: `capture-context-v5.log` and `v6.log`.

Next: implement the stock capture transaction with actual buffers, not just
shutter hooks. SDK `Camera2Impl.updateEVListValue`/`setCaptureEVList` programs
`com.oplus.MFSRCaptureEVList`, `com.oplus.aps.feature.type`,
`com.oplus.capture.totalRequestNum`, `com.oplus.burst.capture` and
`com.oplus.capture.request.num` into preview requests.
`com.oplus.BracketMode` also exists. Recover when/how these combine with
precollected RAW buffers before treating the saved ordinary RAW burst as
valid algorithm input. The capture-trigger lookup warning occurs before
`addExecuteJob` and may be a consequence of not submitting images, rather
than a missing configuration file. No library is patched to suppress it.

Final worker validation: `decision-cdsp-await-v5.log` exits 0 with observed
ODNN completion and no CDSP descriptors remaining.
`process-lifetime-regression-v1.log` also exits 0 and preserves the APS 6
4096×3072 mirror result: all 18,874,368 samples exactly match. The latter
uses the existing real YUV capture and does not expose CDSP. Both use the
final `out/aps-sdk/context-build/` binaries. C/Java builds, shell syntax and
`git diff --check` pass. `out/qnn-probe/final-build/qnn-probe` is byte-identical
to the numerical PASS binary, checksum
`artifact-002`.

Recovery archive on the phone:
`out/op13-lab-archive/cdsp-probe-20261016/aps-lab-with-qnn-v1.tar`, checksum
`artifact-003`.
It excludes core dumps and contains the final worker, QNN probe and captures.
Use the existing lab/APEX restoration procedure after a new diagnostic boot.
Final health (`out/qnn-probe/checkpoint.log`): unchanged diagnostic boot ID,
all three remote processors running, kernel taint still baseline 4608.

### Saved-decision RAW capture and complete Turbo HDR transaction

The collector now accepts `--stock-plan DECISION_TSV`. This is an inspected
**subset** of the stock rear-common request protocol, not a complete Camera2
session port. `cam-aps-plan.h` validates the genuine saved decision and
provider tag types, then sends the five-frame count, four-frame precollection
request, feature 48, bracket 25, full EV list and per-request indices. A
preview request prepares these values before the snapshot burst. Metadata
updates allocate sufficient space, check return codes and read back the
written values, including the 20-element EV list.

The new version-2 capture manifest preserves every snapshot request and
records the first snapshot submission time and sensor timestamp clock.
`burst-stock-plan-v1` captured five 4096×3072 RAW10 frames, numbered 13–17.
The sensor clock is REALTIME/BOOTTIME: **four precollected frames requested,
zero observed**. The explicit RAW-only stream and current session settings
therefore do not yet reproduce stock's precollection. The decision is saved
from an earlier worker session, not a live decision tied to this shutter.
Neither limitation is hidden by the importer. Logs:
`out/aps-sdk/burst-stock-plan-v1.log` and `frames-stock-plan-v1.log`.

`ApsRawCapture.java` and `--process-raw PREFIX FRAMES NEW_OUTPUT` validate the
saved decision against the actual request bytes, initialize APS 6's genuine
rear-common algorithms, issue start/before-capture, submit all five real
HardwareBuffers with their own timestamps/results, then process the group
under the first shutter timestamp. The stock SDK uses that first timestamp
as its merge identity. No padded stride is guessed: APS obtains the RAW10
5120-byte row stride from the real vendor allocation.

Standalone ART has no cameraserver-provided vendor descriptor. Reading
vendor keys through Camera2 by name, or its numeric `readValues`, fails.
The diagnostic instead validates stored entry type/count/data with
`libcamera_metadata`, using the provider's numeric tag table. Before APS
initialization, it also registers and verifies all 1,271 provider types in
the metadata libraries and the static metadata copies exported by
`libAlgoProcess.so` and `libAlgoInterface.so`. This eliminates the unknown
vendor-tag type errors. Some optional metadata writes still fail. An
experiment adding spare capacity to imported results did not help because
the subsequent stock copies compact them again; that experiment was removed.

The complete transaction reaches actual Turbo HDR processing, offline IPE,
CFR and mask refinement. Stock Turbo HDR returns success in about 0.7 s,
and the final callback supplies 18,874,368 bytes of 4096×3072 NV21 with the
expected identity and no reported capture/framework error. **Its luma is
uniformly 100, so the worker fails instead of reporting success.** Rejected
pixel candidates are retained explicitly as unvalidated evidence; no
completion/quality marker is written for this failure.

Unlike the incomplete `--capture-context` test, the full transaction now
finishes ODNN unload and closes all CDSP descriptors. Logs `process-raw-v3.log`
through `v10.log` preserve the trials. The final stricter request validation
is in `out/aps-sdk/raw-process-build/`; this remains an experimental worker.

To locate invalid pixels, `APS_RAW_DUMP=1` enables the stock SDK's dump
commands and gives the worker a private, fresh `<NEW_OUTPUT>.native-dump`
directory. Property switches alone do not enable dumps on this build.
Main-algorithm dump masks and APS 6's 1000-series stage masks are separate;
mixing 1000- and 2000-series IDs in one stock command moves the whole mask
to the latter category. The runner selects stages from the actual registry.
The working dump trial is `process-raw-v9`, not v6–v8.

Measured on the phone from v9's real intermediate buffers:

| Boundary | Measured pixel data |
|---|---|
| Before stock MIPI unpack | All five RAW10 inputs exactly match saved captures |
| After stock MIPI unpack | All 12,582,912 first-frame pixels match independent RAW10 unpacking |
| Before Turbo HDR | RAW16 values range 62–1023; substantial scene variation |
| After Turbo HDR | All 12,582,912 P010 luma samples are zero |
| Before offline IPE | Same zero luma |
| After offline IPE, CFR and mask refinement | Luma remains uniformly 100 |

Evidence: `process-raw-v9-stats.log` and `process-raw-v9-unpack.log` in
`out/aps-sdk/`. This localizes the first observed failure to Turbo HDR,
before the offline ISP. It does not yet identify the precise failing kernel
or library call. The stock GPU logs `Device access failed, stub the gpu`;
the earlier numerical OpenCL test also returned success with wrong pixels.
The HDR library dynamically uses OpenCL and contains Qualcomm-specific API
names, including recording and external host-memory extensions. Its exact
runtime requirements still need tracing. A working Mesa GLES pbuffer or
generic QNN graph is insufficient evidence for this path.

Reproduce with a new destination each time, after building/staging the
worker and restoring the existing lab/APEX/CDSP setup:

```sh
devices/oneplus13/out/native-probe17/arch-session/ssh \
  'APS_CDSP=1 APS_DEBUG=1 APS_RAW_DUMP=1 OMARCHY_LOG_PRIORITY=3 bash -s -- --process-raw /data/local/omarchy-aps/main0-tags /data/local/omarchy-aps/burst-stock-plan-v1 /data/local/omarchy-aps/new-raw-test' \
  < devices/oneplus13/scripts/camera-stock/aps-sdk-probe-lab.sh
```

The expected current result is nonzero exit for constant luma, with clean
ODNN/CDSP teardown. `mirror-raw-regression-v1.log` confirms that the shared
metadata/worker changes preserve the existing exact APS 6 mirror result:
all 18,874,368 samples match, process exit 0. Native/Java builds, shell syntax
and `git diff --check` pass. No kernel, boot partition or native camera UI
change was needed for this checkpoint. Next work is functional HDR
OpenCL/GPU execution, followed by the missing stock capture/session
protocol and real image-quality comparisons; full parity remains unfinished.

Recovery archive for this checkpoint, on the phone:
`out/op13-lab-archive/cdsp-probe-20261016/aps-lab-raw-v1.tar`, checksum
`artifact-004`.
It includes the final worker, collector, raw request metadata, rejected
outputs and v9's intermediate buffers; core dumps are excluded. Local
health/hash evidence is `out/aps-sdk/raw-checkpoint.log`. Kernel remains
probe21 #164, boot ID `run-008`, all three
remote processors running and baseline taint 4608. No diagnostic Java
worker remains. The installed boot partition was not changed.

## OpenCL tracing and stock MSM DRM backend checkpoint (October 16)

**A real stock OpenCL numerical test now passes on the mainline GPU.**
This does not mean HDR has been fixed. The full RAW worker still runs with
the previous GPU environment; its rejected gray output remains the latest
normal HDR result. Do not enable the experimental DRM shim in the camera UI.

### Actual HDR GPU workload

`aps-cl-trace.c` is a forwarding `libOpenCL.so` wrapper. Its DT_NEEDED clone
retains every unwrapped API; only the private clone's same-length SONAME is
changed to `libCLorig.so`. Code and algorithm binaries are unmodified.
`build-aps-cl-trace.sh` builds this and the separate DRM diagnostic below.
The SDK runner's `APS_CL_TRACE=1` bind-mounts the wrapper privately and saves
kernels to `<NEW_OUTPUT>.cltrace`. Sources, binaries and captures stay in
ignored `out/` or the phone lab, never tracked source.

`cltrace-numeric-v1.log` verifies transparent tracing preserves the original
driver's incorrect arithmetic result. `process-raw-cltrace-v1.log` records:

- 272 binary program loads, all called from `libarcsoft_turbo_hdr_raw.so`;
  158 distinct payloads, 2,203,256 bytes total. These are not top-level ELF,
  LLVM bitcode or SPIR-V containers. No source-program creation was observed.
- 333 kernel creations with 149 distinct names and 429 NDRange launches.
- 321 buffer and 68 image creations. External ION host pointers and the
  QCOM IO-coherent cache policy are used. This is not just ordinary OpenCL
  host-buffer copying. Unwrapped extension calls are not fully traced yet.
- The same rejected constant-luma HDR result and clean CDSP teardown.

`APS_CL_REJECT_BINARY=1` is explicit fault injection, never implied by tracing.
It returns the genuine OpenCL `CL_INVALID_BINARY` error instead of loading
program binaries. The v2 trial attempted 228 binary loads, supplied no
source fallback, and reported `capture_fail_detail_reason=TRV2_ret5` through
the separate `processDcsMsgData` callback. APS then ran `CorrectImage` and
returned varying fallback pixels (luma 0–255) with null ordinary error fields.
Those pixels are **not successful HDR**. v2's `output-unvalidated` marker
only reflected structural checks and must not be used as feature evidence.

`ApsProcessProbe` now records this failure callback to `capture-failure.txt`,
waits for the transaction to finish and rejects it even if pixels arrive.
`process-raw-cltrace-v3.log` confirms exit 1, `TRV2_ret5`, no completion/
output-unvalidated marker and clean ODNN/CDSP release. The exact mirror
regression still passes all 18,874,368 samples (`mirror-cltrace-regression-v1.log`).

The user explicitly authorized transferring kernel dumps to this computer
after automatic approval review initially rejected that transfer. The
authorized archive is `out/aps-sdk/cltrace-v1.tar`, extracted beside it.
No approval remains pending for this transfer.

### Stock DRM backend discovery and measured compatibility gaps

Stock `libgsl.so` exports both KGSL and MSM DRM implementations. Disassembly
of `gsl_ioctl_init` shows selection by device existence:
`/dev/kgsl-3d0` first, then **`/dev/dri/renderD129`**, otherwise a stub GPU.
This phone exposes the mainline GPU as `renderD128`; the Android camera
worker had neither DRM visibility nor that selector alias.

`aps-stock-drm-probe-lab.sh` copies actual DRM device nodes into a private
mount, adds `renderD129 -> renderD128`, and runs only the bounded numerical
OpenCL/GLES probes. It does not replace the production GPU driver.

1. **Unmodified DRM backend (`stock-drm-opencl-v1.log`):** finds chip
   `0x44050001`, but its legacy device-info table does not recognize it and
   its allocator rejects WRITEBACK|IOCOHERENT flags. OpenCL discovery fails.
2. **Diagnostic WC allocation (`v2`–`v6`):** the hash-gated
   `aps-gsl-drm-probe.c` replaces one entry in the private GSL dispatch table
   (DT_SYMBOLIC prevents ordinary symbol interposition). WRITEBACK requests,
   with or without IOCOHERENT, use its supported write-combined path instead.
   Actual kernel allocations/mappings and return values are preserved; this
   trades CPU caching performance for a supported memory mode. No fake
   allocation success or fake GPU execution is introduced.
3. **Queue mismatch:** real `DRM_IOCTL_MSM_GEM_SUBMIT` succeeds on queue 1,
   fence 1, 14 BOs, two command buffers. Stock waits on **queue 0**, which has
   no submissions. Mainline correctly returns EINVAL, `invalid fence: 1 (of 0)`.
4. **Diagnostic wait correction (`v7`):** `APS_DRM_FIX_WAIT=1` records actual
   successful submissions and redirects a zero-queue wait only when the
   `(fd, fence)` mapping is unambiguous. Actual kernel waits still execute.
   All 64 computed integers match `3*i+1`, exit 0. Early nonblocking waits
   can return ETIMEDOUT normally; the final real wait succeeds.
5. **Stock GLES (`stock-drm-egl-v1.log`):** renderer is `Adreno (TM) 830`,
   red-pixel readback is exactly 255,0,0, no GL error. **Teardown is not clean**:
   another context also uses fence 1, making the heuristic ambiguous; it
   correctly refuses that remap and real waits return EINVAL. Exit 0 alone
   must not hide this limitation.

Reproduce the current numerical success after staging the built shim:

```sh
bash devices/oneplus13/adapter/userspace/camera-stock/build-aps-cl-trace.sh \
  devices/oneplus13/out/aps-sdk/cltrace-build
# Stage aps-gsl-drm-probe.so in /run/cam-hal/data/local/omarchy-aps/cltrace/.
devices/oneplus13/out/native-probe17/arch-session/ssh \
  'APS_DRM_WC=1 APS_DRM_FIX_WAIT=1 bash -s -- --opencl' \
  < devices/oneplus13/scripts/camera-stock/aps-stock-drm-probe-lab.sh
```

### Next work and limitations

Replace the numerical diagnostic's bounded `(fd, fence)` heuristic with
proper GSL context-to-DRM-queue association, including teardown, descriptor
reuse, multiple queues and concurrent waits. Investigate exported
`ioctl_drm_context_create`, `ioctl_drm_cmdstream_checktimestamp` and related
wait callbacks; their stock context already knows which queue it owns.
Do not take a coincidentally unique fence number as a production ABI.
The legacy device-info/features path also needs A830 verification. Retain
the real GPU identity; do not spoof an older chip to bypass validation.

Then verify actual stock OpenCL external ION/dma-buf image imports and
rerun the complete HDR transaction with stage dumps. The precompiled
binary trace makes this stock-driver route particularly valuable: simply
installing Rusticl is not evidence that vendor binaries are compatible.
[Khronos documents device-specific binary validation](https://registry.khronos.org/OpenCL/specs/unified/refpages/man/html/clCreateProgramWithBinary.html);
[Rusticl is a separate Gallium-based OpenCL implementation](https://docs.mesa3d.org/rusticl.html).
Stock capture/session parity, live decision/precollection, physical
metadata, HDR quality, night, superzoom, app integration and comparisons
against stock remain outstanding.

Health/hashes: `out/aps-sdk/cltrace-checkpoint.log`. Same probe21 boot,
all three remote processors running, taint 4608, no new GPU fault or reset.
The invalid-fence log entries above are expected negative-test evidence.
No boot partition, kernel or production camera service was changed.

Incremental recovery archive on the phone:
`out/op13-lab-archive/cdsp-probe-20261016/aps-cltrace-v1.tar`, checksum
`artifact-005`.
Apply after the prior `aps-lab-raw-v1.tar`: it preserves the new Java worker,
OpenCL wrapper/clone, DRM diagnostic, v1–v3 traces/candidates and mirror
regression. Local archive evidence: `out/aps-sdk/cltrace-backup.log`.

## GPU contexts, HDR assertion and external cache policy (October 16)

This checkpoint supersedes the fence ambiguity above. It does not validate
HDR pixels, camera-model inference or stock feature parity.

`aps-gsl-drm-probe.c` now records the actual kernel submit queue created
during each stock GSL context-create call. The mapping is keyed by GSL
device/context, not by fence number. Timestamp check/read/wait and context
destruction run in that context's scope; a zero legacy wait queue is filled
with its actual kernel queue. Queue close and descriptor close remove the
mapping. Unexpected creation ABI and duplicate live IDs abort the diagnostic.
This fixes the previous two-context ambiguity without fabricating successful
fences. Stock nonblocking polls still legitimately return ETIMEDOUT (110).

The APS namespace initially bypassed a global `ioctl` interposer. The
diagnostic now replaces only this firmware's GSL GOT slots for `ioctl`
(base + `0x229150`) and `close` (base + `0x2290d0`), forwarding to their exact
previous implementations. Dispatch hooks are located by unique symbol
pointer matches. The runner checks the unchanged GSL SHA256
`acf981cc71940ec0452074f2ab717fc7a12da70bc382b9eaaefbaef8c354cb2b`.
These offsets and private interfaces remain firmware-specific.

Passing evidence in `out/aps-sdk/`:

- `stock-drm-cl-context-v2.log`: two live contexts, two pthreads, four
  arithmetic runs each; all 512 samples exact, process exit 0.
- `stock-drm-egl-context-v3.log`: real red pixel (255,0,0), exit 0, no
  unscoped waits or EINVAL fence failures during teardown.
- `stock-drm-dmabuf-writeback-v3.log`: a genuine system-heap dma-buf of
  25,165,824 bytes, imported by stock OpenCL; all 6,291,456 uint32 arithmetic
  results exact, original host mapping returned, cleanup and exit 0.
- `stock-drm-dmabuf-iocoherent-v2.log`: same allocation with HDR's requested
  cache policy fails at import with CL_OUT_OF_HOST_MEMORY (-6), exit 1.

The last two use the new `aps-dmabuf-probe.c`, built by
`build-aps-cl-trace.sh`. It queries required external allocation padding and
alignment (this driver returns 0 and 4096), uses real DMA heap allocation,
OpenCL map/unmap, and DMA_BUF_IOCTL_SYNC around CPU accesses. The policy
comparison is controlled by `APS_DMA_CACHE=iocoherent`; the default is
write-back. No driver result or output sample is substituted. Reproduce:

```sh
APS_DRM_WC=1 APS_DRM_FIX_WAIT=1 bash aps-stock-drm-probe-lab.sh --opencl-contexts
APS_DRM_WC=1 APS_DRM_FIX_WAIT=1 bash aps-stock-drm-probe-lab.sh --egl
APS_DRM_WC=1 APS_DRM_FIX_WAIT=1 bash aps-stock-drm-probe-lab.sh --opencl-dmabuf
# Expected failure, matching HDR's import error:
APS_DRM_WC=1 APS_DRM_FIX_WAIT=1 APS_DMA_CACHE=iocoherent \
  bash aps-stock-drm-probe-lab.sh --opencl-dmabuf
```

The runner now also rejects unscoped waits, invalid queue waits, and native
fatal/fortify diagnostics, even if the pixel test itself passes.
External allocation policy/alignment and map/unmap requirements are defined
by the [Khronos ION host-pointer extension](https://registry.khronos.org/OpenCL/extensions/qcom/cl_qcom_ion_host_ptr.txt).
The working write-back probe includes explicit cache maintenance. Merely
changing HDR's cache-policy enum is not an established fix: mainline
`msm_gem_import()` creates an MSM_BO_WC import, and `msm_gem_prot()` only adds
IOMMU_CACHE for MSM_BO_CACHED_COHERENT. The actual CPU allocation is cached.
An adapter must preserve CPU/GPU visibility and completion ordering.

The earlier suspicion that stock's stub `gsl_drm_memory_map_fd_pure()` was
the cause is not supported by the numerical test: write-back import already
works through the existing backend. No speculative replacement of that
function was installed.

### Full APS worker and crash evidence

`APS_STOCK_DRM=1` in `aps-sdk-probe-lab.sh` creates a private DRM node alias
and loads the diagnostic in `omarchy_aps`. Its initializer is deferred until
the vendor shim is available. Production library mounts and the camera UI
are unchanged. The ordinary worker without this flag remains available.

`process-raw-drm-v1.log` caught the namespace-interposition problem using the
context-creation assertion. After the GOT fix, `process-raw-drm-v2.log` and
`process-raw-drm-v3.log` reach real stock GPU work across three contexts but
exit 139 in ArcSoft HDR. The latter also traces the failing RAW imports:
four 25,165,824-byte buffers with flags `0x20000008`, ION allocation `0x40a8`,
cache policy `0x40a9`, all returning -6. This is the same failure independently
reproduced by the cache-policy comparison above.

Symbolized thread stacks and
relevant signal/register diagnostics were retrieved into ignored local
`process-raw-drm-v3-stack.log` and `process-raw-drm-v3-registers.log`.
The full core stayed on the phone and was deleted after analysis; it is not
in any recovery archive. Some ART unwinds are incomplete. The crashing
thread's ArcSoft frames identify a deliberate assertion, not a GPU fault:

- `libarcsoft_turbo_hdr_raw.so + 0x6fbcc9c` writes byte 43 to address 43.
- The caller at `+0x6fa6784` reports `rawdark < rawsat`; the preceding code
  computes saturation as `(1 << bitDepth) - 1` and compares the black level.
- The stock log declares the input as unpacked 10-bit RAW, stride 8192.
  Measured dynamic black levels are about 64. APS's
  `TurboRaw::getRawInfoMetaData` multiplies them by 16 (`fcvtzs ... #4` at
  `libAlgoInterface.so + 0x1c3f40c`), producing 1024/1023/1023/1024.
  The black level therefore conflicts with the declared 10-bit range.
- The earlier independent RAW10/unpack comparison still proves that the
  replay preserves the captured values. This mismatch needs the complete
  stock session/input-format contract; it does not justify modifying
  measured black levels, changing only a depth label, or disabling asserts.

`APS_CAPTURE_CORE=1` is an opt-in on-phone diagnostic only. It creates a
private unique directory and enables a bounded core limit; ordinary runs
remain without core capture. The current full HDR transaction is still a
failed experiment. The previous zero-output run used the earlier GPU path;
it must not be described as successful HDR processing.

### Recovery and next work

Incremental phone archive (apply after `aps-lab-raw-v1.tar` and
`aps-cltrace-v1.tar`):
`out/op13-lab-archive/cdsp-probe-20261016/aps-drm-context-v1.tar`, checksum
`artifact-006`.
It preserves the current loader, unchanged Java worker, runtime and DMA
probes, GPU shim, OpenCL tracer and v3 metadata/kernel-trace artifacts.
Source and host logs remain in this working tree and ignored `out/aps-sdk/`.
Core dumps are excluded. Health and binary hashes:
`out/aps-sdk/drm-context-checkpoint.log`.

The phone remains on RAM-boot probe21 #164, boot ID
`run-008`, lab PID 2887, all three remote
processors running and baseline taint 4608. No kernel, boot partition or
production camera configuration was changed in this checkpoint.

Next: implement a real cache-ownership bridge for stock external imports;
recover the RAW scaling/metadata contract at capture and APS ingestion;
then rerun full HDR with failure-callback, numerical image and cleanup
checks. Missing precollect frames and full session/physical metadata remain
separate capture-contract work. Only after correct HDR output should these
changes move toward native UI integration and the other stock modes.

## RAW16 selection and stock SDK session investigation (October 16)

Historical experiment: the later **APS-selected RAW10 and paired DOL**
checkpoint below supersedes the format-selection conclusion in this section.
The exact device configuration enables capture-surface decisions, which the
earlier interpretation did not account for.

The previous collector incorrectly treated APS's `request_format=37` as
the final camera stream format. The inspected stock SDK applies another
decision in `BaseMode.getCaptureFormatList()`: RAW-like hints are replaced
by `PhotoMode.getRawFormat()`. For `Util.isTurboHdr()` (first algorithm is
`aps_algo_turbo_hdr`), that method returns RAW16 unless specific RAW10
overrides apply. The device's decoded `oplus_camera_config` has no values for
`com.oplus.capture.hdr.format.forcibly.raw10`,
`com.oplus.surface.format.none.sat.raw10`,
`com.oplus.capture.mfnr.front.forcibly.raw10`, or
`com.oplus.format.forcibly.raw10`; their call-site defaults are false.
The plain `camera_unit_config` contains no override for those keys either.
This is firmware/SDK evidence for selecting RAW16, not evidence of correct
HDR samples by itself.

`ApsSdkProbe --device-config NEW_FILE` now decodes the device configuration
using the genuine stock decoder. It is a JSON array, unlike the APS switch
configuration's object. The initial object-only decoder failed cleanly;
`device-config-v2.log` records the corrected successful run. Decoded data
stays in the phone lab/private archive.

Implemented and tested:

- `cam-aps-burst --raw16` captures actual RAW16. Mapper geometry must report
  one plane, pixel stride 2, and a sufficient row stride. It saves canonical
  little-endian `.raw16` rows without modifying sample values.
- `--stock-plan DECISION_TSV` now selects RAW16 for this inspected Turbo HDR
  subset and uses photo operation mode `0x8001` from `camera_unit_config`.
  It saves the real session metadata as well as per-frame requests/results.
  Manifest version 3 records the operation mode. Old RAW10 version-2
  artifacts remain readable for comparison.
- Java/JNI replay accepts RAW16, checks byte count and actual mapper layout,
  imports into real vendor HardwareBuffers and compares every exported byte.
  APS receives the actual input format rather than a hardcoded 37.
- The typed request writer can now carry verified BYTE tags as well as
  INT32 tags; it checks provider type and reads back the stored value.

Evidence in `out/aps-sdk/`:

- `burst-raw16-v1.log` and `raw16-frames-v1.log`: one 4096×3072 RAW16 frame,
  row stride 8192/pixel stride 2; complete lossless replay and metadata access.
- `burst-stock-raw16-v2.log` and `raw16-frames-v2.log`: five such frames with
  the saved HDR request subset and photo operation mode. All 125,829,120
  pixel bytes survive the vendor-buffer round trips. Precollect remains
  requested 4 / observed 0.
- `raw16-range-v2.log`: each frame contains 12,582,912 16-bit samples, actual
  ranges 62–1023 or 63–1023. The storage format changed; meaningful sample
  precision/scaling did not. No synthetic left shift or metadata adjustment
  was applied.
- `process-raw16-drm-v1.log`: stock HDR still declares these inputs depth 10,
  fails the same IO-coherent imports, then asserts `rawdark < rawsat`, exit
  139. RAW16 selection alone is therefore explicitly disproven as a fix.

### Stock session path and recovery

The first attempt to add the SDK's online-BPC configuration setting failed
before configuring the HAL: `com.oplus.mipiraw.online.bpc` is not a provider
tag under that name. The provider exposes a different BYTE tag,
`com.oplus.capture.mipiraw.online.bpc`, whereas the SDK configuration key is
an Integer. The relationship has not been established; the collector does
not guess a translation. The decoded device setting
`com.oplus.mipiraw.online.bpc.version=3` and `BaseMode` show that stock asks
for online BPC. Recovering that handling remains necessary.

HAL logs also showed missing SDK-client/package metadata. `BaseMode` marks
non-system OCS clients using the stock camera case with BYTE
`com.oplus.is.sdk.camera.package=1`. An isolated paired test supplied that
marker and `com.oplus.packageName=org.omarchy.camera` (our own package,
NUL-terminated), alongside the photo operation mode. The provider died
during configuration of the reduced single-stream session; the collector
received DEAD_OBJECT. This does not prove the exact crash cause.

The experiment is retained only as explicit `--stock-sdk-plan DECISION_TSV`.
Ordinary `--stock-plan` does not set these markers. Failed configurations now
retain their input session metadata for diagnosis. Do not repeat the SDK
experiment until the stock stream/configuration contract or precise crash
location has been recovered. The preceding provider log mentioned missing
camera-mode information and optional dependencies including
`libarcsoft_triple_sat.so`; those messages alone do not identify the fault.
`stock-sdk-session-failure-v1.log` preserves the relevant tail. No systemd
core/journal was available for this provider failure.

The supervisor recovered the provider and bridge automatically. This
recreated the lab namespace (PID **24516**, formerly 2887) and exposed an
implicit ART mount prerequisite. `aps-sdk-probe-lab.sh` now binds the
persistent stock APEX directories read-only inside each private worker
namespace, retaining the camera lab's original Bionic runtime mount. The
worker no longer depends on manually prepared ART mounts surviving a camera
service restart.

Recovery validation:

- `raw16-frames-recovery-v1.log`: all five RAW16 frames replay exactly after
  the restart, with the new private APEX setup.
- `burst-raw16-recovery-yuv-v1.log`: a fresh 4096×3072 YUV capture passes.
- `mirror-raw16-recovery-v1.log`: genuine stock APS 6 mirror processing of
  that fresh image matches all **18,874,368** expected samples; completion
  and process exit pass. This protects the already-working camera path.
- C/C++ and Java builds succeed; shell syntax and `git diff --check` pass.

Incremental phone recovery archive, after the earlier RAW/CL/context
archives: `out/op13-lab-archive/cdsp-probe-20261016/aps-raw16-v1.tar`, checksum
`artifact-007`.
It includes the current collector/worker, decoded device config, RAW16
captures, failed HDR trace and successful recovery/mirror artifacts; no
cores. Binary hashes and health are in `raw16-checkpoint.log`; kernel-tail
health evidence is in `raw16-health-v1.log`. Boot ID remains
`run-008`, probe21 #164, all three DSPs running,
taint 4608. No kernel or boot partition change was made.

The next input-side work is the complete native SDK capture-session contract,
including its stream layout and online RAW/BPC handling. Changing the public
RAW storage format is insufficient. The independently proven external GPU
cache-policy/ownership issue also remains open. Full HDR quality, night,
superzoom/model inference, complete capture lifecycle and UI integration
remain required for the original parity goal.

### SDK session crash located (2026-10-16, subsequent diagnostic checkpoint)

The experimental `--stock-sdk-plan` now also supplies the SDK's verified
`com.oplus.camera.mode="photo_mode"` String, represented by the provider's
BYTE tag with a terminating NUL. It is applied to preview/still settings and
therefore session parameters. Source evidence is `BaseMode` configuration
stage and `BaseParameterConverter`; ordinary capture and `--stock-plan`
remain on their previously tested paths. The client rebuild passes.

`burst-stock-sdk-mode-v1.log` disproves missing camera mode as the sole cause:
the corresponding provider warning disappears, but configure still fails.
A temporary per-provider core limit and precreated private lab core produced
no dump; the empty file was removed. No full process core was transferred.

The already available NDK r28c static AArch64 `lldb-server` can run directly
through `chroot` inside the lab's mount/PID namespace (not through Bionic's
linker, which rejects this static ET_EXEC). The matching NDK LLDB client is
necessary: host GDB rejected its register packet layout. SSH forwarding is
disabled on this server; diagnostic transport used SSH stdio relays with
loopback-only sockets. Stock `.gnu_debugdata` contains useful real symbols.
Explicit local module loading from executable `/proc/PID/maps` mappings
resolved the Android library paths. LLDB interactive mode was required to
retain the stop and issue stack/register commands after the sourced continue;
the initial batch attempts exited at the fault before their remaining commands.

**Confirmed fault:** `provider-sdk-mode-v6-stack.log` records registers and
all thread stacks. SIGSEGV, fault address zero, register `x8=0`, instruction
`ldr w20,[x8]` at `camera.oemlayer.so+0xd0cd0`, in
`OemLayer::MultiCamUsecase::UpdateRTConfigStream(...) +1560`.
The caller chain is `RealtimeCamera3Device::UpdateRTConfigStream`,
`ConfigureRealtimeStream`, `ConfigStreams`, `OemCamera3Device::Config`,
`configure_streams`, then CamX AIDL configuration. It fails before capture.
The library checksum
`artifact-008`.
Earlier v3/v5 logs corroborate the same null read; v6 is the useful complete
stack record. These diagnostic logs remain ignored under `out/aps-sdk/`.

Static disassembly (also ignored) narrows the missing prerequisite:
`UpdateRTConfigStream` indexes the per-camera `vector<Size>` map at object
+0x3128 and reads its first element without checking for an empty vector.
`QueryStaticMetadata` populates that map from each physical camera's
`GetAvailableRawSizesArray`. That helper queries standard metadata tag
0x000d000a (available stream configurations), selecting output format 37
(RAW10). An empty result skips map population. The exact physical camera
and reason its RAW10-size list is empty still need runtime inspection;
this is not yet evidence that adding a preview stream or changing RAW storage
format will fix it. No vendor assertion, metadata value, or image sample
was bypassed or fabricated.

The debugger detached and the supervisor restored the provider. The new
lab PID is 1189 and provider PID 1412 (PID numbers wrapped; boot ID remains
`run-008`). All three remoteprocs remain running.
`burst-sdk-debug-recovery-v1.log` confirms fresh 4096x3072 YUV capture after
diagnosis. No kernel or boot partition changes were made.

Next: identify the physical-camera key and inspect its actual static RAW10
configurations at `QueryStaticMetadata`, then restore the stock session
contract using those findings. The independent HDR raw-range and external
GPU cache-policy problems remain unresolved. Full feature/quality parity is
still unproven.

Recovery also passes genuine APS mirror processing:
`mirror-sdk-debug-recovery-v1.log` verifies all 18,874,368 samples, reports
PASS/completion and exits zero. Temporary on-phone debugger/relay files were
removed, no debugger remains attached, and the replacement provider's core
limit is back to zero. Bridge reports five cameras; taint remains 4608.
Incremental archive `out/op13-lab-archive/cdsp-probe-20261016/aps-sdk-session-debug-v1.tar`
has checksum `artifact-009`.
It contains the updated collector, failing v6 session metadata and recovery
capture/processing artifacts; no cores. Health and collector SHA256 are in
`out/aps-sdk/sdk-session-debug-checkpoint.log`.

### Physical SDK session restored; RAW processing still incomplete (2026-10-16)

The configure crash is now fixed. `QueryStaticMetadata` walks the **physical
IDs attached to configured streams**. Our logical-only session supplied no
IDs, so it skipped the queries and left the unchecked RAW-size vectors empty.
Physical cameras 3, 2 and 4 actually advertise RAW10 and 4096×3072 YUV. The
previous suspicion of missing advertised RAW10 sizes was not the cause.

The experimental SDK collector now configures logical RAW16, logical
640×480 YUV preview with GPU texture usage, and physical 4096×3072 YUV
streams for each of those three cameras. It saves their genuine static
metadata and the configured stream list. `--stock-sdk-config` validates and
closes a session without capture. The preview usage is necessary for OEM
`IsPreviewStream` recognition. This remains a subset of `sat_photo_case`;
metadata, DOL and other stock surfaces are not all implemented.

Capture initially still failed: the preparation preview returned an error,
and offline RAW selection had no inputs. Forwarding the genuine decision's
sensor-mode list, master pipeline, feature and bracket fields fixes that
failure. Source evidence is `BaseMode.updateDolParameters`,
`BaseParameterConverter` and `Camera2Impl.setCaptureEVList`. All preparation
and capture buffers must succeed; the final collector has no failed-buffer
exception. It keeps buffer/fence checks and saves original partial results.

SDK partial results repeat tags, including a changing vendor PDAF status.
The merge now follows Android's `Camera3OutputUtils::sendCaptureResult`:
final metadata first, append earlier partials, then stock metadata sorting.
It preserves vendor transitions and the original partial files rather than
inventing a single status. Conflicting standard values or types still fail.
Reference: https://android.googlesource.com/platform/frameworks/av/+/refs/heads/main/services/camera/libcameraservice/device3/Camera3OutputUtils.cpp
(local inspected source `/tmp/op13-camera3-output.cpp`, lines 344–354).

Evidence, all private under `out/aps-sdk/`:

- `sdk-physical-config-v1/v2.log`: physical-stream configurations pass.
- `burst-sdk-physical-v8/v9.log`: five matched 4096×3072 RAW16 frames plus
  twelve saved preview frames; final v9 also requires successful preparation.
- `sdk-physical-frames-v8.log`: all 125,829,120 RAW pixel bytes survive stock
  buffer replay; `sdk-physical-preview-v8.log` checks all 5,529,600 preview
  bytes. SDK metadata access also passes.
- `sdk-physical-raw-range-v8.log`: actual RAW samples remain 62/63–1023.
  `process-sdk-physical-drm-v1.log` still fails four IO-coherent GPU imports
  and asserts `rawdark < rawsat` with APS black levels 1024, exit 139.
  No full core was retained or transferred. No quality success is claimed.
- `burst-sdk-session-recovery-v2.log` and
  `mirror-sdk-session-recovery-v2.log`: ordinary full-resolution capture and
  stock APS mirror still pass all 18,874,368 expected samples.

A genuine APS decision on v9's preview (`decision-sdk-physical-v1.log`)
now selects `ALGO_TURBO_HDR_DAYTIME_2DOL`: feature 50, bracket 0, four frames,
four precollected frames, master pipeline 1 and sensor-mode list
`3,-1,3,3,-1,-1,-1,-1`. The worker exits cleanly with observed ODNN unload
and closed CDSP descriptors. The saved decision is not yet paired with a
live capture in the same session.

The collector's bounded plan parser accepts this observed four-frame variant
as well as the earlier feature-48/bracket-25/five-frame variant. Manifest-v4
replay supports either count. `burst-sdk-turbo50-v1.log` captures all four
main RAW outputs and the preparation preview successfully;
`sdk-turbo50-frames-v1.log` verifies all 100,663,296 RAW bytes. Actual values
still occupy 10 bits (`sdk-turbo50-raw-range-v1.log`). Both variants report
precollect requested 4 / observed 0, measured against BOOTTIME timestamps.

`sdk-turbo50-metadata-v1.log` confirms the provider receives sensor mode 3
and returns it for the main sensor by preview frame 11. This is no longer
merely an unacknowledged request. Standard black-level pattern remains
64 in the saved result. The named Bayer bit-depth and vendor dynamic-black
entries are absent from that top-level result; their APS ingestion path
still needs investigation, including private nested metadata.

**Do not process the four-frame main-stream-only capture as a complete DOL
group.** `PhotoMode.needAddToTarget` selects a RAW16 DOL surface for feature
50; `Camera2Impl.updateStreamUseCase` recognizes stock short-exposure use
case `576460752303489024` when advertised. The configured stock case lists
`capture_raw10_dol`, so its dynamic format/target selection must also be
recovered. `ApsRawCapture` now explicitly rejects feature 50 until paired
DOL capture/replay exists. No unchanged-input HDR crash was repeated.

Further source evidence: `FlowUtil.checkOfflineBpcCondition` selects offline
BPC for 2DOL/3DOL on online-BPC version 3; `needMipirawUnpack` depends on
request format 37 and the genuine algorithm list. The `processRaw.enable`
and `raw.bpp` mappings found in the SDK are MTK-specific, not evidence for
setting those guessed tags on Qualcomm. Recover the actual Qualcomm RAW/BPC
and additional-stream contract before changing pixels, metadata, or import
cache flags. GPU cache ownership remains an independent unresolved problem.

C++/Java builds pass. These changes are diagnostic only; no production UI,
boot partition, or kernel change. Full HDR/night/AI superzoom quality,
complete lifecycle and native application integration remain unfinished.

Checkpoint health is in `sdk-physical-checkpoint.log`: unchanged probe21
#164 and boot `run-008`, lab PID 1189,
provider PID 1412, all three remoteprocs running, taint 4608 and five-camera
bridge. Provider core limit is zero. Final local and staged hashes match:
collector `artifact-010`,
SDK jar `artifact-011`.
`reject-incomplete-dol-v1.log` verifies explicit rejection before APS client
connection/initialization (expected process exit 1).

Incremental archive, after `aps-sdk-session-debug-v1.tar`:
`out/op13-lab-archive/cdsp-probe-20261016/aps-sdk-physical-v1.tar`, checksum
`artifact-012`.
It preserves the new collector/jar, v8/v9 and four-frame captures, genuine
new decision, failed HDR pixel/CL diagnostics and successful recovery/mirror.
The pixel dump directory is `.native-dump`, not `.rawdump`; the first archive
command used the wrong name, then the actual directory was appended and the
archive read back successfully. No process core is included.

### APS-selected RAW10 and paired DOL (2026-10-16)

**Correction to the earlier RAW16 interpretation:** the exact decoded device
configuration has `com.oplus.capture.surface.decision.support=1`, in addition
to online-BPC version 3. `BaseMode.getSurfaceFormatBySurfaceType(raw_output)`
therefore returns RAW10. `PhotoMode.needAddToTarget` delegates to BaseMode's
surface-decision branch, which compares the actual requested format (37)
for both ordinary picture and DOL surfaces. `getCaptureFormatList`'s RAW16
conversion is not the applicable branch for the observed all-zero format
list. The main request's raw-format hint also preserves the decision format
when surface decisions are enabled. The previous RAW16-only conclusion and
RAW16-DOL wording above were incomplete and are superseded here.

Source inspection used the exact stock SDK and decoded configuration;
private evidence is `stock-device-config-v2.json`, `BaseMode-simple.java`
and `PhotoMode-simple.java`. Jadx reports an unrelated decompilation error
and produces simple control-flow output; use the explicit branch/label
flow, not an assumed successful full decompilation. No proprietary source
is added to the distributable adapter.

The SDK collector now requests RAW10. Feature 50 additionally configures
another logical RAW10 stream with advertised short-exposure use case
`576460752303489024`; physical YUV streams and the GPU-texture preview stay
in the session. Each still request targets both RAW streams. Callbacks
require both buffers, successful status/fences and shared shutter/result
completion. Original metadata is saved for both buffers from the same
request, without inventing a separate short-exposure timestamp or exposure
value. The DOL stream has its own retained allocator pool.

Manifest version 5 records capture-stream count, exposure type (0 or 2) and
stream use case. `dol/` contains the paired stream. Replay validates both
buffers exactly and requires matching geometry, frame number, timestamp,
request and result metadata. `ApsRawCapture` accepts feature 50 only with
four valid pairs; older main-only artifacts still fail before APS client
connection. Feature 48 remains five requests with one stream. The previous
non-SDK RAW16 experiment remains available separately for comparison.

APS ingestion follows the stock `ExtensionConsumerImpl`/`ApsProcessor`/
`APSClient` path: four requests, capture-stream count 2, per-image `hdr_type`
0/2 and the shared request timestamp. The device's version-3 BPC policy,
RAW10 request and Turbo HDR algorithm select `process_aidl_bpc=1` through
`FlowUtil`; the feature-48 path uses 0. Both buffers remain alive until the
worker's cleanup. No synthetic scaling or black-level override was added.

Verified private evidence:

- `sdk-dol-config-v1.log`: all six streams configure successfully, including
  RAW10 main/short outputs and the genuine advertised use case.
- `burst-sdk-dol-v1.log`: four requests deliver eight 4096×3072 RAW10 buffers
  after successful preview preparation. Each has actual row stride 5120.
- `sdk-dol-main-frames-v1.log` and `sdk-dol-short-frames-v1.log`: all
  **125,829,120 bytes** across both streams round-trip exactly. Requests and
  SDK result access pass. Precollect is still requested 4 / observed 0.
- `sdk-dol-pair-samples-v1.log`: each pair has distinct full-file SHA256s;
  sampled values have similar means around 112.6. This does not validate
  the physical exposure ratio, useful HDR range, or stock quality.
- `process-sdk-dol-v1.log`: all eight APS add-frame commands return zero.
  Provider logs show genuine `Raw2Raw` offline work. The worker still exits
  139 after external OpenCL imports return -6. No output-quality success.
- `sdk-dol-unpack-range-v1.log`: all nine saved unpack/before-HDR intermediate
  files contain 12,582,912 samples each, ranges 62/63–1023. The new BPC path
  does not by itself establish a correct RAW scaling/metadata contract.

#### Live diagnosis of the new GPU failure

Automatic approval review rejected enabling process-core capture: current
user authorization covers stack/register diagnostics, not full process
memory. The rejected command did not run and no new core was created.
A permitted live-debugger alternative obtained stacks/registers and module
maps without exporting a process dump.

`APS_DEBUG_STOP=1` now supports bounded live attach for RAW diagnostics only,
forces core limit zero and rejects combination with `APS_CAPTURE_CORE=1`.
It stops the private Android launch shell, then executes the same worker.
Attach the static NDK lldb-server directly through chroot in the lab PID
namespace, as in the earlier provider diagnosis. ART's generated-code null
checks raise handled SIGSEGVs; pass those onward instead of mistaking them
for the terminal native fault. This run continued those low-address JIT
stops until the native failure.

`process-sdk-dol-live-v1-stack.log`, `-registers.log`, `-maps.log` and
`-mapped-stack.log` record the genuine native fault:

- Thread `CapThread_1`, SIGSEGV, fault address **0x1c0**, register **x0=0**.
- `libCB.so + 0x89ed88`: `ldr x8,[x0,#0x1c0]`. ELF load addresses were checked
  against the captured maps. `dol-libcb-fault.disasm` confirms the instruction;
  the actual symbol is obfuscated, so no invented semantic function name.
- Call chain proceeds through libCB, libOpenCL_adreno, the CL trace wrapper
  and ArcSoft Turbo HDR. libCB checksum
  `artifact-013`.
- The trace shows five failed IO-coherent external imports (two 3,145,728-byte
  buffers and three 25,165,824-byte buffers), followed by kernel submission.
  Kernel logs also record GPU translation faults at small addresses. A failed
  imported memory object reaching GPU work is strongly implicated; the
  exact object flow still needs tracing. This fault is distinct from the
  earlier deliberate `rawdark < rawsat` assertion. Its absence in this run
  does not prove that earlier RAW mismatch is resolved.

The debugger detached, but the worker remained in a group stop and its
180-second diagnostic timeout ended it (exit 124). The EXIT trap reported a
busy private DRM mount. Subsequent process inspection found no remaining
worker/debugger, and the private namespace ended. Temporary lldb-server and
relay files were removed. Do not describe this debug run as clean shutdown.
`process-sdk-dol-v1` separately establishes the ordinary worker's exit 139.

Recovery passes: `burst-dol-recovery-v1.log` captures fresh full-resolution
YUV; `mirror-dol-recovery-v1.log` verifies all 18,874,368 expected stock mirror
samples; `gpu-dol-recovery-v1.log` passes both real OpenCL contexts and all
512 arithmetic samples with teardown. `reject-incomplete-dol-v2.log`
confirms the older incomplete four-frame artifact is still rejected.
C++/Java builds, shell syntax and `git diff --check` pass.

Next prioritize the external GPU cache-ownership/import bridge using the
isolated numerical import probe, then validate the full HDR pipeline. RAW
scaling/metadata, physical exposure behavior, live decision/precollection,
night, AI superzoom and native UI integration remain outstanding. The
paired capture is a verified prerequisite, not stock feature/quality parity.

BPC policy cross-check: `com.oplus.preview.disable.bpc.support` is absent
from the decoded device configuration and plain camera-unit config;
`DefaultUtil` supplies its default `"0"`. Thus the version-3 2DOL branch
used above applies, rather than the alternative per-preview disable flag.

Checkpoint `sdk-dol-checkpoint.log`: unchanged boot/kernel, lab/provider
1189/1412, all three remoteprocs running, taint 4608, provider core limit 0,
no live debugger listener or retained core. Final collector checksum
`artifact-014`;
SDK jar `artifact-015`.
Local/staged hashes match. New incremental phone archive after the physical
session archive: `out/op13-lab-archive/cdsp-probe-20261016/aps-sdk-dol-v1.tar`, checksum
`artifact-016`.
`tar --compare` against all archived live artifacts passes. It contains
paired capture, stock intermediate pixel dumps, CL diagnostics, new worker
and recovery evidence; no full process dump. No kernel, boot or production
UI change was made in this checkpoint.

## External import rejection and repeated ownership probe (October 16)

The isolated GSL diagnostic now traces the actual
`ioctl_drm_sharedmem_map_ext_fd` dispatch, forwarding all seven arguments
and the result unchanged. The numerical probe prints the real OpenCL
device extension list and checks four successive CPU-write/GPU-compute/
CPU-read cycles over the same 25,165,824-byte external allocation, changing
the input salt each round. All uint32 expectations deliberately wrap.

Evidence under `out/aps-sdk/`:

- `stock-drm-import-trace-writeback-v1.log`: original one-round control
  passes all 6,291,456 values. GSL imports type 3, flags `0xc0c0b00`, offset
  zero, status zero, through a real DRM PRIME import.
- `stock-drm-import-trace-iocoherent-v1.log`: coherent policy still fails
  `clCreateBuffer` with -6, without entering that external GSL dispatch or
  issuing a PRIME import. This narrows the failure to an earlier userspace
  path; it does not identify the exact rejecting instruction.
- The advertised device extension list lacks
  `cl_qcom_ext_host_ptr_iocoherent` (and also lacks `cl_qcom_ion_host_ptr`,
  despite accepting the tested write-back ION descriptor). Do not advertise
  unsupported capability as a fix.
- `stock-drm-import-sync-v1.log`: four rounds pass all 25,165,824 checked
  uint32 values with CL map/unmap plus explicit DMA_BUF_IOCTL_SYNC.
- `stock-drm-import-cl-sync-only-v1.log`: the same four rounds pass with
  only CL map/unmap and queue completion, no probe-issued DMA sync ioctls.
  The returned map pointer equals the original allocation in every round.
  This is empirical evidence for this access pattern, not a proof of all
  cache states, queues, images, aliases, or stock HDR host-access behavior.

Reproduce the latter two with `APS_DRM_WC=1 APS_DRM_FIX_WAIT=1` and the
existing `--opencl-dmabuf` runner. Set `APS_DMA_CL_SYNC_ONLY=1` for the
CL-only control; default remains explicit DMA sync. `APS_DMA_CACHE=iocoherent`
still selects the failing HDR policy, without any fallback or policy change.
Both comparison processes exit zero with clean context teardown.

The [Khronos coherent-host-pointer extension](https://registry.khronos.org/OpenCL/extensions/qcom/cl_qcom_ext_host_ptr_iocoherent.txt)
requires a cached host allocation and an actual coherent GPU mapping.
The [ION extension](https://registry.khronos.org/OpenCL/extensions/qcom/cl_qcom_ion_host_ptr.txt)
requires map/unmap around host accesses. Next inspect stock HDR's actual
map/unmap, completion and host-access boundaries before designing an import
adapter. Do not infer that merely relabeling the cache policy is sufficient.
No new full HDR transaction was run in this checkpoint; the prior null
crash and RAW/metadata/exposure uncertainties remain unresolved.

Build with warnings-as-errors, runner syntax and `git diff --check` pass.
`stock-drm-import-checkpoint-v1.log` records unchanged boot, lab/provider
1189/1412, all three remote processors running and taint 4608. Diagnostic
SHA256s (local and staged match): probe
`artifact-017`,
GSL shim `artifact-018`.
Latest incremental phone archive after `aps-sdk-dol-v1.tar`:
`out/op13-lab-archive/cdsp-probe-20261016/aps-import-trace-v1.tar`, checksum
`artifact-019`.
Archive comparison passes. Restore its `data/local/omarchy-aps` members
under `/run/cam-hal`; its `root/op13-dev/.../import-trace-v1` log members
are relative to `/`. No production service, boot image or kernel changed.

## Synchronous external-import prototype (October 16)

The previous checkpoint led to an actual import adapter experiment, still
private and opt-in. Full HDR output and quality parity remain unverified.

The extended `aps-cl-trace.c` records create-buffer caller offsets, map/
unmap, completion, releases, and the raw bits of eight-byte kernel arguments
(these can also be scalar values; the trace does not label them all pointers).
`process-sdk-dol-access-v1.log`, exit 139, confirms five failed imports and
zero values subsequently submitted in memory-argument positions of stock
HDR kernels. Core capture was explicitly disabled. The caller is ArcSoft
`+0x711f4f4`, the return from its CL dispatch thunk at `+0x711f4c8`.

Static disassembly in `hdr-cl-buffer-access.asm` and
`hdr-buffer-ownership.asm` identifies the actual host-access distinction:

- The allocation dispatcher starts at `+0x711d6dc`. Its seven-entry jump
  table at `0x36a09cf` sends type 3 to `+0x711d8c8` (external fd/pointer),
  type 6 to `+0x711d810` (rpcmem allocation), and types 0/5 to ordinary
  CL allocations. The constant at `0x71750` is `{0x40a8, 0x40a9}`.
- `+0x711d368` maps types 0 and 5 with CL_MAP_READ|CL_MAP_WRITE and type 1
  as an image; types 3 and 6 skip that path. `+0x711d4f0` similarly skips
  CL unmap for the external/rpcmem types. A cache enum substitution alone
  therefore cannot rely on stock's map/unmap operations for these buffers.
- These stripped private functions are identified by instruction offsets,
  not by the unrelated nearest exported `ARC_TRH_DCIR_Reset` symbol printed
  by objdump. No proprietary instruction was patched.

`aps-cl-import-bridge.h`, included in the trace wrapper, now provides
`APS_CL_SYNC_IMPORT=1`. It recognizes the exact coherent ION buffer
descriptor/flags, duplicates the real dma-buf fd, flushes existing host
writes, imports through the real write-back path, and registers a real CL
destructor callback. Wrapped queue operations release CPU ownership with
DMA_BUF_IOCTL_SYNC, execute the original operation, require real clFinish
success, and restore CPU ownership. CL buffer/image transfers and map/unmap
are wrapped as well as NDRange submission. Defaults remain forwarding only.

This first prototype synchronizes all imports in an adapted context and
requires one submitting/allocating host thread for that context. It rejects
cross-thread use, event callbacks and extension-function dispatch with
explicit exit 86. It is an audited subset experiment, not a complete CL ICD
or a production compatibility layer. It does not yet handle all possible
queue APIs, imported aliases, arbitrary host-pointer transfer overlap or
shared-context ownership. Do not remove the guards to get a longer run.

`aps-dmabuf-probe --iocoherent --direct-host` deliberately writes/reads the
actual allocation without CL map/unmap or probe-issued DMA sync, exercising
the adapter's ownership transitions. The runner invocation is:

```sh
APS_DRM_WC=1 APS_DRM_FIX_WAIT=1 APS_CL_TRACE=1 APS_CL_SYNC_IMPORT=1 \
  APS_DMA_CACHE=iocoherent APS_DMA_DIRECT_HOST=1 \
  bash aps-stock-drm-probe-lab.sh --opencl-dmabuf
```

`stock-drm-import-direct-host-v1.log` and final-build `v2.log` both pass
four rounds/all 25,165,824 uint32 values, with real GPU commands, zero
mismatches and the imported-fd destructor observed. Trace-only regression
`stock-drm-import-trace-regression-v2.log` also passes all four rounds.
This verifies that specific data path, not the correctness of HDR kernels.

The full SDK runner requires both `APS_CL_TRACE=1` and `APS_STOCK_DRM=1`
when enabling the prototype. `process-sdk-dol-sync-import-v1.log` uses the
unchanged paired capture and real algorithms. It accepts 79 adapted
imports, records 206 successful NDRange enqueue returns and 147 explicit
adapter completion boundaries, with no failed -6 buffer imports. It
destroys 65 tracked imports before stopping at the shared-context guard:
six new buffers were allocated by thread 4506 in context
`0xb400fffee526e840`, then another thread attempted an import. Exit 86 is a
deliberate incomplete run, not clean APS uninitialization or HDR success.
The final build additionally logs both thread IDs when rejecting this case.

The same run exposes pre-existing stock-driver concerns now reachable:
unsubmitted timestamp warnings for GSL context 4 (timestamps 1–4), and
ArcSoft DSP clock/power method failures `0x80000401`. Successful CL return
codes alone do not settle those warnings or validate output. Both GPU
runners now reject unsubmitted timestamp/import/context errors even if
Java or numerical code prints a completion marker. Ordinary SDK workers
explicitly default to core limit zero; no process dump was produced here.

Next replace context-wide CPU synchronization with tracking of the actual
buffers used by each queued command, including kernel arguments, derived
images/subbuffers, references and aliases. Serialize genuine submissions
as needed while supporting distinct host worker threads; verify concurrent
numerical cases before another HDR run. Separately investigate context-4
timestamp mapping/submit ordering, then validate real HDR output and the
still unresolved RAW scaling, metadata, DOL exposure and precollection.
Night/AI superzoom and UI integration remain later required work.

Recovery: `gpu-sync-import-recovery-v1.log` passes both contexts/all 512
arithmetic samples and teardown; `mirror-sync-import-recovery-v1.log`
verifies all 18,874,368 stock APS6 mirror samples. Build warnings-as-errors,
shell syntax and `git diff --check` pass. `sync-import-checkpoint-v1.log`
records unchanged boot/kernel and lab/provider 1189/1412, all remoteprocs
running, taint 4608, no remaining app_process64 worker or retained core.
Final local/staged SHA256: wrapper
`artifact-020`,
probe `artifact-021`.
Incremental archive after `aps-import-trace-v1.tar`:
`out/op13-lab-archive/cdsp-probe-20261016/aps-sync-import-v1.tar`, checksum
`artifact-022`.
Archive comparison passes. As above, `data/local` members restore under
`/run/cam-hal`, `root/op13-dev` evidence members under `/`. No production
camera service, UI, kernel or boot image changed.

### Per-command external imports and first complete HDR images

The next experimental adapter replaces the single-owner/context-wide guard
with per-command operands. It tracks successful kernel arguments, object
generations, duplicate dma-buf imports by device/inode, subbuffers and
buffer-backed images. Each command retains its actual imported operands,
transfers their cache ownership, finishes the real GPU work, then restores
CPU ownership and releases the command references. A dispatch mutex
serializes GPU operations while independent CPU workers can populate their
own allocations. Event dependencies resolve outside that mutex. Unsupported
extension lookup, event callbacks and kernel cloning still fail closed;
this is not a complete production OpenCL implementation.

`aps-dmabuf-thread-probe.c` exercises two host threads in one CL context,
separate allocations/queues, duplicate imports, subbuffers, buffer-backed
images, parent-handle release, alternating kernels, and direct CPU reads
without caller-issued map/unmap or DMA synchronization. Initial
`stock-drm-import-threads-v1.log` passes all 1,048,576 uint32 samples over
eight rounds per worker, with clean teardown. Full-size
`stock-drm-import-per-buffer-v1.log` passes all 25,165,824 checked uint32
values. Invoke the new concurrent mode with:

```sh
APS_DRM_WC=1 APS_DRM_FIX_WAIT=1 APS_CL_TRACE=1 APS_CL_SYNC_IMPORT=1 \
  bash aps-stock-drm-probe-lab.sh --opencl-dmabuf-threads
```

`process-sdk-dol-per-buffer-v1.log` completes the actual Turbo HDR / offline
IPE / CFR / mask-refine transaction for the existing paired RAW10 capture.
It returns 4096×3072 NV21 (18,874,368 bytes), registers and destroys all 199
adapted imports, and completes all 744 kernel enqueues / 772 adapter
boundaries. Stock `RawNightHDR_RGB_Run` returns 0, APS uninitializes, ODNN
unloads and CDSP descriptors close. **The runner still exits 1 for stock
timestamp warnings. This is a completed transaction, not a passing HDR
diagnostic or stock-quality validation.**

The user explicitly authorized copying/inspecting all camera artifacts,
provided they are not committed publicly. Images and proprietary traces
remain exclusively in ignored `out/aps-sdk/` and private phone storage.
No images were staged, committed or published. Visual inspection found a
roughly 512-pixel dark square at the first output's upper-left corner.
Its interior luma range was 0–16. Four subsequent replays produce exactly
identical complete NV21 byte streams with visible scene detail in that
corner (interior luma 12–112): `process-sdk-dol-timestamp-v1`,
`process-sdk-dol-flush-v1`, `process-sdk-dol-flush-v2`, and
`process-sdk-dol-fence-v1`. Their common checksum
`artifact-023`.
See ignored `per-buffer-image-comparison-v1.txt`. Because timestamp tracing
alone preceded the first good replay, neither explicit flush nor the later
fence guard is proven to have fixed the original defect. Warm-state/timing
effects remain possible; do not label the corner bug resolved.

GSL tracing now records issue/check/wait/read arguments and results and the
actual DRM queue/fence associated with each successful submission. The
stock 8-argument issue ABI was checked against the hash-pinned library's
disassembly. The first two initialization contexts each attempt an infinite
wait for timestamp 1 before its submission; these return -5. Later lookup
warnings also occur inside submission processing before the requested
timestamp is submitted. Explicit `clFlush` did not eliminate them and was
removed. These warnings remain diagnostic failures; they have not been
filtered away or converted into fabricated success.

To strengthen the experimental synchronous-import guarantee, the GSL shim
now additionally waits for every successful real DRM submission's actual
queue/fence when `APS_CL_SYNC_IMPORT=1`. It calls the original MSM
WAIT_FENCE ioctl with a 30-second monotonic deadline, retries EINTR, and
exits 86 on failure. This preserves all stock timestamp behavior. It adds
no fake completion and does not enable synchronous submission in ordinary
GPU diagnostics. The final fenced HDR replay records 744 successful
submissions and 744 successful explicit kernel waits, zero failed explicit
waits, all 199 imports destroyed, and the same image bytes. The two stock
initialization wait errors still make the runner exit 1.

Final-build `stock-drm-import-direct-fence-v1.log` passes the full-size
25,165,824-value direct-host check with exit 0.
`stock-drm-import-threads-fence-v1.log` has zero numerical mismatches across
1,048,576 values and clean object teardown, but exits 1 because stock
timestamp lookup warnings remain. Do not describe this final concurrent
diagnostic as a clean pass. `gpu-timestamp-trace-v1.log` passes the existing
two-context test; `mirror-per-buffer-recovery-v1.log` passes the existing
18,874,368-byte APS6 mirror regression.

`process-sdk-dol-flush-v1.native-dump` contains intermediate pixel evidence.
The pre-HDR first RAW16 frame ranges 63–1023; the post-HDR 16-bit YUV words
range 45–1022. This dump stores the ten-bit samples in the low bits, so a
standard MSB-aligned P010 viewer must shift them left six bits first.
Inspection after that conversion shows scene detail before IPE as well as
in the final image. This does not settle RAW level interpretation, real
DOL exposure separation, live decision/precollection parity, or comparison
with a stock Android reference capture. Night, AI superzoom and native UI
integration remain required work.

Final wrapper checksum
`artifact-024`;
GSL shim:
`artifact-025`;
thread probe:
`artifact-026`.
Warnings-as-errors build, shell syntax and `git diff --check` pass. All
workers used core limit zero. No production camera service, kernel, boot
partition or UI was changed at this checkpoint.

Private incremental recovery archive after `aps-sync-import-v1.tar`:
`out/op13-lab-archive/cdsp-probe-20261016/aps-per-buffer-v1.tar`, checksum
`artifact-027`.
`tar --compare` passes. Restore `data/local` members under `/run/cam-hal`
and `root/op13-dev` evidence members under `/`, as for earlier increments.
`per-buffer-checkpoint-v1.log` confirms unchanged boot ID
`run-008`, lab/provider 1189/1412, all three
remoteprocs running, taint 4608, no remaining app_process64 worker or
camera-worker core file. The next investigation should correlate the two
initialization wait failures and future-timestamp lookup warnings with
actual GSL caller/thread ordering, then test replay reproducibility in a
fresh worker/cache state. Keep the diagnostic failure gate intact until
the synchronization behavior is understood.

### Submission-order fix and rear-night initialization (October 16)

`process-sdk-dol-wait-stack-v1.log` identifies the timestamp failure as a
race between stock worker threads, rather than a failed MSM submission.
For example, submission runs on tid 6662 while completion tid 6714 waits
for context 2 / timestamp 1 before the stock mapping exists. The failing
thread has no active submission. Its stack includes libgsl offsets
`1fbbb8`, `ccff8`, then libCB `939010`, then the GSL thread trampoline.
The issue thread subsequently submits and completes the real fence. Only
call-stack addresses were captured; no process memory dump was generated.

The GSL adapter now publishes the latest timestamp under the context lock
after the genuine issue call returns. Contexts have generations, and
removal/failed issue wakes waiters. A boolean timestamp check for a known
future submission returns **not ready (0)**. An infinite completion wait
sleeps on a condition variable until the mapping is available, then calls
the original stock wait against the actual queue/fence. No completion is
fabricated. Recursive waiting from a submitting thread fails closed;
finite-timeout waits retain stock behavior and are not yet generalized to
wait for a future submission. Timestamp advancement uses wrap-aware
comparison rather than regressing if successful issue calls finish out of
order. Existing diagnostic error filters remain unchanged.

Verified outcomes:

- `stock-drm-import-submit-order-v1.log`: both CPU workers, all 1,048,576
  arithmetic samples, alias lifecycle and teardown pass; exit 0, no
  unsubmitted-timestamp warnings.
- `process-sdk-dol-submit-order-v1.log`: full HDR replay passes the runner;
  exit 0. It observes 222 pending checks and 222 deferred waits, zero
  timestamp errors, 744 successful explicit kernel-fence completions and
  all 199 imports destroyed. ODNN/CDSP cleanup completes.
- Final-loader `process-sdk-dol-submit-order-v2.log`: another exit-0 HDR
  replay, 183 pending/deferred checks, the same 744 fences and 199 imports,
  and clean cleanup. NV21 SHA256 remains
  `artifact-023`.
- `gpu-submit-order-recovery-v1.log`: both ordinary contexts and all 512
  arithmetic samples pass with teardown, without synchronous-import mode.

These are genuine processing/replay passes, not proof of stock reference
quality or cold-cache reproducibility. The previously observed corner
defect and capture-plan limitations still require investigation.

The Java diagnostic now supports
`--decision-mode PREFIX FRAME_DIRECTORY NEW_OUTPUT_DIRECTORY common|night`.
It uses the actual mode's rear-camera algorithm configuration for init and
the same mode string for previewDecision. The mode names come from stock
`ApsConstant`, and the enabled algorithm list comes from the decoded device
configuration. Every decision request's scalar parameters are saved beside
the response. It explicitly identifies the use of saved preview metadata;
no live mode-specific session or new pixels are implied.

Night decision initially exposed an additional GLES namespace issue.
`decision-night-v1.log` and `v2.log` obtain decisions but fail ODNN cleanup:
the system EGL loader sends the vendor driver into the default sphal
namespace, loading a second GSL instance without the DRM adapter, and
waiting for QSPM on a different Binder bus. A temporary genuine QSPM HAL
on the vendor bus did not resolve the system-bus wait. A bounded system-bus
QSPM test reached the next failure: unadapted coherent-cached allocations
failed, and the worker segfaulted (exit 139, core limit zero). Logs are
`qspm-service-v1`, `qspm-system-service-v1`, `decision-night-qspm-v1` and
`decision-night-qspm-system-v1`. Both temporary services have stopped.

With `APS_STOCK_DRM=1`, `aps-worker-loader.c` now routes exactly the stock
`/vendor/lib64/egl/libEGL_adreno.so`, `libGLESv1_CM_adreno.so` and
`libGLESv2_adreno.so` loads into the existing APS namespace, including when
the caller is the system EGL library. GLES and OpenCL therefore use the
same adapted GSL and vendor Binder instances. Non-stock-DRM mode keeps its
prior loading behavior. This is a namespace fix, not a replacement QSPM
service or a fabricated profile response.

`decision-night-namespace-v1.log` and `v2.log` both exit 0 with ODNN unload
and `CDSP descriptors closed=yes wait=0`. The second test explicitly checks
that neither temporary QSPM service remains running. To reproduce:

```sh
APS_CAPTURE_CORE=0 APS_CDSP=1 APS_STOCK_DRM=1 OMARCHY_LOG_PRIORITY=3 \
  bash aps-sdk-probe-lab.sh --decision-mode \
  /data/local/omarchy-aps/main0-tags \
  /data/local/omarchy-aps/burst-sdk-dol-v1/preview \
  /data/local/omarchy-aps/NEW_NIGHT_DECISION night
```

The saved bright scene still selects `ALGO_TURBO_HDR_DAYTIME_2DOL`, feature
50, four frames plus four precollect frames and the Turbo HDR/CFR/mask
pipeline. The night response requests format 32 (RAW16), unlike the
existing common-mode capture plan's RAW10 request. The capture/replay
validator intentionally still rejects uninspected night plans. Next work
requires actual night/zoom session parameters and live decisions, genuine
low-light inputs and correct capture sequences; changing a mode string is
not evidence that the night or superzoom image pipeline works.

Final staged/local SHA256: GSL adapter
`artifact-028`;
SDK probe jar
`artifact-029`;
worker loader
`artifact-030`.
Native warnings-as-errors builds, Java compilation, shell syntax and
`git diff --check` pass. ECJ retains its existing closeable warning on the
`frames.get(0).format` expression; frame ownership is held by the enclosing
process lifecycle. `submit-order-checkpoint-v1.log` confirms unchanged boot,
lab/provider 1189/1412, all remoteprocs running, taint 4608 and no remaining
APS/QSPM worker or retained core. No production service, boot image or
camera UI was modified. Full parity remains unachieved.

Private recovery increment after `aps-per-buffer-v1.tar`:
`out/op13-lab-archive/cdsp-probe-20261016/aps-submit-order-v1.tar`, checksum
`artifact-031`.
Archive comparison passes. Restore `data/local` members under `/run/cam-hal`
and `root/op13-dev` evidence under `/`. All image/proprietary artifacts
remain private/ignored; nothing was staged, committed or published.

## Real zoom capture and stock decision context (October 16)

The bounded collector accepts `--preview-zoom RATIO` for the standard
`android.control.zoomRatioRange`, and `--stock-preview-zoom RATIO` for the
stock SDK's `com.oplus.custom.zoom.range`. The latter follows the inspected
`ZoomHelper`: require at least four FLOAT entries and use entries 0/1 for
the minimum/maximum. On this logical rear camera these ranges are 0.6–20
and 0.6–120, respectively. The SDK's `Camera2Impl.setZoomRatio` writes
`CONTROL_ZOOM_RATIO` when the device's `sat.need.set.zoomratio` setting is
enabled, as it is here. No invented zoom range or rescaled result is used.

Preview diagnostics require 640×480, use the real preview request template
and GPU-texture stream, wait 30 warmup frames, and retain the requested
frames only after actual buffer/fence completion. Every retained merged
result must report the requested finite FLOAT zoom within 0.1%. Actual
request/static/result metadata and I420 pixels are saved privately.

Verified local logs under ignored `out/aps-sdk/`:

- `preview-zoom3-v1.log`, `preview-zoom20-v1.log`: exit 0, four matched
  frames each, all measured at the requested zoom.
- `preview-zoom120-v1.log`: exit 0, vendor range 0.6–120, frames 30–33
  all report 120. This is preview capture, not stock APS photo processing.
- `preview-zoom121-rejected-v1.log`: expected exit 1, rejects the ratio
  before opening a camera session. It does create the empty diagnostic
  output directory before validating the range.

`--decision-mode PREFIX FRAMES NEW_OUTPUT common|night [rear_sat]` now
optionally adds an explicit inspected subset of stock decision context:
`sat_open=1`, `camera_type=rear_sat`, the actual mode name, and
`upscale_open` from that mode's real enabled algorithms. It requires a rear
logical multi-camera snapshot. These are settings, not fabricated result
metadata; the decision zoom still comes from the actual captured result.
This is not the complete stock app request-tag map.

`decision-zoom3-v1` and `decision-zoom20-v1` choose five-frame RAW10 Turbo
HDR, feature 48, bracket 25, four precollect frames, APS internal sensor 3
(telephoto; framework public ID 4), master pipeline 2, with Turbo HDR and mask refinement.
`decision-zoom20-sat-v1` and `decision-zoom120-sat-v1` add ordinary
`aps_algo_upscale`, still feature 48 with no `aps_algo_ai_sr` and zoom
feature 0. All four decision runs exit 0. The current RAW capture/replay
validator intentionally does not accept these different telephoto plans;
no zoom RAW capture or processed zoom photo is claimed.

Added `--decision-config NAME NEW_FILE`, limited to the three inspected
decision configuration basenames. It uses the genuine stock decoder and
normalizes only JSON objects/arrays, refusing to overwrite destinations.
The initial missing `.json` suffix failed cleanly; the corrected runs all
pass. Private decoded evidence:

- `preview-decision-params-v2.json` (parameter/enum definitions);
- `preview-decision-config-v1.json` (preview selection rules);
- `algo-traversal-config-v1.json` (traversal rules).

The next AI-HD work belongs at capture/process time. Inspected stock
`ProducerImpl.beforeCapture` supplies `aiHd_sdsr_enable` from the capture
request tag. `APSClient.processImages` supplies separate byte-array objects
named `aihd.telephoto` and `aihd.downscale` from `AiHdParam`. App
`BaseMode.d5` creates these values from zoom and the AI-HD switch, using
little-endian structures in `y6.a` / `lu.a`; the exact object serialization
and full capture wiring still need recovery. The decoded device config
enables tele SDSR and sets the AI-HD default threshold to 60×. App
`k0.a0` additionally checks memory above 8 GiB. A separate cloud-HD branch
exists; do not assume it is active on this device or substitute network
processing. No AI-HD capture field has been blindly added to preview
decisions. Searching `module/a.java` for 120 initially found video FPS
logic, not the zoom path; use `ZoomHelper` and the vendor range instead.

Next: recover matching telephoto stream/request/precollection behavior,
then carry the genuine capture-time AI-HD settings and objects through
APS. Compare resulting full-resolution pixels against the preserved stock
references. Actual night inputs, other modes, quality and UI integration
remain unfinished. Existing main-camera HDR results still apply.

Final local/staged SHA256: collector
`artifact-032`;
SDK probe jar
`artifact-033`.
The tested 120× collector before the final help-text-only change was
`artifact-034`.
Native/Java builds, shell syntax and whitespace checks pass; the prior
ECJ closeable warning remains. `zoom-checkpoint-v1.log` records unchanged
boot ID `run-008`, lab 1189, running DSPs and
taint 4608. No production camera UI or service was changed. All images,
proprietary configs and traces remain private and ignored; nothing was
staged, committed or published.

Private recovery increment after `aps-submit-order-v1.tar`:
`out/op13-lab-archive/cdsp-probe-20261016/aps-zoom-v1.tar`, checksum
`artifact-035`.
Archive comparison passes; an identical local copy is ignored at
`out/aps-sdk/aps-zoom-v1.tar`. It preserves all three zoom preview captures,
four zoom decisions, decoded configs, final diagnostic binaries, and
source/log evidence. Restore `data/local` members under `/run/cam-hal` and
`root/op13-dev` evidence under `/`. Do not commit either archive or its
proprietary/image contents.

## Telephoto RAW capture, precollection and HDR replay (October 16)

`cam-aps-burst --stock-sdk-tele-plan DECISION_TSV` now binds a telephoto
capture to the sibling `decision-request-N.tsv` for the same decision file
number. It validates the inspected rear-SAT context, finite measured zoom,
feature/count/bracket combination, internal sensor 3, master pipeline 2,
and the exact Turbo HDR/mask/upscale list. It preserves both original TSVs.
The vendor zoom range is independently checked against real characteristics.
Unsupported night/SR plans still fail. This remains a saved-decision replay,
not a decision/capture feedback loop within one live session.

Two necessary capture corrections were verified:

1. The decision must come from the SDK capture session's previews. Replaying
   the simple preview's feature-48/five-frame plan rejects the preparation
   buffer (`burst-sdk-tele120-v1/v2.log`). The collector now closes the
   session and preserves only genuinely completed preview frames on that
   failure, while still returning failure and writing no RAW completion
   manifest. The v2 evidence retained 30 previews; `preview-last12` is an
   explicitly documented selection of unchanged frames 18–29. Current code
   saves the last twelve directly. All twelve stock decisions on those
   SDK previews select feature 50, four paired DOL exposures, bracket 0,
   internal sensor 3, master pipeline 2 and sensor modes
   `3,-1,3,3,-1,-1,-1,-1` (`decision-sdk-tele120-v1.log`, exit 0).
2. Stock `Camera2Impl.setParamsInFirstFrame` resumes repeating preview.
   Ending our requests at the RAW burst returned all eight buffers but no
   shutter/results (`burst-sdk-tele120-dol-v1.log`, exit 1). A bounded tail
   of twelve real preview requests resolves this. Callback routing and
   completion checks distinguish warmup, RAW/DOL and trailing preview;
   only capture requests enter the RAW manifests. The SDK collector now
   uses 30 warmup previews, one EV preparation preview, the burst, and
   twelve trailing previews. All expected buffers/fences/results must pass.

The first otherwise-complete telephoto capture (`...dol-v2`) failed our
incorrect public-ID expectation. **Correction:** APS internal sensor 3 is
framework public camera **4**, not public camera 3. Genuine static lens
characteristics show public 2 = 6.06 mm main, public 3 = 2.30 mm ultrawide,
public 4 = 13.85 mm telephoto. The captured result reports public ID 4 and
13.85 mm. `tele-id-snapshot.tar` and `tele120-frame31.metadata` preserve the
source evidence. Current collector and replay validate the public active
ID and focal length against saved public-4 characteristics, separately
from APS's internal sensor ID. No metadata was rewritten.

`burst-sdk-tele120-dol-v3.log` exits 0: frames 31–34, 4096×3072 packed RAW10,
four primary/short pairs, all measured zoom 120 and focal length 13.85 mm.
All four shutter times precede capture submission: precollect requested 4,
observed 4. `tele120-main-import-v1.log` and `tele120-short-import-v1.log`
both exit 0; every byte of all eight buffers survives real vendor-buffer
import/export, with matching SDK metadata and timestamps. Exposure-pair
separation and absolute RAW levels still need image-quality validation.

Main-camera regression exposed the warmup requirement independently:
`burst-sdk-main-tail-v1` with only twelve warmup previews still observes
zero precollected exposures. `burst-sdk-main-tail-v2` with thirty warmup
previews observes all four and captures both RAW streams successfully.
`process-sdk-main-tail-v1/v2.log` both pass full HDR with clean ODNN/CDSP
cleanup and identical fresh NV21 output checksum
`artifact-036`.
The second run uses the final telephoto-aware Java validator. These are new
scene pixels, not a hash comparison to the earlier saved HDR scene.

`ApsRawCapture` now accepts only the inspected telephoto DOL variant, with
observed precollection 4, the saved decision context, request/result zoom,
public active-camera/lens checks, and actual master-pipeline request tag.
`QComPlatformDiff.getApsRoleValueAndPhysicalId` maps `rear_sat` master 2 to
APS `image_role=3, physical_id=3`; these are not framework public IDs.
The replay carries that mapping plus SAT/upscale settings. Physical
metadata lookup uses the inspected APS ID when such a result exists; it
does not invent absent physical metadata. The main-camera path is unchanged.

`process-sdk-tele120-v1.log` exits 0 through genuine telephoto Turbo HDR,
offline IPE and mask refinement, returning 4096×3072 NV21, role 3, crop
(1996,1495)–(2099,1572), clean ODNN unload and closed CDSP descriptors.
Output checksum
`artifact-037`.
**Do not call this working AI superzoom:** `OcamUpscaleV3` initializes but
explicitly reports `Process do not need upscale`, crop stage 1, output
format 35, UP time 0. It also reports missing tele-upscale static parameters.
No `aps_algo_ai_sr` has executed. Private pixel inspection shows a blurred
brown scene with little detail; this is not a stock-reference quality pass.
A useful follow-up is a steady scene with readable distant text.

Next work: carry the stock crop/output/upscale contract and capture-time
AI-HD scalar/byte-array objects into this now-working telephoto RAW replay.
Useful inspected files: `QComPlatformDiff.java` around 961,
`ConsumerImpl.java` around 2250 (image role/HDR exposure dispatch),
`ApsProcessor.java` around 2597/2714 (upscale/crop), `APSClient.processImages`,
and app `y6.a`, `lu.a`, `BaseMode.d5`. Do not conflate skipped ordinary
upscale, the separate AISR registry, and AI-HD SDSR. Live decision coupling,
exposure/level validation, low light, remaining stock modes, quality
comparisons and production camera UI integration are still outstanding.

Final collector checksum
`artifact-038`;
SDK jar `artifact-039`.
Native/Java builds, shell syntax and whitespace checks pass. The existing
ECJ closeable warning remains. A subsequent source comment only clarifies
that selecting upscale is not evidence it scaled. Final health evidence
`tele-capture-checkpoint-v2.log`: unchanged boot ID, lab/provider 1189/1412,
all three remoteprocs running, taint 4608, no APS worker or active app socket.
No production service, kernel or UI changed. All images/configs/traces stay
private/ignored; no Git staging, commit or publication occurred.

Private restore checkpoint: `aps-tele-capture-v1.tar` (662 MB), checksum
`artifact-040`,
exists both in phone `out/op13-lab-archive/cdsp-probe-20261016/` and local ignored
`out/aps-sdk/`; the completed transfer hashes match. It includes capture
failures and successes, imports, three processing outputs/traces, collector,
SDK jar and `tele-capture-evidence-v1` source/log documentation. Restore
`data/local` members under `/run/cam-hal`, and `root/op13-dev` under `/`.


## Oscilloscope scene and verified AI-HD objects (October 16)

In a fixed oscilloscope scene, `scope-preview3-v1` correctly refused the
busy socket. Closing the Quickshell camera client freed it while leaving
the provider running. Subsequent captures succeeded.
The native UI's largest shortcut is 10x, while its hardware zoom range is
currently the standard 20x; 120x remains an isolated vendor-range diagnostic.

Private captures `scope-preview3-v2`, `scope-preview10-v1`,
`scope-preview20-v1`, and `scope-preview120-v1` each returned four matched
640x480 I420 frames, with measured zoom matching the request. Pixel
inspection shows readable panel lettering at 10x/20x. At 120x the center
falls on only part of a button, rather than a complete text target. The
saved 120x HDR crop matches this view and is soft; this is not stock quality
parity. No phone repositioning was requested or performed.

`scope-sdk-tele120-v1` passes the existing saved SDK plan: four primary and
four short RAW10 frames, public camera 4 / APS sensor 3, 13.85 mm, actual
zoom 120, precollection requested/observed 4. This still replays the prior
session's decision; it does not establish live scene-decision coupling.
`scope-process-tele120-v1` completes genuine HDR, output NV21 4096x3072,
luma 29..165. Upscale still explicitly skips. Result checksum
`artifact-041`.

New `--aihd-object-probe APK ZOOM NEW_DIRECTORY` runs only the actual stock
app's small parameter constructors and setters in the isolated ART host.
It accepts zoom 60..120 and refuses existing output directories. The stock
APK checksum
`artifact-042`;
it was privately copied as `aihd-stock-camera.apk`, made read-only, and
verified identical. It was not installed as an Android app.

Both real classes `y6.a$b` (telephoto) and `y6.a$a` (downscale) allocate
63 bytes: a little-endian float 1.0 at offset 0, the scalar at offset 4,
and zero padding from offset 8. The default scalar at offset 4 is zero.
The inherited `lu.a$c.d(float)` setter writes offset 4, not offset 0.
At zoom 120 the stock app's inspected `BaseMode.d5` sets telephoto=120,
downscale=16 when AI-HD is enabled. `aihd-objects120-v1` establishes the
actual layout; v2 additionally compares all bytes produced by our encoder
against the executed stock constructors/setters and passes. The genuine
device config advertises tele SDSR support and AI-HD threshold 60.

Opt-in `APS_AIHD_SDSR=1` now forwards `aiHd_sdsr_enable=1` in RAW parameters
and beforeCapture, and supplies both verified byte arrays through the exact
APSClientWrapper `processimages_aihd.*_BYTE_BASIC_ARRAY_` keys. It is limited
to validated telephoto plans at zoom 60..120 and the CDSP diagnostic runner;
default replay behavior is unchanged. Serialized objects are preserved
beside the processing parameters for inspection. The new source uses our
own encoder; no proprietary source is compiled into the probe.

`scope-process-aihd120-v1` exits 0. APS returns both 63-byte AI-HD objects
in its result extension metadata. The saved scalar flag is 1, and `cmp`
confirms replay objects exactly match `aihd-objects120-v2`. However, output
pixels are byte-identical to the baseline hash above, upscale still skips,
and no AI-SR/SDSR inference is demonstrated. Receiving extension objects
is **not** evidence of AI upscaling. The missing tele-upscale static params
warning remains. Next inspect stock crop/output/static metadata and the
actual AI-HD processing/deferred-job route rather than assuming these
objects alone enable it. The ordinary AISR registry is also a separate path.

Current jar checksum
`artifact-043`.
Build, shell syntax, whitespace checks, stock-object comparison, and both
actual scene replays pass; the pre-existing ECJ Closeable warning remains.
`scope-aihd-checkpoint-v1.log` records unchanged boot ID
`run-008`, taint 4608, all three remoteprocs
running, 3.3 GB free in the camera tmpfs and no active camera app socket.
All captures, APKs, decompilations and logs remain private/ignored.
Full feature/quality parity, live decision feedback and app integration
remain incomplete. Nothing was staged, committed or published.

Private checkpoint `aps-scope-aihd-v1.tar` (229 MB), checksum
`artifact-044`,
is verified on persistent phone storage `out/op13-lab-archive/cdsp-probe-20261016/`
and local ignored `out/aps-sdk/`. Restore its `data/local` members beneath
`/run/cam-hal`. It contains all four preview scenes, the matched RAW burst,
both processing outputs and CL traces, both stock-object probes and the
current jar. The APK is excluded because the original stock extraction is
already preserved separately. Source and logs are in the workspace and
ignored `out/aps-sdk/`; do not publish any image/config/binary evidence.

## Stock decision context and Hybrid RAW investigation (October 16)

The camera app remains closed; this investigation uses the saved scope
preview metadata and RAW captures without moving the phone. Full feature
and quality parity remains incomplete.

`ApsProcessProbe` now obtains the actual logical camera type from the saved
provider characteristic `org.codeaurora.qcamera3.logicalCameraType.logical_camera_type`.
The provider advertises BYTE, not INT32, and the actual value is 2 (SAT).
The new bounded JNI `metadataBytes` reader requires the original type and
widens unsigned bytes without rewriting metadata. The existing INT32 reader
keeps its type check. Standalone ART cannot resolve this characteristic by
framework vendor-key name without cameraserver's descriptor, so the probe
uses the unique numeric ID from the saved provider vendor-tag table.

Decision replay also supplies the inspected stock main-menu/system-camera
context. For SDK input directories named `preview`, it validates the parent
completed capture manifest before loading buffers, carries operation mode
32769 into initialization, and saves `source-session-manifest`. Such previews
now require a completed version-5 RAW10 logical-camera-0 parent session;
failed/incomplete captures are rejected. Every processing run now saves
`init-parameters.tsv`. The native log's separate `appsetinitmode=0` is not
evidence that the supplied operation_mode=32769 was lost.

`scope-decision-stock120-v4` through v7 all complete. Correcting camera mode
changes the returned sensor mask from all-zero to `0,0,1,0`; master pipeline
2 and APS physical sensor 3 remain consistent. V7 preserves the parent
operation mode and all initialization parameters. Nevertheless, all twelve
decisions still select feature 50, four RAW10 frames, precollection 4,
Turbo HDR, mask refinement and ordinary upscale. Hybrid RAW is not selected.
Earlier v2/v3 are retained negative evidence for the vendor-key and wrong
metadata-type assumptions; neither reached APS processing initialization.

Native references give a more specific AI-HD lead: `aiHd_sdsr_enable` is
consumed by `android::hybridRawProcessV2` and
`android::hybridRawProcessStageOneRawAlign` in `libAlgoInterface.so`.
The former then calls `hyrbidrawGetSwitchSDToGANInfo`. The core library also
uses the flag in maker-note construction. This supports investigating the
Hybrid RAW capture path, rather than treating ordinary `aps_algo_ai_sr` or
echoed AI-HD extension objects as proof of stock superzoom inference.
`aihd-native-xrefs-v1.txt` preserves the private reference evidence.

The genuine decision JSON gates telephoto Hybrid RAW on main-menu context,
pipeline 2, and zoom above approximately 10 through 120, alongside mode and
scene conditions. We have supplied the corresponding inspected context but
have not proved the runtime predicate values. `APS_DECISION_TRACE=1` is an
opt-in decision-only diagnostic: it enables native decision logging in the
private worker without enabling algorithm override properties. V6 shows the
tree loading, but the later live constructor resets its debug mode to zero
when `g_PropEnableFlag` is false. It does not yet provide a complete runtime
predicate trace. Next inspect that gate and the actual decision inputs;
do not force a Hybrid RAW node to consume the existing Turbo HDR burst.

Crop/upscale inspection also refines the earlier warning: missing telephoto
upscale parameters come from APS JSON configuration lookup, so they are not
yet proven to be missing HAL static metadata. Current upscale receives an
already full-sized 4096x3072 buffer and explicitly skips with crop stage 1.
The stock output/crop contract still needs verification.

Final jar checksum
`artifact-045`.
Worker loader checksum
`artifact-046`.
Native/Java builds pass (the existing Closeable warning remains), as do
shell syntax and whitespace checks. `process-main-context-regression-v1`
completes the full main-camera HDR replay with clean ODNN/CDSP cleanup and
output checksum `artifact-036`,
identical to both previous working main-camera outputs. This verifies no
pixel regression for that capture, not stock quality parity.

Phone boot ID remains `run-008`, provider PID
1412, taint 4608, all three remoteprocs running, camera tmpfs 3.2 GB free.
The camera application and processing workers have exited. Desktop shell
and keyboard remain running. No production service, kernel or UI changed.
All evidence remains private/ignored; nothing was staged or published.

Private checkpoint `aps-stock-context-v1.tar` (48 MB), checksum
`artifact-047`,
is verified on persistent phone storage `out/op13-lab-archive/cdsp-probe-20261016/`
and local ignored `out/aps-sdk/`. Restore `data/local` members beneath
`/run/cam-hal`; its nested `stock-context-evidence-v1.tar` stores the source,
logs and disassembly evidence. It includes decision v1-v7, the fresh main
HDR regression output/trace, and the tested jar and worker loader.

Debug-gate follow-up addresses for these exact extracted libraries:
`libAlgoProcess.so` defines `g_PropEnableFlag` at 0x635c38;
`libAlgoInterface.so` imports it via GOT 0x23ce2f8. Its decision constructor
at 0x1e3ddd8 reads `persist.vendor.camera.debugPreviewDecisionMode` only
when that flag is enabled, otherwise resets the debug mode. `insertInitParam`
at 0x1e42980 prints its map only at debug mode 1. Keep
`persist.vendor.camera.isNeedDebugParam` and `debugParam.*` unset: those
override decisions and would not establish the stock path. The untraced
flag setter, actual main-menu predicate, and Hybrid RAW prerequisites are
the next investigation, before changing collector capture-plan validation.

### Hybrid RAW decision and seven-frame capture (October 16)

The missing decision input is now identified. On this exact firmware,
`ApsPreviewDecisionTree::handlerPreviewMetaArrived` reads `zoom_ratio_target`
when `mIsUseAheadZoomRatio` is enabled and replaces its measured zoom with
that value. Our saved-preview replay supplied `zoom_ratio=120` but omitted
the target, so the tree actually evaluated zoom zero. The SDK declares the
target key in `ParameterKeys.KEY_ZOOM_RATIO_TARGET`. For stationary saved
rear-SAT previews the probe now supplies the measured zoom as its target;
live integration must supply the actual requested target during transitions.

The logging obstacle was separate: core `initPropertyInfo()` treats a
nonzero `security_getenforce()` result (including -1 when SELinux is absent)
as disabling debug properties. An opt-in, hash-pinned decision-only hook
sets the exported four-byte logging selector after initialization. It does
not change SELinux, the property gate, or algorithm override properties.
`scope-decision-stock120-v8` proves measured zoom 120 became tree zoom zero.
V9, with the target supplied, selects Hybrid RAW. V10 repeats the result
without the logging hook: all twelve saved previews select feature 63,
scene 39, seven RAW10 frames, precollection six, bracket 25, meta index one,
sensor mask `0,0,1,0`, and
`aps_algo_hybridraw,aps_algo_mask_refine,aps_algo_upscale`.

The collector now accepts this specific telephoto plan and validates its
saved decision context. SDK `Camera2Impl.updateEVListValue` omits
`totalRequestNum` and `burst.capture` from feature-63 preparation requests;
the collector follows that behavior. Both initial capture attempts still
returned a rejected preparation preview buffer, with valid final metadata
and shutter. The third bounded diagnostic records that rejection explicitly
and excludes those preview pixels. All seven subsequent RAW buffers must
still pass the normal buffer, fence, metadata and shutter checks.

`scope-sdk-hybrid120-v3` completes with seven 4096x3072 RAW10 frames from
the telephoto lens, measured zoom 120. Its timestamps show six exposures
before the preparation exposure and one matching that exposure, including
exposure time and sensitivity. All seven precede client submission because
preparation completion arrives later; consequently the original manifest
honestly reports `precollect_requested=6`, `precollect_observed=7` and
`prepare_preview_buffer_rejected=1`. Replay validates that exact relationship
instead of rewriting timestamps or treating rejected preview pixels as valid.
This establishes a captured Hybrid RAW input sequence, not stock image
quality or successful AI inference. Processing validation is ongoing.

Private negative replay `scope-process-hybrid120-v1` stopped before APS
initialization on the older four/five-frame import restriction. The importer
now additionally permits the inspected version-5 seven-frame, single-stream,
six-precollection case; full plan and exposure validation remains in
`ApsRawCapture`. Its precollection diagnostic also prints the actual request
count rather than a hardcoded four.

### Hybrid RAW rendering restored; AI-HD encoder mapping remains incomplete

`scope-process-hybrid120-v2` accepts the genuine seven-frame input and runs
both Hybrid RAW stages, but returns constant-zero luma. V3 repeats this with
stock intermediate-dump selection (the firmware declines these Hybrid RAW
dumps). The decisive error is `Metadata device version mismatch` from
`validate_resource_memory_layout_metadata`, followed by `EGL_BAD_ALLOC` and
incomplete framebuffers. The allocator and worker use identical extracted
graphics libraries; this was not a mixed firmware-file version.

`aps-runtime-probe --gpu-layout` establishes the actual discrepancy:
without DRM visibility the stock layout helper reports family 7, chip
`0x0070d500`, revision `0xd500000a`; with real DRM visibility it reports the
same family/chip and revision `0xd5000014`. These reproduce the mismatched
buffer UUIDs exactly. `libadreno_utils.so` maps raw GPU ID `0x44050000` to
the former revision and the real DRM ID `0x44050001` to the latter.

The bounded `aps-gpu-allocator-lab.sh` runs the genuine allocator with DRM
access under the alternate vendor-Binder name
`android.hardware.graphics.allocator.IAllocator/omarchy_drm_probe`.
`APS_GPU_ALLOCATOR=1` routes only the diagnostic worker's allocator lookups
to it. Its new `aps-vendor-shim.c` otherwise retains the existing camera
compatibility behavior. Neither the original allocator nor camera provider
is restarted. The auxiliary allocator expires after 120 seconds; its timeout
exit is intentional. GPU identities and metadata are not rewritten, and
EGL validation is not bypassed.

With this allocator, `scope-process-hybrid120-v4` exits zero, returns real
4096x3072 NV21 pixels with luma range 1..187, and completes ODNN/CDSP cleanup.
checksum `artifact-048`.
Private visual inspection shows an enlarged portion of the oscilloscope
panel with substantial detail. This is genuine stock Hybrid RAW processing,
still without a stock-camera reference comparison or production integration.

`scope-process-hybrid120-aihd-v1` now actually consumes the AI-HD flag:
`isOpenSD` changes from zero to one, the high-zoom GAN/detail models run,
and the VAE encoder attempts to load. Its 236,978,176-byte ADD_PAGES mapping
fails with ENOMEM, followed by QNN context initialization failure and
`encoder init error`. APS nevertheless returns visibly softer fallback
pixels and exits zero. Their checksum
`artifact-049`;
these are explicitly **not a successful AI-HD result**. The runner now
rejects these model initialization errors even when an image arrives, and
also rejects the observed EGL import/framebuffer errors.

The native `fastrpc-create SHELL --heap BYTES` diagnostic now accepts a
bounded page-aligned size up to 512 MiB. `aihd-heap-size-v1` maps and unmaps
the exact failed 236,978,176-byte size twice in a fresh unsigned process.
Therefore a blanket size limit is not established; mapping pressure during
the full model workload needs investigation. An attempted ioctl interposer
did not observe the DSP mapping calls and is removed from the final shim.
Its first run aborted before processing; the diagnostic with abort-location
logging did not reproduce that abort. A separate intermediate build exposed
a host-header `__isoc23_strtol` dependency and was also discarded. No core
dump was created. The private experimental source/logs are retained as
negative evidence; there is no validated mapping-pressure trace yet.

`process-main-hybrid-regression-v1` completes using the default allocator
and updated replay/shim code. Output remains byte-identical to the previous
main-camera HDR reference, checksum
`artifact-036`.
The phone retains the same boot ID, original allocator PID 1404, provider
PID 1412, taint 4608 and all three remoteprocs running. No camera UI or
production service configuration changed.

Capture checkpoint `aps-hybrid-capture-v1.tar`, checksum
`artifact-050`,
is verified in persistent phone storage and local ignored `out/aps-sdk/`.
It preserves decision v8-v10 and all three Hybrid RAW capture attempts;
restore its `data/local` members beneath `/run/cam-hal`.

Reproduction for the working Hybrid RAW diagnostic: stage the current jar,
worker libraries and vendor shim, then run `aps-gpu-allocator-lab.sh` on the
phone in one session. After its alternate-registration line appears, run
the existing SDK runner within its 120-second lifetime:

```sh
APS_GPU_ALLOCATOR=1 APS_CAPTURE_CORE=0 APS_CDSP=1 APS_DEBUG=1 \
APS_CL_TRACE=1 APS_CL_SYNC_IMPORT=1 APS_STOCK_DRM=1 OMARCHY_LOG_PRIORITY=3 \
bash aps-sdk-probe-lab.sh --process-raw \
  /data/local/omarchy-aps/main0-tags \
  /data/local/omarchy-aps/scope-sdk-hybrid120-v3 \
  /data/local/omarchy-aps/NEW_HYBRID_OUTPUT
```

Adding `APS_AIHD_SDSR=1` reproduces the incomplete AI-HD path, which the
updated runner must reject on the observed encoder initialization failure.
The new failure guards match the recorded EGL and AI-HD negatives and do
not reject the successful Hybrid RAW baseline (`hybrid-failure-guard-check-v1`).
Final rebuilt vendor shim checksum
`artifact-051`,
and jar checksum
`artifact-052`.
Both are byte-identical to the binaries used for the successful Hybrid RAW
and main-HDR regression runs. Builds, shell syntax and whitespace checks pass;
Java retains the Closeable-analysis warnings. No changes were staged or
committed, and no private images were published.

Processing checkpoint `aps-hybrid-processing-v1.tar`, checksum
`artifact-053`,
is verified on persistent phone storage and local ignored `out/aps-sdk/`.
It contains successful/negative processing outputs, the tested jar/worker/
vendor shim/collector, the sized heap probe, and nested source/log evidence.
Restore `data/local` members beneath `/run/cam-hal` and `root/op13-dev`
members beneath `/`. The auxiliary allocator has exited. Final health
retains the original boot/provider/allocator, all remoteprocs running and
2.9 GiB free camera tmpfs. Remaining work starts with workload-dependent
DSP mapping pressure during VAE loading, then stock-reference comparison
and integration into the live native camera; full feature parity is unfinished.


### AI-HD encoder, UNet and decoder execute after orphan cleanup (October 16)

The early map-observer aborts were an independent launcher defect:
`enter-android.c` preserved only the first 16 defined `ENTER_KEEP` variables.
Adding diagnostic settings silently dropped `APS_DRM_FIX_WAIT`, and even
some earlier working runs dropped `APS_DRM_DEFER_INIT` and `ADSP_LIBRARY_PATH`.
The launcher now dynamically preserves every explicitly named defined variable,
checks allocations/restoration, and frees its copies. A 24-variable regression
also checks missing optional names, duplicate names and exclusion of unlisted
variables. Installed launcher checksum
`artifact-054`;
its previous binary is retained in the persistent phone checkpoint directory.
No capability, UID/GID or library-selection policy changed.

`APS_RPC_MAP_TRACE=1` installs a pass-through observer at the ioctl import
of the exact stock `libcdsprpc.so` (SHA256
`42803bd98d40687050098a58558266c4b41af6405eb5010939b74423bf43d14e`).
The runner restricts this to CDSP RAW processing and checks the hash before
using GOT offset 0x74518. It records mapping metadata/backing-buffer sizes,
not buffer contents, and preserves requests, results and errno. The GSL
adapter additionally reports the invariant location before its existing abort.
AI-HD map v3/v4/v5 now reproduced the encoder ENOMEM with the full environment;
the runner correctly rejected their fallback output. Explicit tracked mappings
alone peaked near 608 MiB, so they did not explain total address-space usage.

Read-only, exact-layout diagnostics (`build-snapshots.sh`) established that
bank 2 had about 2 GiB of persistent IOVA allocations while no client was open.
The replay peaked at 2,753,597,440 reserved bytes; its largest 256-MiB-aligned
free span was only 64 MiB. IOVA caches are included in these reservations.
The FastRPC context inventory found **24 completed interrupted calls with no
open users**, each retaining its caller reference. This creates a cycle:
context holds user, user destructor would release pending context, destructor
never runs. These were leftovers from earlier interrupted runs, not model-size
limits or a shortage established by the explicit mapping trace.

`aps-fastrpc-reap` is a narrowly guarded, one-shot diagnostic recovery for this
exact loaded driver. Its default dry run checked all 24 calls were completed,
interrupted, singly referenced, and no clients were open. With `apply=1` it
pinned them, flushed their completion work, removed their abandoned pending
entries, and used their existing driver release callback to drop the caller
and diagnostic references. It does not patch code or unmap live buffers.
The actual run reclaimed roughly 2 GiB: contexts became zero, IOVA reservations
fell to 2,015,232 bytes, all remoteprocs remained running and taint stayed 4608.
The recovery module was unloaded. Do not use it on another driver/layout.

**`scope-process-hybrid120-aihd-map-v6` exits zero with real stock AI-HD.**
The exact previously failing 236,978,176-byte encoder allocation succeeds.
VAE encoder executes (~167 ms), UNet executes (~131 ms), VAE decoder executes
(~375 ms), and stock multi-blending/post-SR completes. AI SR reports ~2,097 ms;
Hybrid RAW processing reports ~2,869 ms. The returned 4096x3072 NV21 image has
luma 5..220 and checksum
`artifact-055`.
Private visual inspection shows the enlarged oscilloscope panel/button edge.
This demonstrates numerical stock AI-HD processing, **not yet stock-reference
image-quality parity**. Output remains marked unvalidated for that comparison.
After clean teardown there are zero open users/contexts and 958,464 bytes of
IOVA reservations; no new orphan was created by this normal run.

`kernel/fastrpc/0006-release-interrupted-contexts.patch` implements the lasting
fix at last close: detach pending calls and drop their caller references before
dropping the file's user reference. Any outstanding DSP response keeps its
separate context reference and therefore its DMA buffers. The patched driver
builds against `out/linux-op13-stockcam` (which includes the signal UAPI);
**runtime validation of the permanent patch is still pending** at this
checkpoint. The running driver is still signal-driver-v1; read-only snapshot
modules remain loaded. Next: install/test the close fix through a controlled
CDSP-only offline driver selection, then repeat AI-HD and interruption tests.
No files have been staged or committed, and all images remain ignored/private.


### Last-close fix validated; AI-HD and HDR regression checkpoint

The permanent fix is now running as `omarchy,fastrpc-cdsp-release`. With zero
open users/contexts, the old read-only probes were unloaded, CDSP alone was
stopped, `cdsp-release-select` changed its offline/unpopulated FastRPC node,
and CDSP restarted with the fixed driver. No live channel unbind or force
unload was used. ADSP/modem and the original allocator/provider stayed live.
No partition was flashed. Boot remains `run-008`.

`build-release-fix.sh` reproduces this driver and selector from hash-pinned
signal-driver-v1 source plus patch 0006. Its rebuilt modules are byte-identical
to those installed: driver SHA256
`ee4084c29155be4a571032195f82756599d42e15b1f678367579efd0a68b12fb`,
selector checksum
`artifact-056`.
The patch also applies cleanly to, and has been applied in, the ignored
`out/linux-op13-stockcam` build tree for subsequent kernel builds. The resident
ADSP driver has not been replaced during this diagnostic boot.

`qnn-probe --interrupt` initializes the original QNN backend/device, waits one
second for the listener, then terminates itself with SIGTERM, deliberately
skipping userspace teardown. Its runner requires the exact termination marker
and status 143; this alone is not a cleanup pass. All three runs separately
checked the kernel inventory: **open_users=0, contexts=0** after each one.
A subsequent numerical add test passes three different sets of 64 exact outputs,
then cleans up. The native 236,978,176-byte map/unmap test also passes twice.

`scope-process-hybrid120-aihd-release-v1` completes without the RPC mapping
observer. Encoder, UNet, decoder and blending execute; AI SR takes ~1,534 ms.
4096x3072 NV21 checksum
`artifact-057`,
luma 5..219. This differs from the first successful AI-HD replay; deterministic
pixel output and stock-reference quality are not established. Post-run kernel
inventory is zero users/contexts, with ~1.7 MiB IOVA reservations (small allocator
caches included). `process-main-release-regression-v1` exits zero and preserves
the exact earlier main-HDR hash
`artifact-036`.

The AI-HD runner now also requires positive encoder, UNet, decoder, multi-blend
and AI-SR completion evidence. Recorded successful map-v6/release-v1 logs pass;
encoder-failure map-v5 and the non-AI Hybrid RAW baseline fail as intended.
This prevents a skipped AI stage from being mislabeled successful merely
because APS returned pixels. These checks do not assert stock image quality.

Current worker-loader checksum
`artifact-058`;
GSL diagnostic adapter checksum
`artifact-059`.
The vendor shim and Java jar remain the previously recorded 72fc3a35… and
c7b27a6e… builds. Source builds, shell syntax and whitespace checks pass.

First successful AI-HD checkpoint `aps-aihd-success-v1.tar`, checksum
`artifact-060`,
is verified both in ignored local `out/aps-sdk/` and persistent phone
`out/op13-lab-archive/cdsp-probe-20261016/`. It contains map-v6 pixels/metadata/trace
and the tested worker/GSL adapters; restore its members below `/run/cam-hal`.

Next integration work must preserve the tested semantics: measured/current
zoom and requested target zoom, real stock decisions, the Hybrid RAW six-frame
precollection plus prepared seventh frame, the real-DRM allocator layout, and
clean DSP/GPU ownership. The current native `cam-bridge` still captures HAL
JPEGs directly; simply lifting its zoom limit would not integrate stock APS
processing. Night and other modes and comparison against the stock app remain
separate required work. The camera UI has not been reopened or modified.


Final private checkpoint `aps-aihd-release-v1.tar`, checksum
`artifact-061`,
is verified locally under ignored `out/aps-sdk/` and in the persistent phone
checkpoint directory. It includes fixed-driver AI-HD/HDR results and CL traces,
worker/GSL/QNN binaries, release-driver modules, launcher backup/current copies,
and nested source/build/test evidence (`aihd-release-evidence-v1.tar`, checksum
`artifact-062`).
Restore `data/local` members beneath `/run/cam-hal` and `root/op13-dev` members
beneath `/`. The source archive captures this checkpoint before this final
archive-hash paragraph. Installed camera-package SHA256SUMS now records the
new launcher; its old manifest is backed up in the archive.

The auxiliary allocator has expired. Final health: unchanged boot, original
allocator/provider/offline-provider PIDs 1404/1412/1417, all three remoteprocs
running, taint 4608, zero CDSP users/contexts and ~2 MiB small IOVA reservations.
The two read-only snapshot modules remain loaded for further integration tests.
The camera UI remains closed; desktop and keyboard quickshell processes remain.
No staged changes, commits, public uploads or core dumps were created.

### Fresh photo jobs and main-SAT HDR (October 16)

`aps-photo-lab.sh` owns a locked, private job directory and auxiliary allocator,
collects fresh characteristics/preview, obtains a real rear-SAT decision, captures
its RAW plan, and processes the frames. Every stage logs separately; failed jobs
remain private evidence. It preserves the actual measured/requested zoom and
rejects unsupported plans. This is a transitional lab integration: preview and
RAW use separate sessions, and output is NV21 with stock quality unverified.
It is not connected to Omarchy Camera, and it does not yet cover orientation,
focus/flash, all lenses or all scene decisions.

`scope_live120_job_v1` and `scope_live120_job_v2` both completed fresh seven-frame
120× Hybrid RAW captures plus genuine AI-HD. The second uses the updated
main-SAT collector/Java worker and passes all positive AI-stage checks.
Output NV21 SHA256 respectively:
`artifact-063` and
`artifact-064`.
These are different fresh captures; these hashes are provenance, not a quality
or determinism comparison. Each job left zero CDSP users/contexts.

The fresh 1× decision selects main-SAT feature 48, five frames, four precollect
frames, master 1, APS physical 0 and Turbo HDR + mask refine + upscale. This
list differs from the earlier single-camera HDR/CFR replay. The plan parser now
recognizes that exact decision; Java preserves its algorithm list and SAT
context. Physical identity is checked against public camera 2 and its measured
6.06 mm focal length (telephoto remains public camera 4 → APS role 3).

`scope_live1_job_v1` rejected the previously unsupported list. v2 exposed a
HAL rejection of the preparation **preview buffer** with both metadata parts
complete. v3 accepted that bounded case and captured five valid RAWs but was
rejected by the Java manifest loader. v4 passes with both layers updated:
four RAW timestamps precede preparation; the fifth matches the preparation
metadata timestamp/exposure/ISO exactly. Failed preview pixels are never
imported. The five-frame exception applies only to the inspected main-SAT
feature-48 precollection path; other failed buffers still reject the capture.

`scope_live1_job_v4` completes in ~21.17 seconds: characteristics 0.03 s,
preview 3.91 s, decision 4.90 s, RAW 4.12 s, processing 8.07 s. Stock Turbo HDR
itself takes ~2.59 s. Output is 4096×3072 NV21, luma 6..255, checksum
`artifact-065`.
APS reports crop rectangle (12,12)-(4084,3060), rotation 0, role 0. This must
be handled according to the final output format; do not blindly apply another
app crop/sharpen pass to finished stock output. The private decoded image was
visually inspected, but no stock-reference quality comparison exists yet.

The tested collector checksum
`artifact-066`;
the tested Java jar (before JPEG work) is
`artifact-067`.
Both builds passed, with three pre-existing Java Closeable warnings.
`aps-fresh-photo-v1.tar` contains the fresh jobs, negative results and those
binaries. checksum
`artifact-068`
was verified in ignored local `out/aps-sdk/` and persistent phone
`out/op13-lab-archive/cdsp-probe-20261016/`. Restore its members under `/run/cam-hal`.
Phone boot and original provider/allocator services remain unchanged; the UI
remains closed. Current work is the genuine APS JPEG/EXIF callback and subsequent
native app integration, not a new software JPEG/sharpening substitute.

### Stock JPEG, EXIF and Ultra HDR output

The SDK's ordinary-photo default `output_format=0` selects the genuine APS
codec. `APS_JPEG_OUTPUT=1` opts the diagnostic into that path and requests
`jpeg_callback_hardware_buf=false`. The existing YUV path remains the default.
The stock offline camera JPEG encoder succeeds, APS rewrites EXIF, then its
Ultra HDR codec assembles the primary JPEG and gain-map JPEG. No Omarchy RGB
conversion, re-encoding, sharpening or second crop is applied.

The first JPEG test (`scope_main_jpeg_v1`) reached successful hardware encoding
but our callback check incorrectly expected mDataSize to equal byte-array size.
Inspection of stock APSClientCallback confirmed it fills mDataSize only for
HardwareBuffer output; the byte-array path leaves it zero. The corrected check
requires type 256, zero mDataSize, expected identity/dimensions, no APS errors,
and bounded JPEG header/frame/scan checks. It preserves the exact returned
array, including the stock gain-map entry's 16-byte zero padding. This is a
structure check, not a full decoder or stock-quality comparison.

`scope_main_jpeg_v2` and `scope_tele_jpeg_v1` replayed the saved main and 120×
RAWs successfully. The latter also passed positive encoder/UNet/decoder/blend
checks. Old captures lacked wall-clock time and produced EXIF dates in 1970;
their sensor boot-time timestamps cannot be substituted for wall-clock dates.
The collector now records `capture-time-ms` immediately before preparation.
The worker forwards it as stock `picture_date_time`, retaining old replay
compatibility without fabricating a missing timestamp.

`aps-photo-lab.sh` now accepts `--jpeg` and `--rotation=0/90/180/270` alongside
`--aihd`. Nonzero rotation requires JPEG. The collector requests it through
ANDROID_JPEG_ORIENTATION, and the worker checks that every saved request and
result agrees before forwarding orientation to APS. Rotation is tagged in the
main JPEG's EXIF; the gain map is rotated by stock. The test at 90° has a
4096×3072 primary with orientation 6 and a 1536×2048 gain map. A caller must
preserve this container intact, not flatten it to an SDR-only JPEG.

Fresh successful jobs:

- `scope_live1_jpeg_v1`: orientation 1 (0°), valid recorded capture date,
  5,182,912 bytes, checksum
  `artifact-069`.
- `scope_live1_jpeg_r90_v1`: orientation 6 (90°), 5,201,710 bytes, checksum
  `artifact-070`.
- `scope_live120_jpeg_r180_v1`: complete fresh seven-frame Hybrid RAW + AI-HD,
  orientation 3 (180°), 1,742,516 bytes, checksum
  `artifact-071`.

`inspect-aps-jpeg.py` checks selected EXIF, optional expected rotation/date,
MPF bounds and the HDR namespace, and decodes both MPF JPEGs with FFmpeg.
All three fresh outputs and the earlier telephoto replay pass. It writes only
private temporary extracted images and prints non-location metadata/hashes.
EXIF date checks currently use the lab's UTC clock. The original stock codec
reports model CPH2649; this is preserved, not replaced with invented metadata.
270° is accepted by the standard-angle validation but not yet exercised.
Full HDR rendering and image-quality parity remain unverified.

Latest tested Java jar checksum
`artifact-072`;
collector checksum
`artifact-073`.
Builds pass with the same three Java warnings; shell syntax and whitespace
checks pass. Every JPEG job/replay leaves zero CDSP users/contexts, and original
provider/allocator services remain live. The UI remains closed.

Private checkpoint `aps-stock-jpeg-v1.tar`, checksum
`artifact-074`,
contains JPEG jobs/replays, negative evidence and current binaries. The phone
copy is under `out/op13-lab-archive/cdsp-probe-20261016/`; the local copy is ignored
under `out/aps-sdk/`. Restore members beneath `/run/cam-hal`. The previous
fresh-capture checkpoint retains earlier inputs for replay-only outputs.

The app's `StillWriter::save` already writes JPEG byte arrays unchanged, suitable
for retaining this HDR container. Its QImage writer applies additional digital
crop/sharpening and must not be used for finished APS output. Integration still
needs exclusive preview/job handoff, cancellation, preview restoration and
production packaging. The current job remains slow (~21 s at 1×) because it
starts separate preview, decision, RAW and processing sessions. Persistent
session/worker integration is still required for stock-like capture latency.

### Native camera backend integration and cancellation

`StockCamera` now has an opt-in stock-APS capture route through `StockApsJob`.
Set `OMARCHY_CAMERA_APS_SUPERVISOR` to the absolute private supervisor path only
in a prepared root camera lab. Ordinary HAL JPEG behavior remains the default.
The installed QML plugin and production bridge have **not** been replaced;
tests compile the actual backend sources into a headless native Qt executable.
The camera window stays closed and no phone movement is needed.

The backward-compatible bridge extension advertises OCAM_CLOSE_ACK and responds
to a positive CLOSE cookie only after flush and HAL close succeed. Existing
CLOSE requests with cookie zero retain their old behavior. StockCamera clears
preview buffers, waits for this acknowledgement, disconnects the bridge socket,
launches APS, verifies the returned file size and SHA256, emits the unchanged
JPEG through `photoReady`, and reconnects/restores preview. A failed or timed-out
handoff does not start a competing HAL client. Closing cancels the job and
suppresses automatic preview restoration. Changing video mode cancels the job
and restores the requested preview mode.

The bridge also reads the real `com.oplus.custom.zoom.range` characteristic and
reports its photo range in previously unused CAMERA float fields. Only an
explicit stock-photo ZOOM request uses that range; video and legacy clients
keep the standard range. The opt-in backend exposes 0.6..120 for preview and
passes the chosen ratio into the fresh APS job. Current capture support still
rejects ultrawide (<1×), front, flash and tapped-focus settings; those semantics
have not yet been ported. Unsupported stock decisions also fail explicitly.
The temporary capture route retains private raw/debug evidence and needs space
management before ordinary daily use.

The phone's PID 1 is `init`, not systemd; systemctl reports offline. Therefore
`aps-photo-supervisor.py` creates one exclusive cgroup per job, moves only its
new child into it, and uses cgroup.kill for complete descendant cleanup. This
also reaches allocator/timeout helpers in their own process groups. Signals,
parent death and the 180-second job deadline cancel the group. Original camera
services are never migrated or killed. Core dumps are disabled. Only a result
JSON is sent to the caller; pixels/logs stay private. The helper is root-only,
uses fixed lab paths and strict unique job names, and removes empty cgroups.

Validation:

- A cgroup self-test kills two owned processes in distinct process groups and
  removes the empty group.
- `supervisor-cancel-v1` interrupts a real main-HDR job after processing begins:
  `app_photo_job-001`. It returns a cancellation error,
  removes the full group, and leaves zero CDSP users/contexts.
- `handoff-check-v1` runs preview → acknowledged release → fresh APS JPEG →
  preview on a private alternate bridge. Close acknowledgements take ~0.89 and
  ~0.67 seconds. `scope_handoff1_jpeg_v1` completes between those sessions.
- Native Qt `native-aps-check` v1 compiles the actual StockCamera/StockApsJob
  sources and captures 1× HDR, then receives eight resumed preview frames.
  Job `app_photo_job-002`; unchanged JPEG checksum
  `artifact-075`.
- Native v2 exposes range 0.6..120; the bridge's actual result metadata reports
  preview zoom 120 before capture and again after recovery. The native capture
  executes all positive AI-HD stages and receives eight resumed frames.
  Job `app_photo_job-003`; 1,754,087-byte JPEG checksum
  `artifact-076`.
- Native close/cancel test interrupts the job while the backend is capturing,
  gets exactly one cancellation result, stays closed until explicitly reopened,
  then receives eight fresh preview frames. Cancelled job
  `app_photo_job-004`. No capture cgroup remains.

Both native JPEGs pass full primary/gain-map decoding and EXIF orientation-6
checks. The test harness uses a fixed device orientation; this validates the
requested tag, not live accelerometer orientation. Private images were visually
inspected: at 120× a scope control numeral fills much of the frame. This does
not establish stock-reference image-quality parity or recovered ground truth.
StockCamera's normal heldRotation path is retained for the actual UI.

Latest private bridge checksum
`artifact-077`.
Private bridge `--session-only` mode does not replace the production provider's
status callback. Tests use `/omarchy/aps-handoff.sock` and `aps-handoff-v2.sock`,
with bounded runners; production `/omarchy/camera.sock` is untouched.
Native builds pass on the phone. Host syntax checks pass with the host GCC 16 /
Qt headers' pre-existing QChar SFINAE warning; treating that system-header
warning as an error initially failed the host-only syntax check. Shell syntax,
Python compilation and whitespace checks pass.

After native capture and cancellation, original allocator/provider/offline
provider PIDs remain 1404/1412/1417, all three remoteprocs run, taint remains
4608, and CDSP inventory is zero users/contexts. The camera UI remains closed.
The RAM lab now uses ~6.9/8 GiB; archive and verify before reclaiming old private
captures if more room is needed. Remaining work includes full QML/plugin build
and installation, persistent sessions for latency, unimplemented capture
settings/lenses/scenes, night and other modes, production boot packaging, and
stock-reference image-quality validation.

Private native checkpoint `aps-native-integration-v1.tar`, checksum
`artifact-078`,
is verified locally and on the phone. It contains successful and cancelled app
jobs, headless native test builds, both private bridge binaries, supervisor/job
helpers and nested source/test evidence (`aps-native-source-v1.tar`, checksum
`artifact-079`).
Restore `data/local` members beneath `/run/cam-hal`, `root/op13-dev` beneath `/`.
The private test bridges have been stopped; all original services remain live.
No staging, commits, public uploads or core dumps were created.

### Full QML module and local-time EXIF

The complete camera module now builds with the phone's existing private CMake
at `/var/tmp/pydeps/bin/cmake` (not initially on PATH), including GStreamer and
QML registration. It is staged only in private
`out/op13-lab-archive/cdsp-probe-20261016/native-camera-module-v1/` and the offscreen
QML test's import directory. Module checksum
`artifact-080`.
The installed normal camera plugin remains unchanged.

`qml-aps-check-v1` loads this complete module offscreen, creates the real
CameraSession, selects 120×, captures through APS, saves through the existing
asynchronous StillWriter, observes pending=0 and restored preview, then closes.
No visible camera window opens. Job
`app_photo_job-005` completes all AI-HD checks. The saved
private `photos/sample-001.jpg` is byte-identical to its APS output,
checksum `artifact-081`.
Device rotation 180 plus sensor orientation 90 tests requested 270° (EXIF 8).
Both primary and rotated gain-map JPEGs decode; all four requested orientations
have now been exercised across these tests. Live orientation sensing remains
the existing app path, not a test-harness feature.

The app test exposed a timezone mismatch. Qt used local time for file
names, but isolated Bionic defaulted to UTC for EXIF. The
supervisor now reads the host's named TZ or `/etc/localtime` zone, validates it
with ZoneInfo, and supplies `APS_JPEG_TZ`. The JPEG runner explicitly preserves
that value as TZ through enter-android. Standalone replays retain UTC unless
requested otherwise. The inspector accepts `--timezone` for date validation.

`scope_qml_jpeg_timezone_v1` replays the exact QML RAW inputs with the local
zone, passes AI-HD and full JPEG/gain-map decoding, and records a local
capture date consistent with the original epoch.
checksum `artifact-082`.
The difference from the original JPEG hash includes EXIF and is not a pixel
quality/determinism comparison. No timezone or desktop configuration is changed.

To make room for further captures, `prune-archived-fresh-v1.py` verified the
known SHA256 of aps-fresh-photo-v1.tar and compared every selected live file's
size/hash against its archive member before any deletion. It removed only
1,048 duplicate files (624,006,249 bytes) belonging to scope_live1_job_v1..v4
and scope_live120_job_v1..v2. Both private archive copies remain intact; restore
those inputs from the archive before replaying the old paths. Current native
and QML job inputs remain live. RAM lab usage is ~6.4/8 GiB after reclamation.

### Five-frame telephoto HDR at 3×

The first fresh 3× job (`scope_live3_jpeg_v1`) failed before decision because
APS_JPEG_TZ had inadvertently been inherited by the non-JPEG decision stage,
whose runner correctly rejected it. The photo orchestrator now retains the
requested timezone locally and exports it only to processing. The replay-only
local-time test had not exercised that orchestration boundary.

`scope_live3_jpeg_v2` then obtained a genuine five-frame telephoto Turbo HDR
plan: feature 48, bracket 25, four precollect frames, master 2, sensor mask
0,0,1,0, Turbo HDR + mask refine + upscale, scene 34. It rejected the preparation
preview buffer while returning both metadata parts, exactly the bounded
preparation case already observed on main-SAT 48 and telephoto 63.

The collector now inspects that specific telephoto feature-48 preparation
case. The Java worker accepts the five-frame sequence only with the saved SAT
zoom target/current zoom matching, mode 2, the correct physical camera/lens,
four timestamps before preparation, and the fifth matching the prepared
exposure's timestamp/exposure/ISO. Failed preview pixels are never imported.
The plan parser now also binds telephoto-48 target zoom to its paired decision
request. No unsupported night or arbitrary HDR plan is accepted.

`scope_live3_jpeg_v3` passes fresh capture and stock JPEG processing. All five
RAWs report zoom 3, public physical camera 4, APS role 3 and focal length
13.85 mm. Its 4,411,555-byte JPEG, checksum
`artifact-083`,
passes primary/gain-map decoding, requested 90° orientation and local-time EXIF
validation. CDSP users/contexts return to zero. This extends the inspected
common-mode subset; broader lighting/scene selection still needs testing.

The subsequent full QML 30× regression (`qml-aps-check-v2`) also passes using
the updated telephoto-capable Java/collector and native supervisor's automatic
local timezone. Job `app_photo_job-006` selects the
real seven-frame feature-63 Hybrid RAW plan, with AI-HD disabled at this ratio.
The UI-facing state returns to preview with pending=0 and the private photo
writer completes. This tests the middle-zoom path rather than forcing the
120× AI model at every ratio. Current Java jar checksum
`artifact-084`;
collector checksum
`artifact-085`.
The earlier a64528cf… / 0c1c465b… pair remains preserved in the JPEG checkpoint.


### Full QML recovery validation at 3×

The 30× QML JPEG is byte-identical to APS output, checksum
`artifact-086`.
Both primary/gain-map JPEGs decode; local EXIF date and 270° orientation pass.
The processing log contains zero AI-HD encoder execution markers, as expected
for the selected middle-zoom plan.

The strengthened private `qml-aps-check-v3` harness waits for eight actual
CameraSession frameReady signals after photoSaved, preview state and pending=0.
Its first run hit the previous private bridge's 300-second lifetime limit.
Stock HDR itself succeeded (`app_photo_job-007`),
and the photo writer still saved `sample-002.jpg` despite the preview
restart error. This was a bounded test-service expiry, not an APS failure.

With a fresh bounded bridge, `app_photo_job-008`
passes complete 3× capture, save and eight real resumed preview frames. The
4,412,296-byte saved JPEG is identical to APS output, checksum
`artifact-087`.
The job takes about 23 seconds, demonstrating the remaining separate-session
latency cost. Both cases return CDSP open users and contexts to zero. Original
allocator/provider/offline-provider PIDs remain 1404/1412/1417. Camera UI stays
closed and normal installed plugin/bridge are unchanged.


Private checkpoint `aps-qml-integration-v1.tar` (687,144,960 bytes), checksum
`artifact-088`,
is verified on both phone and host. It preserves QML tests at 120×, 30× and 3×,
including the expired-bridge case, timezone replay, telephoto HDR attempts,
full private native-module build, latest tested jar/collector and job helpers.
Nested source/test checkpoint `aps-qml-source-v1.tar` has checksum
`artifact-089`.
Restore `data/local` members beneath `/run/cam-hal`, `root/op13-dev` beneath `/`.
No images or dumps have been staged, committed, or published.


### Genuine night-mode session, RAW16 DOL and stock JPEG

The extracted `camera_unit_config` gives night_mode operation mode 0x8019 and
sat_night_case with logical preview, RAW16, RAW10, physical capture YUV and
RAW16 DOL. The SDK NightMode/BaseMode implementations confirm those formats
and that physical capture surfaces remain configured during preview. A
preview-only 0x8019 attempt (`scope_night_preview_v1`) caused the vendor
provider to exit during configure. Logs end with tombstoned unavailable;
without a core/backtrace the exact crashing instruction is unknown. There
was no OOM evidence, no kernel restart and no retained CDSP contexts. The
existing camera supervisor restarted its namespace automatically. PIDs
1404/1412/1417 are therefore historical, not current. Preserved failure logs
are in private night-preview-v1/provider-failure and the host failure archive.

The corrected `--stock-night-preview` diagnostic configures the seven capture
surfaces but submits only preview requests. `scope_night_preview_v2` captures
eight matched 640×480 frames at actual zoom 1 after 30 warmups without provider
failure. `session-mode`, `session.metadata`, `request.metadata`, and
`configured-streams.txt` preserve the exact setup. It is not a complete stock
application session or a claim of long-exposure night quality.

`scope_night_decision_v3` initializes APS in night/operation_mode=32793 from
that capture. The worker requires matching saved NUL-terminated night_mode
vendor metadata in both session and preview request. The genuine decision
selects feature 50, bracket 25, five frames, four precollect, RAW16, master 1,
mask 0,1,0,0, scene 34, sensor mode 3, and Turbo HDR + CFR + mask refine +
upscale. It names ALGO_TURBO_HDR_DAYTIME_2DOL and reports night exposure time
zero: the current lit scene does not select a long-exposure supernight plan.

`--stock-sdk-night-plan` is restricted to that inspected 1× plan. Its collector
configures RAW16 primary and RAW16 short-exposure surfaces alongside RAW10,
preview and physical YUV. `scope_night_raw_v1` captures five matched pairs,
4096×3072, public physical camera 2 / APS role 0, focal length 6.06 mm. The
preparation preview buffer is rejected; no rejected pixels are imported.
Strict replay verifies four timestamps before preparation and a fifth matching
its timestamp/exposure/ISO, per-frame night mode, EV/request indices, zoom/lens,
and identical request/result metadata for each long/short pair. Other night
plans remain rejected. RAW16 bypasses the RAW10-only offline BPC/unpack path,
following the SDK's FlowUtil condition.

`scope_night_processed_v1` initializes and processes in night mode, preserving
its recorded capture time. Stock RawNightHDR_RGB_Run returns 0; hardware JPEG
and HDR gain-map encoding complete, followed by clean ODNN shutdown and CDSP
release. The 4,294,592-byte output checksum
`artifact-090`.
Primary 4096×3072 and gain map 2048×1536 fully decode; EXIF orientation 1 and
local capture date [local time] match the request. Visual inspection
shows the real shelf scene without obvious buffer corruption, but is not a
stock-reference quality comparison. The normal native photo path still uses
common mode; night is not exposed as a working user-facing mode yet.


### AI-HD region-blending validation correction

The first fresh 120× QML regression after night work
(`app_photo_job-009`, qml-aps-v4) captured the correct
seven RAW10 frames and executed encoder, UNet, decoder and postSr. The job was
rejected because the old validator required `multiBlending done` unconditionally.
Unlike the earlier oscilloscope capture (38 detected text regions), this
capture reported zero faces, pedestrians, QR codes and text regions.

The exact stock libOPAlgoCamHybridRaw.so SHA256 is
`38432158ef22cc24ba0eb9129a39664a6f31a71345f995d9f99b8c70f92c16f8`.
Disassembly of CVBlendProcess::processSD at 0x52c598..0x52c5d0 compares the
four printed counts; when all are nonpositive, it copies SD pixels and returns
success via 0x52cd24 instead of calling multiBlending. This explains the absent
marker and is not a model initialization fallback. Detailed disassembly and
both real logs are private evidence, not repository source.

The runner now pins that binary hash and requires ordered encoder, UNet,
decoder, Blender/SD entry, four nonnegative region counts, postSr execution,
and AI SR completion. Nonzero counts still require region blending start and
done. All-zero counts accept the stock SD-copy branch. Existing model failure,
GPU synchronization/import and cleanup checks remain. Two real positive logs
pass; removing any model/final completion marker fails, removing blending-done
from a nonzero-region case fails, and changing zero counts to nonzero without
blending completion fails (12 negative cases total). This corrects a false
rejection rather than changing stock image processing.

Current Java checksum
`artifact-091`;
collector checksum
`artifact-092`.
Both builds pass; Java reports four existing resource-analysis warnings in
ApsRawCapture. Neither the native plugin nor production bridge was replaced.


The fresh QML 120× regression with corrected validation passes:
`app_photo_job-010` / qml-aps-v5. It executes the stock
zero-region SD-copy branch, saves the exact APS JPEG through StillWriter and
receives eight resumed preview frames. The 1,527,545-byte output checksum
`artifact-093`.
The job takes about 22 seconds. Full primary/gain-map decoding, requested 270°
orientation and local-time EXIF pass. CDSP returns to zero users/contexts.


Private night checkpoint `aps-night-integration-v1.tar` is 589,219,840 bytes,
checksum `artifact-094`,
verified on both host and phone.
It includes both night preview attempts and preserved provider-failure logs,
fresh night metadata/decisions, five RAW16 DOL pairs and processed JPEG,
120× false rejection and corrected full-QML regression, tested jar/collector,
and current private helpers. Nested source/evidence archive
`aps-night-source-v1.tar` has checksum
`artifact-095`.
Restore paths follow the preceding checkpoints. The private test bridge is
stopped; CDSP users/contexts are zero and no APS capture cgroups remain.
The recovered default allocator/provider/bridge are PIDs 18579/18584/18589;
these are a new namespace following the earlier night-preview-only failure.

Next useful steps: add genuine night planning to the supervised fresh-photo
orchestrator (currently common-only), validate additional real low-light
plans, preserve tapped focus/flash and other lenses, and reduce the roughly
22-second capture path by keeping appropriate sessions alive. Night UI should
not promise unsupported plans. Full parity still needs stock-reference tests,
other stock modes/features and reproducible production runtime packaging.

### Fresh night orchestration and lights-off Turbo Fusion night

The private supervisor now accepts `--mode common|night`; the fresh-photo
helper accepts `--night`. Night currently requires rear logical 1×, obtains
its own night preview/decision, and forwards the genuine plan to the collector.
Native app integration still uses common mode: no Night UI has been enabled.
Private phone helpers are `photo-job-v2` (five-frame night) and `photo-job-v3`
(both observed night plans) under the existing checkpoint root.

The first supervised night attempt, `app_photo_job-011`,
exposed an overly strict inactive-sensor check. Stock retained sensor modes
`3,-1,2,2,-1,-1,-1,-1` following previous zoom sessions. The collector and Java
validator now preserve the genuine bounded eight-element list and verify the
selected main mode, actual lens and per-frame request list. They do not replace
the decision with the earlier all-inactive list. The repeat
`app_photo_job-012` completes five RAW16 DOL pairs and
stock HDR/JPEG processing. Its JPEG is 7,702,789 bytes, checksum
`artifact-096`.
Full primary/gain-map decoding, 90° orientation and local capture date pass.
Visual inspection shows severe shadow chroma noise: successful execution is
not acceptable-quality proof. Preview was 16.66 ms / ISO 495; precollected RAW
was 8.33 ms / ISO 1014, approximately the same exposure product. This evidence
does not establish that the user's lighting change caused the noise.

After the user turned the remaining lights off,
`app_photo_job-013` obtained a genuinely different plan:
ALGO_TURBO_HDR_NIGHT, feature 48, bracket 28, eight frames, zero precollect,
meta index 7, main sensor mode 0, RAW16, trigger_night_se=1, Turbo HDR + mask
refine + upscale. `night_total_exptime` remains zero, but the separate
`turbo_fusion_night_total_exptime` is 1960 ms. The helper initially rejected
this unsupported plan before RAW submission; no decision was fabricated.

The collector now supports this inspected eight-frame branch, retaining the
full configured night graph (including the unused RAW16 DOL surface) while
requesting only the primary RAW stream. `scope_night_dark_raw_v1` contains
eight new 4096×3072 RAW16 exposures after preparation and submission, no
precollected frames, no rejected preparation preview, public physical ID 2,
6.06 mm lens. Exposures are 174.99 ms, with genuine EV-related ISO brackets.
The Java replay validates this distinct sequence, the exact plan and requests,
timestamps, lens/zoom, sensor modes and RAW pixel round trip. Other night
plans remain rejected; the observed burst duration is bounded at five seconds.

`scope_night_dark_processed_v1` failed a remaining old manifest guard before
APS initialization. The guard was corrected specifically for eight-frame
night with zero precollection; the old four/five/seven-frame restrictions
remain. `scope_night_dark_processed_v2` passes. Stock Turbo Fusion Super Night
reports eight inputs, AlgProcessMode=5, RGBAIModel=3822, and
RawNightHDR_RGB_Run return 0, followed by JPEG/gain-map output and clean ODNN
and CDSP release. JPEG 2,980,638 bytes has checksum
`artifact-097`.
Primary and gain map fully decode; requested 270° and local date pass.
The image lacks the earlier severe chroma noise but fine detail is soft;
different lighting prevents a controlled quality comparison.

Fresh end-to-end `photo-job-v3` regression
`app_photo_job-014` independently selects the same
eight-frame branch, now reporting 1781 ms. It captures eight 189.99 ms RAWs,
executes the same stock night processor, and saves a 3,230,520-byte JPEG,
checksum `artifact-098`.
Both JPEG images decode; requested 0° and local date [local time] pass. Total job
time is 31.7 seconds (preview 5.3, decision 6.0, RAW 7.9, process 12.3).
CDSP returns to zero users/contexts. AF reports continuous-picture/passive
focused, but focus distance stays 0.06863 diopters throughout preview and RAW.
Check focus preservation/targeting before attributing the soft shelf detail
to the denoiser. No focus override was introduced during these tests.

Current tested collector checksum
`artifact-099`;
Java checksum
`artifact-100`.
C++ and Java builds pass (six Java resource-analysis warnings); helper shell
and Python syntax checks pass. Production plugin/bridge remain unchanged.
The user has been told the dark-scene samples are sufficient and the lights
can be restored. Keep the phone propped and camera UI closed.

This session reclaimed 663,485,017 bytes of old live QML diagnostics only
after archive SHA and every candidate's size/content matched the retained
`aps-qml-integration-v1.tar`. Both durable copies remain. Captures/dumps remain
private and ignored; nothing has been staged, committed, or published.

Next work: preserve/target focus across the separate capture sessions, diagnose
the noisy five-frame night-HDR result, integrate the validated night plans into
the opt-in native backend/UI, then reduce latency with persistent sessions.
Stock-reference quality tests, other lenses/modes, and production packaging
remain required for full parity.

Private durable checkpoint `aps-night-integration-v2.tar` is 797,521,920 bytes,
checksum `artifact-101`,
verified on host and phone. It contains all four fresh supervised jobs above,
the dark RAW burst and both processing attempts, tested private binaries and
helpers, and nested `aps-night-source-v2.tar` (checksum
`artifact-102`).
Restore `data/local` members under `/run/cam-hal`, `root/op13-dev` under `/`.
Additional private `night-plan-negative-v1.tar`, checksum
`artifact-103`,
is verified in both locations. Six mutated copies (wrong count, precollection,
active sensor mode, excessive duration, metadata index and out-of-range EV)
are rejected before output-directory creation or camera access. Original
decisions and image data were untouched.

The user restored the lights after testing; no further lighting change is
currently needed. Default services remain PIDs 18579/18584/18589, CDSP has
zero users/contexts and no APS capture cgroups remain. The lab tmpfs has only
573 MiB free: reclaim archive-verified duplicate captures before further large
bursts. Retain the latest five-frame and eight-frame inputs for quality/focus
diagnosis, or restore them from the verified private archive as needed.

### Verified autofocus and native tapped-focus capture

The next session revalidated the unchanged default services and idle CDSP,
then reclaimed 434,726,477 bytes of old live night diagnostics/failed AI-HD
attempts after checking every candidate against the independently verified
`aps-night-integration-v1.tar`. The newer dim/dark quality inputs remain live.
The user left the lights on; the camera UI remained closed throughout.

`APS_FOCUS_POINT=X,Y` adds an explicit 1× main-camera autofocus request to the
private collector. Coordinates must be finite normalized values. The collector
checks AUTO AF and AF/AE-region support, derives an eighth-frame metering box
from the advertised active array (including offsets), and sets both regions.
It submits one AF START at frame 15 and returns to IDLE at frame 16. A bounded
61-frame warmup must finish with FOCUSED_LOCKED before capture preparation.
It preserves `focus-request.tsv` and the genuine `focus-result.metadata`;
failure to lock aborts the job. No manual lens distance is fabricated.

`scope_focus_preview_v1` locks at 1.01081 diopters for center focus, compared
with the previous dark test's passive-focused 0.06863 diopters. This is useful
focus evidence, not a controlled stock-quality comparison. Preview and RAW
sessions each reacquire the same point; they need not choose identical lens
distances. Persistent sessions remain preferable to this transitional design.

The supervisor accepts paired `--focus-x/--focus-y` values; the helper passes
them to both preview and RAW collection and requires matching saved regions.
Java replay recomputes the region from the logical active array, checks each
saved RAW's requested AF/AE regions, AUTO/IDLE controls, FOCUSED_LOCKED result,
and stable finite lens distance within 0.01 diopters of its own session's
locked result. Original no-focus diagnostics retain their previous validation.
Six invalid supervisor cases (NaN, infinity, negative/oversized coordinate,
missing coordinate and unsupported focused zoom) fail before job/cgroup creation.

Fresh center-focus job `app_photo_job-015` completes
common-mode stock processing. Preview locks at 0.871397 and RAW at 0.800033
diopters; all five RAWs pass the focus/request/sequence checks. JPEG 5,245,448
bytes, checksum `artifact-104`,
fully decodes with its gain map, requested 180° and local capture time.
Visual inspection shows clear shelf detail, but lighting differs from the
earlier dark tests and stock-reference quality parity remains unproven.

The native StockCamera/StockApsJob path now forwards a captured focus point
instead of rejecting every pinned-focus photo. It verifies the supervisor's
returned coordinates and restores the latest requested focus point after
preview restarts. Focused stock jobs remain restricted to verified 1×; other
zooms still fail explicitly. In-flight capture settings are snapshotted: a new
tap during processing affects the restored preview, not that photo's job.

Two full offscreen QML regressions use the real CameraSession and StillWriter:

- `app_photo_job-016` / focus-v1/qml-test: UI tap
  (0.55,0.5) maps to sensor point (0.5,0.45), capture and exact JPEG saving pass,
  then the same UI point re-locks and 14 preview frames arrive. Total APS job
  time is 24.2 seconds. JPEG 5,248,846 bytes, checksum
  `artifact-105`.
- `app_photo_job-017` / focus-v1/qml-test-v2: a second
  tap at UI (0.6,0.5) during processing leaves the captured sensor point at
  (0.5,0.45), restores the newer UI point, re-locks and receives 14 preview
  frames. Exact saved JPEG 5,212,535 bytes has checksum
  `artifact-106`.

Both QML JPEG primary images and gain maps fully decode, with requested 90°
orientation and correct local capture times. The first native build request
never started because automatic permission review timed out; the permitted
retry succeeded. Current native module checksum
`artifact-107`;
collector `artifact-108`;
Java `artifact-109`.
C++, Java and native Qt builds pass; Java has seven resource-analysis warnings.
Helper syntax checks and `git diff --check` pass. The latest private supervisor
and module source/build are under checkpoint-root `focus-v1`; the normal
installed plugin and production bridge were not replaced. Both temporary
bridges were stopped by exact linker/target argv matching, leaving production
services untouched. No files have been staged, committed or published.

Next: integrate genuine night selection into the opt-in native backend/UI,
validate focus on other lenses/zooms and in low light, and reduce redundant
session setup. The noisy five-frame night-HDR case still needs diagnosis;
stock-reference quality comparisons, all remaining modes and reproducible
production packaging are still required for the full goal.

Private checkpoint `aps-focus-integration-v1.tar` is 377,405,440 bytes,
checksum `artifact-110`,
verified on both host and phone. It contains the focus preview, all three
focused photo jobs, both full-QML tests/photos/modules, current private helper
and native build tree, negative-request results, and nested
`aps-focus-source-v1.tar` (checksum
`artifact-111`).
Restore `data/local` under `/run/cam-hal`, `root/op13-dev` under `/` as before.
At checkpoint completion, default services are still PIDs 18579/18584/18589,
CDSP has zero users/contexts and no APS capture cgroups remain. The tmpfs has
643 MiB free; use verified archives to reclaim duplicates before more bursts.

### Native Night mode selection and focused capture

CameraSession now exposes photoModes/photoMode, with common as the default.
The stock backend advertises night only on the rear logical bridge camera with
close acknowledgement and an existing absolute APS supervisor path. The native
camera UI offers Night only when advertised. Night currently constrains zoom
to 1× and flash to off; unsupported modes are ignored. Switching to Video or
the front camera resets to common. Camera, photo-mode and video-mode changes
are rejected while a photo is pending, including the interval before the
worker reports capturing. StockApsJob forwards the snapshotted mode and rejects
a supervisor result whose mode does not match it.

The private native build at checkpoint-root native-night-v1 compiles and the
changed shell.qml parses with Qt's qmlformat. Native module checksum
`artifact-112`.
An offscreen full CameraSession test passes Photo/Night/Video/front/back
transitions, flash/zoom restrictions, invalid-setting rejection and rejection
of mode changes immediately after capture(). No camera window was opened.
The separate no-supervisor regression exposes only common, with the original
0.6–20× bridge range; an attempted Night selection is ignored.

Fresh focused native Night job `app_photo_job-018`
passes stock processing, exact-byte StillWriter saving, focus restoration and
35 resumed preview frames. It selects the five-frame RAW16 DOL night-HDR plan
under restored room lighting. UI focus (0.55,0.5) becomes sensor (0.5,0.45).
The job takes 29.2 seconds: preview 5.0, decision 6.1, RAW acquisition 8.3 and
processing 9.7 seconds. The app's sample-003.jpg and stock output are
both 7,945,449 bytes, checksum
`artifact-113`.
Primary 4096×3072 and gain map 1536×2048 fully decode. EXIF orientation 6 and
local capture time [local time] match the request.

Visual inspection still shows severe shadow chroma noise in this five-frame
night-HDR branch, including with focus pinned and lights restored. This is a
functional integration checkpoint, not stock-quality parity or permission to
enable the prototype by default. The earlier saved eight-frame dark captures
remain available for replay. Next investigate the five-frame DOL processing
defect, then focused low-light quality and the remaining modes/zoom levels.
There is no request for another lighting change. Production plugin and bridge
remain unchanged; temporary bridge PID 14248 was stopped by exact linker/target
argv matching. CDSP users and contexts return to zero; tmpfs has 352 MiB free.
All images and test artifacts remain private and ignored; nothing is staged,
committed or published.

Private checkpoint `aps-native-night-integration-v1.tar` is 313,456,640 bytes,
checksum `artifact-114`,
verified on host and phone. Nested `aps-native-night-source-v1.tar` has checksum
`artifact-115`.
It preserves the full fresh job, private native source/build, both offscreen
tests and output photo. Restore `data/local` beneath `/run/cam-hal` and
`root/op13-dev` beneath `/`. Default service PIDs 18579/18584/18589 remain live;
no capture cgroups or CDSP users/contexts remain at checkpoint completion.

### Night chroma-noise cause isolated: omitted AIS processing state

The five-frame night-DOL noise defect is corrected in private processing.
This is demonstrated by controlled replay of identical saved RAW pixels and
metadata, plus a fresh native capture; it is not a stock-reference parity claim.
No new lighting change was requested and the camera app remained closed.

The original native Night job's first four long exposures are 15.657 ms at
ISO 2399; its final preparation exposure is 5.229 ms at ISO 100. Its genuine
decision has final EV -37 and AIS state 7. The stock DOL metadata path treats
long frames as EV0; with AIS omitted, reference selection picked input 8,
the final dark long exposure, and processing applied gain approximately 71.8.
The output showed severe colored shadow noise. This observation alone did
not justify altering RAW data, exposure metadata, EV requests or hdr_type.
The SDK's ConsumerImpl confirms primary hdr_type=0 and DOL hdr_type=2.

The SDK ApsProcessor.createMetaItemInfo forwards fields the prototype omitted:
previewdecision_sensor_mode, previewdecision_sensor_mode_list, ais_state,
super_night_scene and capture_mfnr_num. ApsRawCapture now forwards the genuine
decision values for night processing. Controlled replays establish causality:

- night_quality_sensor_mode_v1 adds only the two sensor-mode fields. Its JPEG
  is byte-identical to the noisy original, checksum
  `artifact-113`.
- night_quality_scene_fields_v2 adds all five fields. Reference changes to
  input 6, AlgProcessMode changes from 4 to 1 and RGBAIModel from 3821 to
  1130340001. The severe chroma noise disappears and shelf detail is clearer.
  JPEG 6,284,758 bytes, checksum
  `artifact-116`.
- night_quality_ais_only_v3 adds only ais_state to the sensor-mode candidate.
  It produces the exact same corrected JPEG as v2. Forwarding AIS=7 is thus
  sufficient for the observed correction; the other fields are retained to
  match the inspected stock parameter contract.
- night_quality_dark_regression_v4 replays the genuine eight-frame dark job
  app_photo_job-014 using all five fields. Its AIS is
  0 and output is byte-identical to the earlier dark JPEG, checksum
  `artifact-098`.

Fresh offscreen native Night job `app_photo_job-019`
confirms the corrected five-frame path, AIS=7, reference 6 and processing mode
1. The original focused point stays in the captured job; a later tap is
restored and re-locks with 16 resumed preview frames. The app's
sample-004.jpg matches stock output exactly: 6,230,227 bytes, checksum
`artifact-117`.
Primary and gain map fully decode; EXIF orientation 6 and local capture date
[local time] match the request. Visual inspection confirms the severe
chroma-noise defect is absent in this fresh image too. The job still takes
32.1 seconds (preview 5.1, decision 5.8, RAW 9.8, processing 11.2 seconds).

Current diagnostic jar checksum
`artifact-118`.
It is saved as night-quality-v1/aps-sdk-probe-v2.jar and installed only into
the private /run/cam-hal diagnostic directory. Native module remains the
native-night-v1 build. All three Java candidates build with the existing
seven resource-analysis warnings. No vendor binaries or original inputs were
modified. Temporary bridge PID 21909 was stopped by exact argv matching.

To make room for the fresh burst, prune-archived-focus-v1.py verified the
full focus archive hash and every selected file before removing 856 duplicate
files (236,314,960 bytes) for jobs app_photo_job-015
and app_photo_job-016. Both remain in verified private
archives on phone and host. Latest focused job and all dark/noisy RAW inputs
remain live. Tmpfs now has about 233 MiB free; reclaim only verified archived
duplicates before more captures.

Next audit the same processing fields for common/HDR/AI-HD and the SDK's
com.oplus.ais.state preview-request forwarding; current correction is gated
to night. Remaining quality/mode/zoom parity, persistent processing and
production integration remain required.

The user also explicitly requests stock-like native camera controls, with
functionality taking priority: smooth fractional zoom in 0.1× increments,
visible partial zoom levels, snapping near useful zoom stops including 1×,
and the near-instant capture response of stock. Treat zoom feel and shutter
latency as acceptance requirements, not cosmetic polish that can be omitted.
The current separate-session prototype's roughly 30-second capture is far
from that latency target; hiding the wait in the UI would not establish it.

Private checkpoint `aps-night-quality-integration-v1.tar` is 377,733,120 bytes,
checksum `artifact-119`,
verified on phone and host. It contains all four replay outputs/traces, the
fresh native job, private candidate jars/logs/QML test and nested
`aps-night-quality-source-v1.tar` (checksum
`artifact-120`).
Earlier replay inputs remain in the verified native-night and night-v2
archives. Restore data/local beneath /run/cam-hal, root/op13-dev beneath /.
At completion of this checkpoint, normal service PIDs 18579/18584/18589 are
live, CDSP users/contexts are zero and no capture cgroups remain. All images
and archives are private and ignored; no files were staged or committed.

### Common/AI decision fields and fresh HAL AIS verification

ApsRawCapture now forwards the five inspected stock processing fields for
Photo and AI-HD as well as Night. Integer fields and the eight sensor modes
are validated before APS initialization. The collector also forwards the
genuine decision's com.oplus.ais.state through session, preview, preparation
and still requests. Fresh captures carry request-decision-fields.tsv; the
processor checks AIS and sensor modes against each saved request. The photo
supervisor requires this marker for new captures. Historical RAWs remain
replayable with an explicit legacy-verification message.

Nine constructor negative tests pass: missing, nonnumeric and overflowing
AIS, missing scene, nonnumeric frame count/sensor mode, short/out-of-range
sensor-mode lists and a marker whose AIS differs from the decision. Java and
collector builds pass; existing Java resource-analysis warnings remain.

Common Photo replay decision_fields_common_v1 uses the focused 414fe278 input
and remains byte-identical to its original JPEG, checksum
`artifact-106`.
The 120× replay decision_fields_ai120_v1 passes encoder, UNet, decoder,
zero-object-region SD copy and post-SR completion checks. Its JPEG checksum
`artifact-121`.
Repeating the old processor on the same RAWs also changes pixels slightly.
Original-to-candidate PSNR is 53.07 dB; original-to-old-code-repeat is 53.19 dB;
repeat-to-candidate is 52.61 dB. These small differences are comparable to
observed replay variation, but do not establish stock-reference quality parity.

Fresh offscreen native Night job app_photo_job-020
verifies AIS=7 and sensor modes throughout the actual HAL requests and APS
input. The app-saved sample-005.jpg exactly matches stock output:
6,256,210 bytes, checksum
`artifact-122`.
The 4096×3072 primary and 1536×2048 gain map fully decode; orientation is 90°
and local capture date is [local time]. Severe shadow chroma noise is
absent. The captured focus point remains fixed and a newer tap restores and
re-locks after processing, with 15 resumed preview frames and no pending job.

Measured stage times are characteristics 0.015 s, preview 4.844 s, decision
6.156 s, RAW 7.166 s and processing 11.589 s: about 29.9 s end to end. This
remains far from the user's near-stock speed requirement. The current helper
opens separate preview/RAW sessions and separate ART/APS decision/processing
workers. The collector warms 61 frames for explicit focus, versus 31 for an
unfocused stock capture. Reducing those counts without convergence evidence
could degrade capture quality. Next performance work should measure cold
initialization, actual acquisition, processing callback and teardown
separately, then validate persistent sessions and bounded buffer reuse. Track
shutter-to-acquisition, preview interruption, shot-to-shot readiness and final
JPEG latency separately; early UI feedback alone does not meet this target.

Latest private Java candidate is decision-fields-v1/aps-sdk-probe-v2.jar,
checksum `artifact-123`;
collector checksum
`artifact-124`.
The native module remains native-night-v1. Production plugin and bridge are
unchanged. Temporary bridge PID 26954 was stopped by exact argv matching;
default services remain live, CDSP users/contexts and capture cgroups are zero.
Tmpfs has 213 MiB free. Before the fresh capture, verified duplicate files for
the archived 7a2166 Night job were pruned (188 files, 300,636,252 bytes), with
both private archive copies retained. Reclaim only verified duplicates before
further captures. Fresh common/AI captures with the new HAL AIS tag, other
zoom/lens focus, remaining stock modes and production integration remain open.

The user additionally requests an optional Advanced mode, while keeping the
normal camera simple and prioritizing stock functionality/quality and speed.
Scope includes manual exposure/ISO, focus and white balance where supported,
plus RAW saving, preferably interoperable DNG. Existing diagnostic RAW10/RAW16
bursts demonstrate access to sensor data, not a completed user RAW feature.
Validate each physical sensor's CFA pattern, black/white levels, calibration
matrices, active crop and exposure metadata before exposing DNG export; do not
label a proprietary multiframe or DOL buffer as an ordinary DNG. Controls and
format options must follow the selected sensor/mode's real capabilities.
These Advanced controls and the requested fractional/snap zoom UI are not yet
implemented. No lighting change or physical interaction is needed currently.

Private checkpoint aps-decision-fields-integration-v1.tar is 332,380,160 bytes,
checksum `artifact-125`,
verified on both host and phone. It contains the fresh native capture, all
three replays, current private helpers/binaries/QML evidence and nested
aps-decision-fields-source-v1.tar, checksum
`artifact-126`.
Restore data/local beneath /run/cam-hal and root/op13-dev beneath /.
All images and dumps remain private in ignored output directories; nothing
was staged, committed or published. This is a progress checkpoint, not full
feature/quality/speed parity or a production release.

### Latency attribution and two captures sharing one APS client

Previous goal turn made progress: request-field verification and its fresh
capture were completed and privately archived. This turn adds monotonic Java
timings and a bounded --process-raw-pair diagnostic to test reuse of one stock
APS initialization for two distinct compatible captures. It does not yet
change the live native capture path or claim near-stock shutter performance.

APS_TIMING records process-local elapsed nanoseconds for metadata/configuration,
input import, connect, commands, pixel callbacks, output writes and teardown.
Wrapper wall time includes additional ART/mount/hash-check/setup overhead.
Command acceptance is asynchronous: an init command returning quickly is not
proof that all models have finished initialization. Captured timing output can
share a line with native logging; parse the APS_TIMING token, not line starts.

Saved-input measurements in latency-v1 (seconds):

| Run | Wrapper wall time | Java entry to saved output | ODNN/CDSP cleanup wait |
| --- | ---: | ---: | ---: |
| Common decision, eight previews | 5.513 | decisions finished by 0.346 | 3.160 |
| Night decision, eight previews | 5.467 | decisions finished by 0.190 | 3.745 |
| Common RAW processing | 7.823 | 3.089 | 3.067 |
| Night 0b46 RAW processing | 10.606 | 5.779 | 3.065 |
| Night 7c22 RAW processing | 10.517 | 5.440 | 3.087 |
| Night 0b46 then 7c22, shared client | 14.698 total | 5.592 and 9.829 | 3.063 once |

The decision calls themselves span about 19 ms for Common and 12 ms for
Night. Stock delayed cleanup dominates their worker lifetime. Skipping the
cleanup observer or terminating the process early is not an acceptable speed
fix: prior work established why actual DSP resource release must be verified.
The shared-client experiment avoids a second initialization/teardown cycle.
Two separate Night workers took 21.123 s total versus 14.698 s shared, a 30.4%
reduction in these replay measurements. The interval between saved outputs is
4.237 s, including 0.526 s to load/validate the second capture. This is neither
a fresh acquisition measurement nor a stock-camera comparison.

The pair diagnostic requires the same capture mode, lens, algorithm set and
dimensions, distinct timestamps and non-AI inputs. It drains queued callbacks
before changing identity, resets per-capture completion/counters, validates
each actual output identity, and retains both captures' buffers until client
destruction. Rejected duplicate-identity replay exits nonzero and still
verifies ODNN/CDSP cleanup. There is one init/uninit cycle; the existing
one-unload observer remains applicable. AI pair replay is explicitly rejected
by the wrapper until both model executions have dedicated validation.

Night pair input 1 is app_photo_job-020, with strict
HAL AIS verification; input 2 is app_photo_job-019,
explicitly legacy request verification. Both execute RawNightHDR successfully
with AlgProcessMode 1 and RGBAIModel 1130340001. First output is byte-identical
to its single-worker replay, checksum
`artifact-127`.
Second output checksum
`artifact-128`.
It fully decodes, including the HDR gain map, and retains its own [local time]
capture date and 90° orientation. Its primary luminance is exactly identical
to the original 7c22 output, with tiny chroma differences (overall PSNR 68.68
dB). A separate-worker replay of 7c22 gives checksum
`artifact-129`:
53.20 dB versus original, 53.10 dB versus the shared-worker second output.
Visual inspection shows the corrected shelf image without the earlier severe
noise. These observations support reuse feasibility, not full quality parity
or absence of state effects across other scene/mode sequences. Common replay
remains exactly the earlier focused JPEG (SHA256 85e91ee5...9098e78).

The timing-only jar checksum
`artifact-130`.
Latest pair-capable jar checksum
`artifact-131`,
stored at checkpoint-root latency-v1/aps-sdk-probe.jar and installed only in
the private diagnostic directory. Java builds with the same seven existing
resource-analysis warnings; shell syntax and git diff checks pass. The first
build attempt used a lambda unsupported by the local Android compilation
stubs; using the existing anonymous Callable style fixes it. All live replay
processes have exited, CDSP users/contexts are zero and default camera service
PIDs 18579/18584/18589 remain live. No camera window or live capture was needed.

Next: carry actual decision and RAW processing through one initialized worker,
then integrate persistent HAL capture/preview with bounded buffer ownership,
per-request cancellation and recovery. Test scene/mode changes and AI reuse;
do not assume the two-shot Night proof establishes either. The current pair
diagnostic deliberately retains both input sets until destroy, so it is not
an unbounded production queue. Other lens/zoom focus, remaining stock modes,
quality comparisons, native zoom controls and optional Advanced mode remain
part of the full goal.

The user reports the phone moved slightly and was repositioned approximately.
This does not affect saved-RAW replay comparisons. Future live image tests
need a new baseline; do not assume pixel-identical framing across that change.
No additional physical adjustment or lighting change was requested.

Private checkpoint aps-latency-integration-v1.tar is 103,290,880 bytes,
checksum `artifact-132`,
verified on host and phone. It contains every timing/pair/negative replay,
logs, candidate jars/helpers and nested aps-latency-source-v1.tar, checksum
`artifact-133`.
Original RAWs remain in the previous decision-fields/night-quality archives.
Restore data/local beneath /run/cam-hal and root/op13-dev beneath /. At this
checkpoint CDSP users/contexts and capture cgroups are zero; tmpfs has only
127 MiB free, so reclaim archive-verified duplicates before new captures.
The normal installed camera is unchanged. No files were staged, committed or
published; all test images and archives remain private and ignored.

### One APS session for decision and fresh RAW processing

Previous turn made progress through measured shared-client replay. This turn
adds an opt-in fresh-capture path, APS_SHARED_WORKER=1 in aps-photo-lab.sh,
using the new --photo-worker command. APS stays initialized after processing
the saved preview decisions while the HAL acquires the corresponding RAWs.
The normal installed camera configuration and the default separate-worker
lab path are unchanged; this is not a production latency/parity release.

The worker publishes decision-ready by atomic rename only after closing all
decision/request files. The collector uses that decision; the shell publishes
the RAW-ready marker only after successful acquisition and focus checks.
The worker requires the exact decision map and decision-request bytes it
produced, a strict AIS request marker, matching mode and normal RAW validation.
It waits at most 30 seconds for the handoff, recognizes an explicit abort, and
performs verified APS/ODNN teardown. The outer wrapper is bounded to 100 seconds
and the existing supervisor owns all job descendants. Per-capture fields read
by callback threads are volatile. Preview and RAW buffers remain owned until
client teardown. Partial RAWs do not authorize processing or successful output.

First live attempt app_photo_job-021 failed during RAW
acquisition (status 124). The kernel recorded global OOM and killed desktop
quickshell PID 802; the existing watchdog restored it as PID 5748. Keyboard
PID 1537 and production camera services 18579/18584/18589 survived. The worker
reported capture abort and verified DSP cleanup. No camera window was opened.
This was a real memory-pressure failure, not a usable capture. At the time,
about 7.6 GiB of old diagnostics occupied RAM-backed /run/cam-hal, leaving
roughly 4.2 GiB available. Keeping APS resident during HAL allocation exposed
that pressure; merely extending the timeout would not fix it.

The shared-worker path now requires at least 8 GiB MemAvailable before starting
hardware, a conservative lab floor rather than a production memory budget.
The low-memory negative test rejects before creating the job or starting
hardware. The experimental worker inherits oom_score_adj=1000 so an unexpected
OOM preferentially selects it over the desktop. Production still needs bounded
buffer/model ownership and cancellation/recovery under memory pressure.

To recover headroom without losing evidence, 221 historical burst-/process-/
scope- diagnostic directories were archived privately on phone and host as
aps-historical-diagnostics-v1.tar: 6,088,755,200 bytes, checksum
`artifact-134`.
Both full archive hashes were checked before pruning. Every live candidate was
then checked against its archived bytes before any removal. Four intentional
symlinks in old negative-test fixtures initially stopped the conservative
pruner without deleting anything; the revised pruner checks their exact link
strings and removes only the links, without following targets. The completed
prune removed 11,758 duplicate files/links and 6,067,458,254 bytes. All remain
in both private archives. Available RAM rose to about 9.8 GiB. Earlier in this
turn, 462 archived files for job 0b46 were similarly pruned (300,519,898 bytes),
with both decision-fields checkpoint copies retained.

Three fresh offscreen native tests now pass with the shared worker:

| Mode and job | End-to-end helper time | Preview / decision / RAW / finish | Preview recovery |
| --- | ---: | --- | --- |
| Night, app_photo_job-022 | 22.65 s | 4.84 / 1.61 / 7.61 / 8.43 s | 17 frames, newer focus point restored and locked |
| Photo 1×, app_photo_job-023 | 18.79 s | 4.88 / 1.10 / 5.43 / 7.23 s | 15 frames, newer focus point restored and locked |
| AI 120×, app_photo_job-024 | 17.74 s | 4.24 / 1.05 / 4.45 / 7.86 s | 8 frames, common mode and 120× restored |

Finish includes input import, actual processing and verified delayed cleanup.
These are individual prototype measurements, not controlled comparisons to
stock shutter latency. Night is shorter than the previous roughly 30-second
separate-worker capture, but framing and memory conditions also changed.
All three saved app photos are byte-identical to their stock output, with
4096×3072 primaries and HDR gain maps fully decoded and correct requested
orientation/local capture dates:

- Night: sample-006.jpg, capture date [local time], 90°, 6,610,907 bytes,
  checksum `artifact-135`.
- Photo: sample-007.jpg, capture date [local time], 90°, 5,597,450 bytes,
  checksum `artifact-136`.
- AI 120×: sample-008.jpg, capture date [local time], 270°, 1,347,344 bytes,
  checksum `artifact-137`.

Independent separate-worker replays of the same new Night and Photo RAWs
produce exact matching JPEGs. The AI replay differs slightly: checksum
`artifact-138`,
primary-image PSNR 57.63 dB relative to shared-worker output. Both complete the
stock AI pipeline. This is not byte equality or proof of stock quality, and
does not isolate session-state effects from existing replay nondeterminism.

The new 120× scene contains printed lettering after the user's slight phone
repositioning. Visual inspection shows readable partial letters. Stock detects
four text regions and executes encoder, UNet, decoder, nonzero-region blending
and final enhancement; this tests the real region-blending branch beyond the
earlier zero-region copy case. AI SR logs about 2.13 seconds. The user requested
a sample and received local links to both the older shelf/wall image and this
new lettering image; no images were uploaded externally or committed.
Readability is encouraging, not a matched stock-camera quality benchmark.

Half-second global memory sampling observed minimum MemAvailable 5,436,168 KiB
for the successful Night run and 7,244,020 KiB for AI120. Per-job memory.peak
was unavailable because cgroup subtree controllers are not enabled; do not
interpret the empty per-group samples as zero memory use. No global cgroup
configuration was changed. Desktop PID 5748 remains live and DSP users/contexts
return to zero. The Common harness initially used the wrong import directory;
correcting it allowed the actual capture test to run. This was a test harness
error, not a failed camera capture.

Current Java jar is checkpoint-root photo-worker-v1/aps-sdk-probe.jar,
checksum `artifact-139`.
Host build is photo-worker-sdk-v2; it builds with eight resource-analysis
warnings. Helper syntax and git diff checks pass. Private helpers are under
photo-worker-v1, and the native plugin remains the native-night-v1 build.
All test bridges are scoped to their own process groups and stopped by each
harness. Latest normal camera services remain unchanged.

Next: reduce capture buffer over-allocation and keep the actual HAL preview/
capture session alive, while preserving stock stream graphs, metadata and
release ordering. In cam-aps-burst, stream 0 currently allocates callback->total
full-resolution buffers even though stock preview requests target stream 1;
inspect buffer-ID/request indexing before reducing that pool. Validate failure
and cancellation handling, eight-frame low-light mode and further scene/mode
transitions before promoting shared processing. Focus outside 1×, remaining
stock features, quality comparisons, native zoom feel, Advanced/RAW and
production integration all remain required for the full active goal.

Private checkpoint aps-photo-worker-integration-v1.tar is 624,353,280 bytes,
checksum `artifact-140`,
verified on host and phone. It includes the failed attempt, all three fresh
captures, independent replays, QML/photos/logs/memory samples, latest helpers
and jars, and nested aps-photo-worker-source-v1.tar, checksum
`artifact-141`.
Restore data/local under /run/cam-hal and root/op13-dev under / as before.
No temporary bridge, capture cgroup, DSP user or DSP context remains at this
checkpoint. Tmpfs has about 5.6 GiB free after the historical archive pruning.
The camera app remains closed and the installed configuration is unchanged.
No files were staged, committed or published; the full goal remains active.

### Bounded RAW pools and measured HAL delivery (2026-10-16)

The user reiterated that normal photos must respond nearly instantly once the
app is open. Eighteen seconds remains unacceptable. Distinguish shutter-to-
acquisition, preview interruption, next-shot readiness and final JPEG delivery;
moving a busy indicator alone would not meet that requirement.

`cam-aps-burst` now allocates stream 0's extra retained buffers from the actual
RAW request count on the SDK path. Warmup and trailing requests target preview
stream 1, and buffer IDs are per-pool free-list IDs, not frame numbers. Existing
HAL maxBuffers/headroom, stock stream graph, requests and retention until close
are preserved. A duplicate successful buffer ID in a retained stream now fails
the capture. `retained-buffers.tsv` records the successful frame/stream/buffer
mapping, including DOL. Rejected preparation preview pixels remain excluded.

Private collector v2 checksum
`artifact-142`.
Fresh shared-worker native offscreen regressions all passed:

| Mode / job | Primary pool before → after | Helper duration | Preview recovery |
| --- | --- | ---: | --- |
| Photo, app_photo_job-025 | 90 → 17 RAW10 | 19.63 s | 14 frames, newer focus locked |
| Night, app_photo_job-026 | 90 → 17 RAW16 | 22.63 s | 17 frames, newer focus locked |
| 120×, app_photo_job-027 | 62 → 19 RAW10 | 17.66 s | 8 frames, zoom/mode restored |

Night retains its separate 17-buffer DOL pool. Preview pools remain 93, 93 and
63 buffers respectively. Every successful retained ID is unique. These are
allocation reductions, not controlled measurements of resident-RAM savings or
speedups. Global minimum MemAvailable sampled at 0.5 s was 6,018,216 KiB for
Night and 7,103,868 KiB for 120×. Keep the conservative 8 GiB starting floor.
The current 120× run passed encoder/UNet/decoder and the zero-region SD-copy
branch; the preceding checkpoint separately exercised four text regions.

All three 4096×3072 JPEGs and MPF HDR gain maps fully decode, with correct local
capture time and requested rotation. Native saved bytes exactly match stock
outputs. SHA256s: Photo
`artifact-143`, Night
`artifact-144`, 120×
`artifact-145`.
This is structural/integration validation, not matched stock quality parity.

Collector v3 adds `APS_HAL_TIMING` phase logs and `frame-timing.tsv`: sensor
timestamps, shutter callback receipt, final metadata receipt and successful
fence-ready primary/DOL buffer receipt, all using CLOCK_BOOTTIME. Build passed;
checksum `artifact-146`.
Fresh Photo job app_photo_job-028 passed full native,
JPEG/gain-map/EXIF, buffer uniqueness and focus recovery validation (14 resumed
frames). Helper duration was 18.79 s. Measured RAW collector phases:

- Open 0.611 s; configure 0.454 s; allocation 0.082 s.
- Preview submission starts 1.150 s after open, preparation 3.446 s, and the
  RAW burst submission 3.619 s after open.
- Five RAW buffers become fence-ready 33.90, 40.01, 43.07, 47.57 and 53.23 ms
  after burst submission. All sensor timestamps precede submission (79–345 ms),
  confirming use of buffered frames in this run. This excludes preparation and
  is NOT app button-to-photo latency or proof of full stock capture-plan parity.
- All results, including the preview tail, are ready at 4.144 s; close takes
  another 1.016 s; export finishes at 5.291 s.
- The separate decision-preview collector itself takes 4.797 s, including
  0.928 s closing. The preceding normal Photo worker logs about 2.88 s from
  processing command return to output and 3.08 s in ODNN shutdown afterward.

This establishes a concrete reason to keep HAL preview/capture and APS alive
between shots. It does not justify reducing stock exposure/bracket inputs or
claiming instant native capture yet. Next work must remove repeated session
setup/focus and per-shot processor teardown, preserve live decisions/ZSL,
implement bounded preview/burst ownership and queue/cancel recovery, and measure
actual native shutter/next-shot latency. Full feature/UI/quality scope remains
as listed above. No persistent HAL implementation was added in this checkpoint.

Helpers are isolated under checkpoint-root `bounded-pool-v1` and
`bounded-pool-timing-v1`; their collectors use distinct diagnostic paths
`cam-aps-burst-bounded-v2` and `cam-aps-burst-bounded-v3`. The default diagnostic
collector, Java jar, installed native app and normal bridge are unchanged.
The camera app remains closed. Test bridges stop with their own process groups.

For RAM headroom, four older app_photo jobs (65071a9a, 3514f0b1, 1b3fcf36,
6e7c2ac4) were pruned only after host archive hash and every live phone file
matched the prior photo-worker checkpoint: 1,131 duplicate files, 568,954,893
bytes. Those older inputs are now archive-only; the requested sample JPEGs
remain in the existing private host review directory.

Private checkpoint `aps-bounded-pool-integration-v1.tar`: 702,228,480 bytes,
checksum `artifact-147`.
Contains all four new captures, both collectors/harnesses, pruning/review
scripts and `aps-bounded-pool-source-v1.tar` (942,080 bytes), checksum
`artifact-148`.
Restore data/local under /run/cam-hal and root/op13-dev under /; retain the prior
photo-worker checkpoint for the shared jar/runtime dependencies. Images/dumps
remain private and ignored; nothing was staged, committed or published.

### HAL preview continues during stock APS processing (2026-10-16)

The previous bounded-pool turn made progress: verified allocation reductions
and measured warm RAW delivery changed the next action to session lifetime.
This turn adds an opt-in `APS_KEEP_PREVIEW=1` path, requiring
`APS_SHARED_WORKER=1`. It exports completed, fence-ready RAW/DOL buffers while
retaining their HAL ownership, then keeps that same configured camera session
producing preview throughout APS processing. The decision-preview collector
still uses a separate initial session; this is not persistent multi-shot native
integration yet.

The live loop keeps at most eight requests outstanding, recycles only fully
completed preview buffers, and erases their metadata records. Previously
retained warmup/capture buffers are excluded from recycling. Per-frame sensor
timestamps must advance, release fences must signal, and all expected metadata
parts must arrive before release. Returned HAL buffers now also reject invalid
IDs, duplicate free-list entries, retained-buffer returns and failed fences.
First/last live preview pixels and timestamp/buffer evidence are retained
privately. A versioned atomic ready marker hands RAW to APS after eight live
preview frames. The helper signals stop after processing; the collector drains
outstanding requests before closing. A missing stop request fails within the
bounded 20-second live loop, under the existing 40-second collector limit.
Unsupported worker/preview option combinations reject before hardware access.

Fresh offscreen native tests passed using private `live-preview-v1` helpers and
`cam-aps-burst-live-v1`, checksum
`artifact-149`:

| Mode / job | Live preview | Sensor rate | Helper total / final close |
| --- | --- | ---: | --- |
| Photo, app_photo_job-029 | 229 frames in 7.84 s | 29.63 fps | 18.91 / 1.21 s |
| Night, app_photo_job-030 | 278 frames in 9.58 s | 29.47 fps | 22.73 / 1.44 s |
| 120×, app_photo_job-031 | 184 frames in 7.89 s | 23.72 fps | 18.02 / 1.15 s |

All three reused nine preview buffers, with no overlap with still-retained
preview IDs. At 120×, the preceding capture-tail sensor rate was also 23.72 fps;
the live intervals are consistently 42.16 ms. This run does not show an extra
rate reduction caused by APS processing. Photo/Night median intervals were
33.33/33.60 ms, with maximum gaps about two intervals. Global minimum available
RAM was 6,867,388 / 5,049,724 / 5,751,176 KiB respectively. Keep the conservative
8 GiB starting floor until production ownership/memory budgets are measured.

All JPEG primaries and HDR gain maps fully decode with correct 90°/90°/270°
orientation and local capture times. App-saved bytes equal stock output. SHA256:
Photo `artifact-150`,
Night `artifact-151`,
120× `artifact-152`.
The AI run passed encoder, UNet, decoder, region blending and final enhancement.
Night reported stock HDR success. Native preview recovery returned 15/18/8
frames respectively; Photo/Night restored the newer focus point and lock.
Replaying the exact Photo RAW inputs after closing HAL, output directory
`live_preview_common_baseline_v1`, produced a byte-identical JPEG. This checks
concurrent processing consistency, not quality parity with the stock app.

Cancellation job app_photo_job-032 was terminated only
after live preview was ready and the APS processing command had returned.
The supervisor reported cancellation in 0.120 s, removed its cgroup and
published no photo-success marker. DSP users/contexts returned to zero.
The separate native recovery harness then reopened the camera, delivered 30
preview frames and locked autofocus. Existing desktop/provider services survived.

This is a session-lifetime building block, not a shutter-speed claim: the native
app still waits for the helper and reconnects its bridge after completion.
Next: connect ongoing preview to the native viewfinder, carry fresh preview
decisions/captures through the same live HAL session, accept subsequent shots
without reopening, and retain APS across jobs with bounded buffers and verified
cancellation. The stock seven-surface graphs, lens/focus/decision metadata and
processing quality checks must remain intact. Full stock features and quality
remain unproven; production app/bridge configuration is unchanged.

The user explicitly reiterated video scope while keeping photos first:
4K/8K and slow motion remain part of full parity. Existing status/source records
tested 1080p30/60 and 4K30/60 H.264/HEVC recording. Camera 8K remains unfinished;
the separate 30-frame 8K HEVC encoder test is not camera-mode validation.
High-speed HAL capture still underdelivers requested rates and remains hidden
unless the experimental slow-motion flag is set. Its historical queue/GMU
failures need investigation before promotion. Include stabilization in motion,
HDR/10-bit, true capture/playback rates, audio sync and sustained thermal behavior
in video completion checks; this turn did not rerun those video tests.

Four prior bounded-pool app_photo jobs were pruned only after both checkpoint
copies and every live candidate were verified: 1,490 duplicate files,
678,677,524 bytes. Their inputs now live in the bounded-pool archive; private
host review images remain. Current live-preview captures are retained.

Private checkpoint `aps-live-preview-integration-v1.tar`: 705,310,720 bytes,
checksum `artifact-153`.
It includes all three captures, cancelled capture, same-RAW replay, native
recovery, helpers, collector and nested `aps-live-preview-source-v1.tar`
(952,320 bytes), checksum
`artifact-154`.
Restore data/local under /run/cam-hal and root/op13-dev under /, using the prior
photo-worker checkpoint for unchanged runtime dependencies. No images/dumps
were committed or published; the full goal remains active.


### Native viewfinder receives live APS preview (2026-10-16, private v1)

The next integration layer now connects the continuing HAL preview to the native
FrameQueue/Viewfinder while stock APS processes the capture. This remains opt-in
with `OMARCHY_CAMERA_APS_LIVE_PREVIEW=1`, using private `native-live-v1` helpers,
collector and native Qt module. The installed application and default bridge are
unchanged. The preceding user-question turn clarified the architecture without
changing implementation; this continuation independently checked the saved
outputs and runtime health before further testing.

`aps-preview-socket.h` sends OCAM messages over a per-job Unix seqpacket socket,
passing stable DMA-buffer descriptors once per buffer. Up to four native leases
are allowed; busy consumers cause dropped display frames rather than unbounded
queues. Valid release acknowledgments are required before recycling pixels.
Before the first frame, all NV21 rows are compared against independently
mapper-exported I420, including stride and chroma offset. Native input validation
covers peer credentials, packet sizes, descriptors, sequence/timestamp order,
layout and lease ownership. Frame generations keep stale acknowledgments away
from the restored bridge; native descriptor caching matches the renderer's
texture cache. Stopping clears the queue before descriptors close. Last leased
HAL buffers remain retained through session close.

Four native tests completed fresh captures:

| Mode / job | HAL live / native frames | Drawn during processing | Helper total |
| --- | ---: | ---: | ---: |
| Photo, app_photo_job-033 | 224 / 216 | no Viewfinder in this harness | 19.92 s |
| Photo + Viewfinder, app_photo_job-034 | 224 / 216 | frame delivery verified; no swap counter | 19.19 s |
| Night, app_photo_job-035 | 257 / 249 | 247 | 21.93 s |
| 120×, app_photo_job-036 | 179 / 171 | 170 | 18.21 s |

Live timestamp order and exclusion of retained capture-preview buffers pass.
The pools reused 11/12/12/12 buffer IDs respectively. Native bridge recovery
returned 15/15/18/8 preview frames, restoring focus or zoom/mode as applicable.
All four JPEGs and HDR gain maps decode, with correct 90°/90°/90°/270° EXIF
orientation and recorded local capture date; saved app bytes equal stock output.
JPEG SHA256 values, in table order:
`artifact-155`,
`artifact-156`,
`artifact-157`,
`artifact-158`.
Night reports RawNightHDR success, AIS reference 6 / algorithm mode 1. The 120×
validator confirms actual encoder/UNet/decoder, region blending and enhancement.
These checks do not establish matched stock-reference quality.

Private processing-preview PNGs were visually inspected: they contain actual
shelf/zoomed scene pixels. These offscreen Window tests explicitly used Qt's
**software renderer**, with GPU import false. DMA-buffer transport is verified;
GPU rendering of that transport is still a separate pending check. The diagnostic
harness omits production preview rotation; its PNG orientation is not an app UI
orientation test.

Native cancellation app_photo_job-037 passed after 30
processing-preview frames: no success marker, no remaining listener or job cgroup,
DSP users/contexts zero, followed by 30 reopened preview frames and focus lock.
Existing desktop/provider services survived. No visible app was opened.

The initial decision/RAW setup still interrupts preview, and the native state
correctly remains capturing with another shutter unavailable. Total latency is
not near stock. Next work must preserve fresh decision metadata while retaining
HAL/APS across captures, plus verify GPU rendering, bounded multi-shot ownership
and actual shutter/next-shot timing. Full feature/quality parity remains active.

Private collector checksum
`artifact-159`.
Native module checksum
`artifact-160`.
Private source `aps-native-live-source-v1.tar`, 972,800 bytes, checksum
`artifact-161`.
Integration archive `aps-native-live-integration-v1.tar`, 822,753,280 bytes,
checksum `artifact-162`,
independently verified on phone and host. It contains the four successful jobs,
cancelled job, collector, native source/build/imports, helpers, private harness
outputs and source archive. Restore data/local under /run/cam-hal and root/op13-dev
under /. Prior photo-worker checkpoint supplies unchanged runtime dependencies.
The previous live-preview jobs were pruned only after archive/file verification
(1,483 duplicate files, 671,628,849 bytes); their inputs remain in that archive.
Images/dumps remain private and ignored, with nothing staged or published.

### Hardware-rendered preview and adaptive autofocus (2026-10-17)

This continuation completed verification of the preceding native-preview work,
then established real GPU rendering and corrected a newly observed autofocus
failure. `native-gpu-render-v1/render-check` creates a hidden QQuickRenderControl
window and renders the actual Viewfinder into a GL texture. It never shows a
Wayland camera window. The first smoke test accidentally used system Mesa and
reported llvmpipe; it is not hardware evidence. With the existing desktop's
`LD_LIBRARY_PATH=/opt/oneplus13-mesa/lib` and
`GBM_BACKENDS_PATH=/opt/oneplus13-mesa/lib/gbm`, the renderer reports
**Adreno (TM) 830 / OpenGL ES 3.2 Mesa 26.2.3**. The captures below all require
native DMA-buffer texture imports, rendered processing frames and a saved GPU
readback; they fail on GL errors or CPU fallback. Readbacks contain actual scene
pixels. This is hidden rendering validation, not a complete visible-app UX test.

| Test / job | Native / GPU drawn processing frames | Helper total | Recovery |
| --- | ---: | ---: | --- |
| Photo, app_photo_job-038 | 222 / 220 | 18.91 s | 14 frames, newer focus locked |
| 120×, app_photo_job-039 | 174 / 173 | 17.49 s | 8 frames, zoom/mode restored |
| Adaptive Night, app_photo_job-040 | 256 / 253 | 21.04 s | 18 frames, newer focus locked |
| Adaptive Photo, app_photo_job-041 | 244 / 242 | 18.21 s | 14 frames, newer focus locked |

All four stock JPEG primaries and HDR gain maps decode; app-saved bytes match
stock output, with correct 90°/270°/90°/90° EXIF orientation and local capture
time. Their SHA256 values, in table order:
`artifact-163`,
`artifact-164`,
`artifact-165`,
`artifact-166`.
The 120× output passes real encoder/UNet/decoder/region-blending verification.
Photo/Night report HDR success. Monotonic live timestamps, native frame counts
and exclusion of retained buffers pass the independent review script. No matched
stock reference was taken; these results do not establish image-quality parity.

The first GPU Night attempt, app_photo_job-042,
failed before RAW capture: saved metadata at frame 59 reports AF ACTIVE_SCAN
(state 3), rather than FOCUSED_LOCKED (4). It was not a GPU failure. No success
marker was published, and the worker cleaned up with DSP users/contexts zero.

`cam-aps-burst.cpp` now checks focus after 30 completed preview requests and,
only while ACTIVE_SCAN, submits another eight previews up to a bounded 121-frame
warmup. The AF trigger remains at frame 15. Once all submitted preview results
complete, it advances the still-unsubmitted prepare/RAW/tail boundaries together
under the callback lock. Failed/invalid/expired focus still fails; the stock
capture plan, requests and focus-lock requirement are preserved. Each scanning
checkpoint and final result is retained for inspection. ApsFrameInput accepts
the corresponding bounded warmup while retaining its frame-ID limit of 128.

Both adaptive captures exercised actual scanning-to-lock transitions. Night's
initial decision session locked at frame 37 (warmup 39), and RAW session at
frame 45 (warmup 47). Photo's decision session locked at frame 29 (warmup 31),
and RAW session at frame 37 (warmup 39). These avoid the previous unconditional
61-frame wait, but the new 121-frame maximum has not been exercised on hardware.
The collector preallocates bounded headroom for this wait, increasing the
focused preview pool from 93 to 153; production persistent-session work should
recycle warmup buffers instead. Keep the existing 8 GiB shared-worker floor.

Both Android C++ and Java builds pass (the Java build retains eight existing
resource-analysis warnings). Tested adaptive collector checksum
`artifact-167`;
private `aps-sdk-probe-adaptive-focus-v1.jar` checksum
`artifact-168`.
Private `adaptive-focus-v1` helpers select those binaries. Native Qt module is
still the verified native-live-v1 module. Installed camera/default lab binaries
are unchanged. The older two GPU tests used the previous collector and shared
jar; their results should not be described as adaptive-focus tests.

Deployment incident: the first adaptive test tar incorrectly included host-owned
parent directories and extracted Android payloads into /data instead of
/run/cam-hal/data. It changed /root ownership to uid 1000, causing SSH's strict
ownership check to reject the existing key. The owner confirmed no phone changes.
The authorized native USB console remained available; restoring /run/arch/root
to root:root restored SSH without reboot. Affected deployment parent ownership
was corrected; misplaced test files were hash-verified, copied to the proper
private runtime and removed from the wrong destination. The corrected private
`adaptive-focus-deploy-v2.tar` has explicit root ownership and correct runtime
paths. Future extraction must use `--no-same-owner --no-overwrite-dir` and explicit
restore roots; do not deploy v1. No keys/authentication policy were weakened.
USB transcripts and the corrected deployment command are retained privately.

The preceding native-live archive was independently verified on host and phone,
then its duplicate RAM-backed jobs were pruned only after every candidate matched
its archive: 1,971 files, 793,455,549 bytes. All current GPU/adaptive jobs remain.
Private source archive `aps-adaptive-focus-source-v1.tar`: 972,800 bytes, checksum
`artifact-169`.
Private integration archive `aps-gpu-focus-integration-v1.tar`: 721,541,120 bytes,
checksum `artifact-170`,
independently verified on phone and host. It includes the four successful captures, failed
Night capture, GPU harness, adaptive helpers/binaries and source. It depends on
the preceding native-live archive for the Qt module/helpers and earlier runtime
archives for unchanged proprietary dependencies. Restore data/local only under
/run/cam-hal and root/op13-dev under /, preserving existing parent ownership.

Next session-lifetime work is grounded in the inspected stock SDK: BaseMode's
`needStartPreview` updates feature/bracket/master/AIS as decisions change;
`updateDolParameters` supplies current sensor-mode/feature metadata in request
construction (PhotoMode enables it), and Camera2Impl `startPreview` updates the
existing capture session with `setRepeatingBurst`. Our collector still reads the
plan before configuration and applies it to session parameters, so removing
reopens requires separating stable stream/mode configuration from fresh per-shot
preview decisions. Preserve the actual stock surfaces and feed decisions back
through the live graph before capturing; a cached plan is not a substitute.
Retain APS across jobs, verify ownership/cancellation for successive shots and
measure actual shutter-to-exposure/next-shot readiness. Current helper totals
remain roughly 18–21 seconds; near-stock speed, full modes and matched picture
quality remain unfinished. No images/dumps were staged, committed or published.

Final health check: DSP open users/contexts zero; provider, allocator, bridge and
existing desktop processes remain alive; no tested job cgroups or preview sockets
remain. MemAvailable is 8,882,476 KiB. SSH works with the original key. The
working tree passes `git diff --check`; the staging area remains empty.

### Same-session live decision feedback (2026-10-17)

The private `APS_REFRESH_DECISION=1` path now obtains the final stock decision
from preview frames belonging to the same open HAL session as the RAW capture.
It requires the shared APS worker and continuing processing preview. This is
an intermediate session-lifetime step: the initial bootstrap preview still opens
separately, and each photo still tears down its HAL and APS sessions afterward.
It does not yet provide persistent multi-shot capture or near-stock speed.

After focus/warmup, the collector exports eight completed preview frames with
their real metadata and unchanged configured session metadata. The existing APS
client evaluates these frames, atomically publishes the fresh decision and request,
and the collector applies them to eight subsequent preview requests before EV
preparation and RAW capture. The final decision/request must exactly match those
used to validate and process the RAW inputs. The old plan is retained as
`seed-capture-plan.tsv`; it describes configuration, not the final capture.
The handoff has bounded waits and rejects incompatible lens/master/zoom graphs.

The stable graph includes the stock DOL surface and reserves up to eight RAW
buffers per capture stream, allowing the live decision to change frame count
and DOL usage without reopening. Callback boundaries move under their lock only
before the affected requests are submitted. Focus warmup reserves eight feedback
frames within its existing maximum. The main-sensor feature-50 allowlist now
accepts the observed stock HDR algorithm list with or without CFR, preserving
the vendor's exact choice instead of inserting an algorithm.

Two early attempts failed safely before RAW capture: Photo changed from five
single RAW10 frames to four DOL pairs, which v1 did not yet support; Night omitted
CFR, which v2's overly strict algorithm check rejected. Both cleaned up without
producing a success marker or leaving DSP contexts. Those observations drove
the stable graph/count handling and the narrower CFR-list correction.

| Mode / successful job | Capture and live decision | GPU frames imported / drawn | Helper total |
| --- | --- | ---: | ---: |
| Photo / app_photo_job-043 | Five RAW10 → four RAW10 DOL pairs; AIS 0 → 8, feature 48 → 50, sensor mode 0 → 3, adds CFR | 213 / 212 | 18.67 s |
| Night / app_photo_job-044 | Five RAW16 DOL pairs; removes CFR, final EV -31 → -34 | 262 / 260 | 21.99 s |
| 120× / app_photo_job-045 | Fresh stock decision agrees with bootstrap | 174 / 173 | 18.06 s |

Photo used v2; Night and 120× used v3. The native Qt module and Adreno 830 GPU
harness are unchanged from the earlier checkpoint. All three resume ordinary
preview after saving. Review confirms one open/configure within each final RAW
session, eight decision timestamps newer than bootstrap, and earliest RAW sensor
timestamps 249.35 / 213.03 / 143.16 ms after applying the fresh decision. Handoff
times were 80.67 / 60.49 / 60.61 ms. These are diagnostic timings, not measured
shutter response. Preview submission pauses during that decision handoff.
Monotonic processing-preview timestamps and exclusion of retained buffers pass.

All three saved JPEGs exactly match the stock outputs; primary images and HDR
gain maps decode, with correct orientation and local capture time. The 120× log
verifies actual stock encoder, UNet, decoder, region blending and final enhancement.
Night reports successful stock HDR execution. No matched stock reference was
taken, so picture-quality parity remains unverified. JPEG SHA256, in table order:
`artifact-171`,
`artifact-172`,
`artifact-173`.

C++ and Java builds pass; Java reports eleven resource-analysis
warnings, including three for list-owned live frames, which are closed in finally.
Invalid refresh flags and unsupported shared-worker combinations fail before
hardware access. Cancellation specifically during the new decision handoff has
not yet been exercised. Installed app/default lab binaries remain unchanged.
Tested v3 collector checksum
`artifact-174`;
v3 jar checksum
`artifact-175`.

Private source `aps-live-decision-source-v3.tar`: 983,040 bytes, checksum
`artifact-176`.
Private review `aps-live-decision-review-v3.tar`: 144,353,280 bytes, checksum
`artifact-177`.
Private integration `aps-live-decision-integration-v3.tar`: 691,220,480 bytes,
checksum `artifact-178`.
The integration archive includes all three successful and two rejected jobs,
v1/v2/v3 helpers and binaries, test harnesses, source and review scripts. It depends
on prior archives for the native Qt module, GPU harness binary and proprietary
runtime. Restore data/local under /run/cam-hal and root/op13-dev under / using
`--no-same-owner --no-overwrite-dir` to preserve parent ownership.

The preceding GPU/focus archive was verified again before removing 1,631 duplicate
RAM-backed files (696,202,114 bytes), each individually matched to its archive.
Current live-decision jobs remain available. Captures and dumps remain private in
ignored output directories. Next: remove bootstrap-session setup, retain HAL/APS
across successive shots, exercise cancellation and ownership across that lifetime,
and measure shutter-to-exposure and next-shot readiness. Full modes, fractional
zoom UI, RAW/manual controls and matched stock quality remain outstanding.

### Bootstrap-free capture session (2026-10-17)

`APS_SESSION_FIRST=1` now removes the separate bootstrap preview/decision
session from the private photo helper. It requires `APS_REFRESH_DECISION=1`,
`APS_SHARED_WORKER=1` and continuing preview. The new collector options
`--stock-sdk-session`, `--stock-sdk-tele-session` and
`--stock-sdk-night-session` take the requested zoom instead of a decision TSV;
the initial count of eight reserves capacity, not a fabricated capture plan.
The collector configures the inspected stock capture surfaces and mode, submits
only preview, then exports eight genuine completed frames. The first APS
decision comes from those frames. Only after validating it does the collector
apply its settings through preview, prepare the chosen burst and request RAW.

There is no seed plan in this path. Configured session metadata is retained
unchanged and must match the original preview request and requested mode;
subsequent preview/prepare/RAW requests still require the actual decision's
AIS and sensor modes. Lens/master/zoom, format, algorithms, EV preparation,
RAW pairing and processing request checks remain enforced. An incompatible
decision aborts rather than reconfiguring silently. Initial allocator/worker
startup occurs while the collector waits, with a 20-second bounded handoff;
the older refresh path retains its five-second bound. Preview submission pauses
during this startup wait, so this is not yet a seamless persistent viewfinder.

Private native GPU tests all passed with Adreno 830 DMA-buffer imports:

| Mode / job | Stock capture | GPU imported / drawn | Helper total | Prior live-decision run |
| --- | --- | ---: | ---: | ---: |
| Photo / app_photo_job-046 | Four RAW10 DOL pairs, feature 50, AIS 8 | 227 / 225 | 14.80 s | 18.67 s |
| Night / app_photo_job-047 | Five RAW16 DOL pairs, feature 50, AIS 7 | 246 / 243 | 16.68 s | 21.99 s |
| 120× / app_photo_job-048 | Seven RAW10 Hybrid RAW frames, feature 63 | 170 / 169 | 14.10 s | 18.06 s |

These are single runs of the helper, including setup, processing and shutdown;
they are not shutter latency measurements or a controlled speed benchmark.
Each final capture log contains exactly one HAL open/configure and no bootstrap
preview directory exists. Eight initial decision timestamps follow configure;
the earliest RAW sensor timestamps follow decision application by
192.06 / 209.82 / 139.01 ms. The initial decision handoff including startup takes
1.17 / 1.19 / 1.29 seconds. Processing preview timestamps are monotonic, native
counts match the collector, and retained capture buffers are never recycled as
live preview. Ordinary preview resumes after each result (17 / 17 / 8 frames),
with focus restored for Photo/Night and zoom restored for 120×.

All three stock JPEGs and HDR gain maps decode; saved app bytes match stock
output, EXIF rotation and local capture time pass. Photo/Night logs report
successful HDR execution, and 120× reports actual encoder, UNet, decoder,
region blending and final enhancement. Night and 120× images were visually
inspected privately; no matched stock reference exists, so quality parity
remains unverified. JPEG SHA256, in table order:
`artifact-179`,
`artifact-180`,
`artifact-181`.

Cancellation job `app_photo_job-049` was stopped after
`decision-preview-ready` appeared and before any decision response existed.
The supervisor returned `photo cancelled` in 0.093 seconds, removed the job
cgroup, published no success and left DSP users/contexts zero. The subsequent
120× test proves the camera could reopen after this cancellation. This covers
the new initial-decision wait, not every future persistent multi-shot transition.

C++ and Java builds pass. Java reports twelve resource-analysis
warnings about list-owned frame values; the owning lists close in finally.
Invalid session-first flag/dependency combinations reject before hardware access;
shell syntax and `git diff --check` pass. Tested collector checksum
`artifact-182`;
jar checksum
`artifact-183`.
Private `session-first-v1` helpers and `native-session-first-v1` harness select
these binaries. The native Qt module, installed app and default lab binaries
are unchanged. The existing camera UI still closes its regular bridge preview
before starting the helper; a helper's single session does not yet span the
whole time the app is open or survive multiple shutter presses.

Private source `aps-session-first-source-v1.tar`: 993,280 bytes, checksum
`artifact-184`.
Private review `aps-session-first-review-v1.tar`: 143,206,400 bytes, checksum
`artifact-185`.
Private integration `aps-session-first-integration-v1.tar`: 648,120,320 bytes,
checksum `artifact-186`.
It contains the three successful captures, cancelled job, helpers, binaries,
harness, review/cancellation scripts and source. Earlier archives supply the
unchanged native Qt module, GPU harness binary and proprietary runtime. Preserve
parent ownership on restore; data/local belongs under /run/cam-hal.

Before freeing RAM, the preceding live-decision integration archive was verified
on host and phone and each duplicate compared against it: 1,562 files totaling
671,539,132 bytes were removed from tmpfs; the archive remains private on both
machines. Current session-first jobs remain available. No images or dumps have
been staged, committed or published.

Next speed work: retain HAL and APS across captures and move initialization to
camera opening. Current worker traces still spend about 3.06–3.08 seconds on
ODNN shutdown after each completed image, in addition to HAL close and next-shot
startup. Do not report saved-result time as shutter latency. Persistent work must
retain per-shot live decisions, release/identify buffers correctly across shots,
keep preview running, verify cancellation and recoverability, and measure actual
exposure and next-shot readiness. Near-stock speed, full modes and matched image
quality are still unfinished.

### Two live captures in one APS session (2026-10-17)

The private `APS_LIVE_PAIR=1` path now takes two real photos in one initialized
APS client. It requires session-first/shared-worker/refresh/keep-preview and
rejects a native preview socket: this bounded lifecycle test is not yet the
native UI's multi-shot interface. The second collector still opens its own HAL
session. Each shot uses eight new preview frames, its own live decision and
request, and a distinct validated RAW identity. No stored RAW capture is replayed
to stand in for the second shutter. Mode/lens/zoom must remain compatible with
the first shot; mode changes and unlimited successive captures remain work.

After checking the first output and draining queued callbacks, the worker
publishes `capture-ready`, stays initialized and waits for `.next.raw` preview.
The helper closes the first collector, opens the next and hands its fresh RAW
inputs to that same worker. Atomic bounded handoffs, abort markers, timestamp
ordering, exact decision/request comparison, output identity checks and final
supervisor cleanup are enforced. The helper's public completion still waits for
both shots and teardown; its supervisor reply names the first JPEG only.
Native result delivery and next-shot readiness have not been wired to this path.

The first retained-input pair (`app_photo_job-050`,
v1 jar `artifact-187`)
succeeded in 23.41 seconds of helper time. Inspecting stock ImageBuffer owners
showed a remaining app reference of one and addFrameBuff result zero for all
inputs. Inspected `ApsCaptureAdapterImpl.addFrameAndProcessImage` closes its
image-category references after adding frames; return two is the separate
retain/addRef branch. `ImageBuffer.close` decrements mRef and leaves the shared
HardwareBuffer open when mHardwareBufferRef is nonzero.

The v2 worker now closes that app wrapper reference and its independent
HardwareBuffer owner after the final checked output for observed return-zero
inputs. It records before/after reference counts and closed state. Subsequent
audits confirm earlier inputs stay closed and are not closed twice. Other
add-frame return paths remain retained until destroy pending validation. Preview
metadata and small wrapper objects remain owned through this bounded test; this
does not establish a bounded-memory indefinite service.

| Mode / v2 job | First result ready | Between result-ready markers | Total helper including shutdown | Released RAW inputs per shot |
| --- | ---: | ---: | ---: | ---: |
| Photo / app_photo_job-051 | 9.04 s | 9.16 s | 23.40 s | 8 + 8 |
| Night / app_photo_job-052 | 12.12 s | 11.79 s | 29.77 s | 10 + 10 |
| 120× / app_photo_job-053 | 9.16 s | 8.27 s | 22.69 s | 7 + 7 |

These single-run helper timings are not shutter latency or stock-speed parity.
Review confirms one APS connect/init/uninit per pair and two distinct capture
identities, each with its own exact fresh decision/request. The second decision
handoff takes about 60.5–60.7 ms, versus 1.17–1.37 s including startup on the
first. Photo uses four RAW10 DOL pairs/AIS 8, Night five RAW16 DOL pairs/AIS 7,
and 120× seven RAW10 Hybrid RAW frames. Continuing collector-preview counts are
115/224, 171/299 and 85/170 respectively, with monotonic sensor timestamps and no
reuse of retained capture buffers. These pair tests do not exercise native GPU
imports; that remains the preceding single-shot harness evidence.

All six primary JPEGs and HDR gain maps decode, with correct rotation and local
capture time. Both Photo/Night captures report HDR success. The AI verifier now
requires an ordered encoder/UNet/decoder/blending/final-enhancement sequence for
each shot, separated by its result-ready marker; both 120× executions pass.
Second Night and 120× images were visually inspected privately. Quality parity
remains unverified without matched stock references. First/second JPEG SHA256:

| Mode | First | Second |
| --- | --- | --- |
| Photo | `artifact-188` | `artifact-189` |
| Night | `artifact-190` | `artifact-191` |
| 120× | `artifact-192` | `artifact-193` |

Cancellation `app_photo_job-054` occurred after the first
checked result, before a second RAW capture completed, with APS still resident.
It returned `photo cancelled` in 0.159 seconds, removed its cgroup, published no
job success and left DSP users/contexts zero. The following Night pair confirms
camera recovery. A completed private first-result JPEG remains diagnostic data;
it was not delivered as a successful cancelled job.

An earlier cancellation setup without an explicit focus point failed before its
target: `app_photo_job-055` selected main-sensor four-pair
DOL HDR with precollection four, but observed zero precollected frames after
39 preview requests. ApsRawCapture rejected it with `SAT processing requires
the inspected precollected capture`. No pixels were processed and DSP cleanup
passed. The lifecycle cancellation test was then run with the same explicit
focus request as the successful Photo tests. This does not resolve automatic
capture settling: investigate actual AF/AE/sensor-mode/ZSL readiness rather than
weakening the precollection check or silently substituting a different plan.
The failed job and successful cancellation are preserved in the private archive.

Java builds pass with fifteen list-owned resource-analysis warnings; owning
input lists close in finally, with early-closed frames handled idempotently.
Shell syntax, invalid flag/dependency checks and `git diff --check` pass. Tested
v2 jar checksum `artifact-194`;
collector is unchanged session-first-v1. Private helpers are `live-pair-v2`.
Installed camera, native Qt module and default lab binaries are unchanged.

Private artifacts:

| Archive | Bytes | SHA256 |
| --- | ---: | --- |
| aps-live-pair-source-v2.tar | 1,003,520 | `artifact-195` |
| aps-live-pair-review-v2.tar | 214,118,400 | `artifact-196` |
| aps-live-pair-retained-v1.tar | 345,876,480 | `artifact-197` |
| aps-live-pair-cancellation-v2.tar | 330,895,360 | `artifact-198` |
| aps-live-pair-integration-v2.tar | 1,916,702,720 | `artifact-199` |

The integration archive includes all three successful v2 pairs, helpers,
collector/jar, source and review scripts. The earlier v1 pair and the two
cancellation-related jobs are in their **nested** archives under the checkpoint
directory. Restore those separately if needed; preserve parent ownership and
restore data/local under /run/cam-hal. Proprietary runtime dependencies remain
in preceding archives. Before freeing their tmpfs duplicates, archives were
verified on phone and host and all candidates individually compared: preceding
session-first jobs 1,211 files/630,177,277 bytes; retained-input pair 934 files/
344,000,975 bytes; cancellation jobs 672 files/329,655,528 bytes. No images or
dumps were staged, committed or published.

Next: retain the HAL across shots and keep its preview/RAW history live, address
the no-focus precollection failure, and connect per-shot completion to the native
UI without waiting for final runtime shutdown. The bounded pair is evidence for
APS reuse, not the finished persistent camera service. Full mode/lens coverage,
matched quality, near-stock speed, video parity and the requested UI/manual
features remain unfinished.

Final checkpoint verification: integration archive hash and safe member paths
pass independently on the host. Its three v2 job trees were then individually
compared and pruned from tmpfs: 2,030 files, 1,234,732,197 bytes. All live-pair
RAW evidence is now archive-only; selected review files remain in the ignored
host output directory. MemAvailable is 9,481,376 KiB. DSP users/contexts are zero;
provider, allocator, bridge and desktop remain alive, with no photo-job cgroups
or sockets. Root ownership is correct, the staging area is empty, and the final
working tree passes `git diff --check`.

### Automatic capture focus lock (2026-10-17, experimental helpers)

The no-tap Photo failure above had continuous-picture AF mode 4 reporting
PASSIVE_FOCUSED (2), with converged AE/AWB, yet zero precollected frames. The
successful explicit-focus comparison reported FOCUSED_LOCKED (4). Both used
39 preview requests. The experimental collector now supports
`APS_LOCK_CAPTURE_AF=1`: retain continuous-picture AF and default AF/AE regions,
trigger the capture lock at frame 15, return the trigger to IDLE at frame 16,
and require FOCUSED_LOCKED before capture. Bounded adaptive settling also covers
passive scanning. No synthetic tap point is supplied.

The session-first helper defaults this on for automatic 1× Photo/Night only;
an explicit zero disables it for diagnostics. Explicit tap focus, other zooms
and the legacy path retain their existing behavior. A strict marker and Java
validation check mode 4, trigger IDLE, locked state and stable lens distance in
preview and every RAW frame. Precollection validation is unchanged. The current
collector's diagnostic text still says `Requested autofocus locked: point=0,0`
for automatic captures; this is not a requested ROI. The automatic marker,
absent focus-request.tsv and actual request metadata distinguish this path.

Five captures passed independent checks of default AF/AE regions, AF mode/state,
exact fresh decision/request matching, live preview and genuine precollection:

| Test / job | Result |
| --- | --- |
| Photo pair / app_photo_job-056 | Four RAW10 DOL pairs per shot, AIS 8, four precollected frames each; first result 9.43 s, next result 9.38 s later, total helper 24.25 s |
| Night pair / app_photo_job-057 | Five RAW16 DOL pairs per shot, AIS 7, five observed precollected frames for requested four; first result 10.72 s, next 10.86 s later, total 27.05 s |
| Native Photo / app_photo_job-058 | Default automatic lock with environment unset, four precollected frames, 238 GPU-imported processing frames / 235 rendered, saved output byte-identical, eight restored preview frames, helper 14.78 s |

All five used warmup 39; the fix did not merely extend the successful test's
warmup. Each pair used one APS initialization and released 8+8 or 10+10 RAW
inputs, respectively. HAL still closes and reopens between shots. Pair preview
counts were 116/240 and 131/260. These are bounded tests under the current lit
scene, not a claim about all focus distances or low light. Native processing is
still far too slow for stock shutter/shot-to-shot parity. The installed app
and default runtime binaries remain unchanged.

Collector auto-lock-v1 checksum
`artifact-200`.
Pair jar auto-lock-v1:
`artifact-201`.
Native jar auto-lock-v2 adds explicit result AF-mode validation:
`artifact-202`.
C++ and Java builds pass; Java reports 16 resource-analysis warnings. Shell
syntax, invalid option checks and diff whitespace checks pass. Phone remains
reachable, provider/bridge running, DSP users/contexts zero; no reboot needed.

Next: preserve HAL and preview/RAW history between captures, resume continuous
AF after each capture lock, and deliver per-shot completion to the native UI
before runtime shutdown. Full stock quality, mode coverage and speed remain
unverified/unimplemented as described above. Photos and dumps remain private
under ignored output directories, never staged or published.

All five primary JPEGs and embedded HDR gain maps decode privately; rotation
90° and local capture time validate. Quality parity still needs matched stock
references. Private review scripts and summary JSON retain individual hashes.

| Private automatic-focus checkpoint | Bytes | SHA256 |
| --- | ---: | --- |
| aps-auto-lock-source-v2.tar | 1,013,760 | `artifact-203` |
| aps-auto-lock-pair-review-v1.tar | 152,401,920 | `artifact-204` |
| aps-auto-lock-native-review-v2.tar | 53,729,280 | `artifact-205` |
| aps-auto-lock-integration-v2.tar | 1,126,625,280 | `artifact-206` |

Integration includes the three complete job trees (five captures), v1/v2
helpers/jars, collector, native harness and source/review scripts. Runtime and
Qt/GPU binaries are dependencies in preceding checkpoints. Restoring job data
requires the `/run/cam-hal` prefix; preserve parent ownership.

Checkpoint verification completed on host and phone (2,211 archive entries).
After comparing every candidate with the archive, 2,131 duplicate tmpfs files
(1,114,324,471 bytes) were removed. RAW evidence is now archive-only; private
review files remain on the host. MemAvailable recovered to 9,484,164 KiB. Desktop,
allocator, provider and production bridge remain alive, DSP users/contexts zero,
and no photo-job cgroups or test processes remain. Unowned diagnostic handoff
socket paths were identified separately from the listening production socket.

### Retained hardware session across two captures (2026-10-17)

`APS_HAL_PAIR=1` now keeps the configured HAL and its buffer pools as well as
APS alive across the bounded live pair. It requires session-first/live-pair
mode, excludes native preview sockets and explicit tap focus, and remains an
experimental helper path. The installed camera is unchanged. The collector
compares the entire reconstructed stream configuration with the first graph,
skips the second open/configure/allocation, drains its bounded live requests
and releases retained buffers only after the helper verifies APS's completed
result and zero remaining input-wrapper references. Rejected preparation
preview buffers have no valid pixels, but their ownership is now tracked for
release too. One collector timeout covers both shots (80 s).

RAW manifest version 6 and preview version 7 add `frame_base`. Warmup/count
remain bounded per capture; filenames, request submission and reconstructed
CaptureResults use the real increasing HAL frame numbers. Callback acceptance
and completion bounds move forward after draining the first shot, so a late
old frame cannot be mistaken for a new result. The second shot still obtains
fresh APS decisions and eight feedback preview frames. It is not an indefinitely
running service or a retained rolling preview history yet.

The first Photo pair (v1, app_photo_job-059) succeeded.
An early autofocus-resume experiment then crashed the stock provider during the
first Night shot (v2, app_photo_job-060). Service logs
confirm SIGSEGV at [local time]; the job reported status 137 because the lab namespace
was killed after its provider died. No kernel OOM evidence was found. The
watchdog restarted the lab; desktop/SSH remained running. No core was available
(core limit zero; no systemd journal in this initramfs boot). Private prior-service
and kernel logs were preserved. This used the ninth watchdog run; the recovered
lab is on run ten, the last automatic attempt in start-native-camera.sh.

The failure occurred after the new AF CANCEL request at live-preview startup,
before any second capture or APS RAW processing. This timing suggests the early
Night transition, but without a backtrace it does not prove the precise cause.
V3 defers CAF cancellation until after the first checked APS result/input-release
barrier, at the first request of the next shot; the next request restores IDLE,
and the later START/IDLE sequence relocks for capture. Actual result metadata
at offset eight must show AF unlocked, and the subsequent RAW must be locked.
Photo and Night both pass this check with unchanged default AF/AE regions.
CAF remains locked during first-shot processing in this transitional path.

Independent final v3 review confirms exactly one HAL open/configure/allocation/
close and one APS connect/init/uninit per pair. The second frame base immediately
follows the last first-shot live-preview frame, and all released buffer IDs match
the retained set. Actual RAW buffer reuse occurs only after that release. Fresh
sensor timestamps and exact decision/request matching pass for all six captures.

| Mode / final job | First result ready | Between result-ready markers | Total helper including shutdown | Second frame base |
| --- | ---: | ---: | ---: | ---: |
| Photo / app_photo_job-061 | 9.42 s | 6.98 s | 21.71 s | 176 |
| Night / app_photo_job-062 | 10.45 s | 8.04 s | 23.95 s | 184 |
| 120× / app_photo_job-063 | 9.77 s | 6.36 s | 21.39 s | 162 |

These are single-run lab result timings, not shutter latency or matched benchmark
claims. Earlier automatic Photo/Night pairs took 9.38/10.86 s between results;
the earlier explicit-focus live pair's 120× interval was 8.27 s. Setup overhead
is reduced, but this remains far from stock speed. All shots used warmup 39,
with Photo four RAW10 DOL pairs/AIS 8, Night five RAW16 DOL pairs/AIS 7, and 120×
seven Hybrid RAW frames. Precollected counts were 4/5/7. Both 120× executions
passed the ordered stock encoder/UNet/decoder/blending/final-enhancement checks;
Photo/Night each reported two HDR successes. Per-shot RAW input release counts
were 8+8, 10+10 and 7+7. Preview counts were 121/243, 128/214 and 104/181. These
pair tests do not exercise the native GPU renderer.

Cancellation app_photo_job-064 interrupted the second
capture while both HAL/APS remained open. It returned `photo cancelled` in
0.125 s, removed the job cgroup, published no job success and left zero DSP users/
contexts. The final Photo pair subsequently confirms recovery. A completed first
JPEG in the cancelled private job is diagnostic evidence, not a successful reply.

V3 collector checksum
`artifact-207`.
Jar (same Java build across v1–v3):
`artifact-208`.
C++/Java builds, shell syntax, invalid HAL-pair flag/dependency/focus rejection,
and whitespace checks pass. Java retains 16 resource-analysis warnings. Initial
v1/v2 evidence is in aps-hal-pair-initial-v2.tar, 643,358,720 bytes,
checksum `artifact-209`.
It was verified on host and phone before pruning 912 duplicate tmpfs files /
631,100,121 bytes. Private review archive aps-hal-pair-review-v3.tar is
211,507,200 bytes, checksum
`artifact-210`.

Next: a persistent service with live preview/history between arbitrary shutters,
per-shot native completion before teardown, and measured processing/latency
improvements. Full stock feature/quality parity, remaining modes/lenses/video,
fractional zoom UI and optional manual/RAW remain unfinished. No test photos,
dumps or proprietary artifacts were staged, committed or published.

All six v3 primary JPEGs and embedded HDR gain maps decode on the host; expected
90°/270° orientation and local capture time checks pass. This establishes valid
outputs, not matched stock image-quality parity. SHA256 values are retained in
the private review summary.

| Final hardware-session checkpoint | Bytes | SHA256 |
| --- | ---: | --- |
| aps-hal-pair-source-v3.tar | 1,024,000 | `artifact-211` |
| aps-hal-pair-integration-v3.tar | 2,052,024,320 | `artifact-212` |

The integration archive includes all three v3 pairs and cancellation, source,
helpers, collector/jar and review scripts. Initial v1 success/v2 failure plus
pre-restart service/kernel evidence live inside the nested
`aps-hal-pair-initial-v2.tar`; extract that separately when needed. Android
runtime and native GPU dependencies remain in previous checkpoints. Preserve
parent ownership; job data needs the `/run/cam-hal` prefix on restore.

Final verification: integration hash and member paths pass on the host (2,385
entries). All 2,302 remaining job files (1,402,926,238 bytes) were individually
compared with the archive before their tmpfs duplicates were pruned. Current
HAL-pair RAW evidence is archive-only; selected review files remain private on
the host. MemAvailable recovered to 9,514,984 KiB; DSP users/contexts are zero,
no test processes or photo-job cgroups remain, and desktop 715 / allocator 27284 /
provider 27287 / bridge 27292 are alive. Root ownership is correct, staging is
empty, and the final working tree passes `git diff --check`.

### Native photo delivery before APS teardown (2026-10-17)

The experimental native path now separates a checked photo from runtime shutdown.
`OMARCHY_CAMERA_APS_EARLY_RESULT=1` with live preview enables newline-delimited
`photo`, `closed`, and `error` supervisor events. Java publishes the result barrier
only after processing/output validation and capture-input release. The shared
`aps_result_check.py` validates processing evidence before delivery, including
ordered stock AI execution and Night HDR success. The native client checks job,
mode, focus, fixed output path, size and SHA256, delivers exactly once, and checks
that final completion identifies the same image. StillWriter saves while GPU
preview continues. Closing after a delivered photo preserves it without emitting
a contradictory photo-failed signal. Existing one-result delivery also passes.

This is an opt-in lab implementation, not production deployment or persistent
shutter readiness. The camera still reports capturing until teardown and preview
restoration; a second independent shutter must wait. Pair reuse from the previous
checkpoint remains a bounded two-shot experiment, not an arbitrary native capture
service. Neither path approaches stock latency yet.

| Native test | Helper including shutdown | Delivery before supervisor close | Preview restored after save | Processing frames / GPU drawn |
| --- | ---: | ---: | ---: | ---: |
| Photo | 14.96 s | 5.22 s | 6.84 s | 231 / 228 |
| Photo repeat | 14.51 s | 5.14 s | 6.67 s | 200 / 198 |
| Night under debugger | 15.42 s | 5.32 s | 6.95 s | 215 / 214 |
| 120× AI | 14.08 s | 5.37 s | 7.23 s | 175 / 174 |
| Night retry, debugger disconnected | 16.52 s | 5.37 s | 7.11 s | 253 / 250 |
| Legacy delivery compatibility | 14.76 s | n/a | n/a | 246 / 243 |

These are individual hardware runs, not matched stock benchmarks. All five early
successes save while state is capturing and pending is zero, with 84–107 further
processing-preview frames after saving. Independent review confirms fresh RAW
sensor timestamps after the exact live APS decision, same-session capture, and
no retained capture buffers reused by live preview. Primary JPEGs and HDR gain
maps from those five tests decode with correct orientation/local capture time.
AI evidence checks actual stock encoder, UNet, decoder, blend and enhancement;
image-quality parity still requires matched stock comparisons.

Cancellation app_photo_job-065 saved a checked image,
then closed the camera during cleanup. All eight capture-input wrappers were
released, the job cgroup disappeared, no overall job completion was claimed,
and the native app ended off with pending zero and the photo preserved. The
legacy compatibility capture app_photo_job-066 then
succeeded with 246 processing-preview frames / 243 GPU draws, showing recovery.

**Night provider crash remains unresolved.** Job
app_photo_job-067 crashed the provider with SIGSEGV at
[local time] during first-shot live-preview startup, after RAW capture and before
APS output. This occurred without the early AF CANCEL experiment, so deferring
CAF cancellation is not a complete fix or explanation. The lab exited with
status 137 after provider death; no photo was delivered. Private service/kernel
logs are retained. LLDB attached successfully to the replacement provider, but
subsequent Night and AI runs passed; the saved debugger transcript contains no
crash stack. Idle tunnel disconnection detached the debugger before Night retry.
No debugger remains attached. Two other attempts hit the existing 8 GiB memory
floor before capture because private RAW evidence occupied tmpfs; those are
resource-guard rejections, not provider crashes. Archive-verified duplicate RAW
removal allowed the successful retries.

The automatic startup loop exhausted its tenth attempt on the Night failure.
Only the camera lab was restarted manually: unshare parent 6785, lab 6802,
provider 6969; desktop 715 and the phone's boot stayed intact. This manually
started lab has no automatic restart loop. If the provider fails again, preserve
current /run/cam-hal-logs before restarting just the lab. Do not start a second
lab over the live one. No phone reboot, movement or lighting change is needed.

Build identities: collector remains hal-pair-v3,
`artifact-207`;
early-result Java jar is
`artifact-213`;
full native module is
`artifact-214`.
Java/full Qt builds pass (16 existing Java resource-analysis warnings), along
with shared-validator rejection checks and shell/whitespace checks. Every helper
deployment must now include `aps_result_check.py` beside the supervisor and SDK
script. Installed camera app files remain unchanged; private hidden-renderer
harnesses are in native-early-result-v1 on the phone.

Private initial evidence is aps-early-result-initial-v1.tar (661,698,560 bytes,
checksum `artifact-215`),
including failed-Night logs and the first two Photo runs. Night-under-debugger
RAW is in aps-early-nightdebug-v1.tar (303,841,280 bytes,
checksum `artifact-216`).
Both were verified on host and phone before removing their individually compared
tmpfs duplicates (635,113,912 and 302,962,432 bytes respectively). These RAW jobs
are archive-only. Review archives and summaries remain private under out/aps-sdk.
No images, dumps or proprietary binaries were staged, committed or published.

Next work remains a persistent HAL/APS native service with rolling preview
history and independent per-shot delivery, plus diagnosis of the intermittent
Night transition crash. Remaining stock modes/lenses/video, quality comparisons,
smooth fractional zoom, manual/RAW and production packaging remain unfinished.

Legacy and cancellation JPEGs/gain maps also decode with correct 90° EXIF and
recorded local capture time (seven reviewed outputs total). Private inspection
summary: early-result-inspection-v1/summary.json. The checkpoint contains the
full private native module/source/harness, updated helpers and Java jar, current
RAW jobs, review scripts, recovery notes, and nested initial/Night-debug archives.
The previous Android runtime and GPU dependencies are still needed for restore.

| Early-result checkpoint | Bytes | SHA256 |
| --- | ---: | --- |
| aps-early-result-source-v1.tar | 1,034,240 | `artifact-217` |
| aps-early-result-integration-v1.tar | 1,821,532,160 | `artifact-218` |

Final checkpoint validation passes on host and phone: 1,811 archive entries,
exact byte count/SHA256, safe member paths, and matching collector/Java/native
module identities. All 1,629 remaining job files (796,385,674 bytes) were compared
individually with the archive before removing their tmpfs duplicates. Current
RAW evidence is now archive-only. The inactive private handoff socket was removed
after checking it had no bound listener; the production camera socket remains.
Final MemAvailable is 9,425,600 KiB, DSP users/contexts are zero, no capture-job
cgroups remain, and desktop 715 / provider 6969 / bridge 6974 are alive. No reboot
occurred. Root ownership is correct, staging is empty and `git diff --check`
passes. Full feature/quality parity and near-stock shutter speed remain open.

### Command-driven reusable HAL/APS session (2026-10-17)

`APS_SESSION_CONTROL=1` replaces the fixed pair limit with an externally driven
capture loop. This remains a private helper experiment: it is not yet connected
to the native shutter or GPU preview socket. It requires session-first/shared
worker/live-preview capture, JPEG output, fixed mode/lens/zoom, and no explicit
touch-focus override. Pair mode and early single-result mode remain separate.
The single-job native supervisor rejects this mode because it cannot represent
multiple independent shutters yet.

After each checked result, aps-session-control.py publishes `ready-N.json` in the
private job directory. The caller atomically supplies a version-1 marker at
`capture-(N+1)` or `close-session`. Every capture uses fresh live APS decisions,
real increasing frame numbers, and a new timestamp; HAL configuration/pools and
the APS client remain open. Subsequent diagnostic directories are `.shot-N.raw`
and `.shot-N.processed`. The helper rejects conflicting commands, invalid result
markers, missing execution evidence, and any capture input still owned by stock.
Only after this barrier can the collector drain preview, recycle the exact held
buffer set, and start the next capture. Closing runs one normal APS/HAL teardown.
The caller owns a cgroup containing all session descendants for cancellation.

Java now discards released RAW wrapper records per capture and closes/removes
follow-up preview/input owners after use, rather than retaining an ever-growing
list until final shutdown. The first capture's metadata remains a bounded
compatibility reference; no first-shot RAW AHB owners stay open. This does not
prove indefinite memory stability: production still needs rolling frame history,
preview between independently requested captures through the native GPU socket,
bounded diagnostic/storage retention, and longer resource/thermal tests.

The experiment intentionally retains all per-shot RAW/metadata files and has
60-second command-idle and 240-second helper limits (the test caller limits its
whole run to 150 seconds). It is not an indefinitely running production service.
It starts the first capture immediately; prewarming before the first native
shutter, mode/zoom/lens changes, and removing repeated capture warmup are pending.
The capture loop itself has no fixed two-shot or three-shot count.

Three independent shutter requests passed in each of Photo, Night and 120× AI.
The test waits five seconds after the first result, seven after the second, and
five after the third before explicitly closing. It checks that the next RAW
directory does not exist before requesting that capture. Each mode has exactly
one HAL open/configure/allocation/close and one APS connect/init/uninit/destroy.
Independent review verifies fresh decisions and RAW timestamps, unchanged session
metadata, actual RAW buffer reuse, no retained buffer reused for live preview,
and current-shot-only wrapper release records. Photo/Night independently pass
CAF unlock/relock, locked RAW metadata, unchanged default AF/AE regions, and
observed precollection checks. All three AI captures pass the ordered stock
encoder/UNet/decoder/blending/enhancement verifier; deleting one model execution
from the evidence is correctly rejected.

| Mode | First result from helper launch | Second result from shutter command | Third result from shutter command | Whole run including deliberate idle and shutdown |
| --- | ---: | ---: | ---: | ---: |
| Photo | 9.43 s | 8.24 s | 7.93 s | 48.10 s |
| 120× AI | 9.19 s | 6.33 s | 6.39 s | 44.74 s |
| Night | 10.83 s | 8.82 s | 8.76 s | 51.54 s |

These are individual lab measurements under the existing lights-on scene, not
stock-speed or image-quality comparisons. Follow-up captures still repeat camera
warmup/preparation and take seconds to process. There is no near-instant native
shutter claim. No new provider crash occurred; the earlier intermittent Night
transition crash remains unresolved, and these passes do not establish a fix.

The 120× collector/ART PIDs stayed 24224/24545 throughout; idle FD counts were
227/82 after every shot. ART RSS at those idle checkpoints was 470096, 451764,
and 404972 KiB. Night PIDs stayed 26342/26653, idle FDs 391/132; ART RSS was
769076, 774188, and 776016 KiB. Stable identities were independently checked.
The first Photo test's process-name sampler missed linker-hosted processes; its
one-session evidence comes from HAL/APS lifecycle logs and actual buffer reuse,
not those empty process samples. The sampler was corrected before AI/Night.

Idle cancellation app_photo_job-068 stopped the session
in 0.655 seconds after one checked image. Eight inputs were released, the cgroup
was removed, the output hash stayed valid, and no whole-job completion marker
was claimed. DSP users/contexts returned to zero. The subsequent three Night
captures prove recovery. Desktop/provider remained on the same boot.

Build identities: cam-aps-burst-session-control-v1 checksum
`artifact-219`;
aps-sdk-probe-session-control-v1.jar checksum
`artifact-220`.
C++ and Java builds pass (18 Java resource-analysis warnings). Python syntax,
shell syntax, invalid control-mode/dependency rejection, and whitespace checks
pass. Deployment must include both aps-session-control.py and aps_result_check.py.
The auxiliary allocator's control-mode timeout now matches the 240-second worker
limit; other modes retain their previous timeout. No installed app files changed.

Private full evidence archives, separately retained on host and phone:

| Artifact | Bytes | SHA256 |
| --- | ---: | --- |
| aps-session-control-common-v1.tar | 523,008,000 | `artifact-221` |
| aps-session-control-ai120-v1.tar | 431,831,040 | `artifact-222` |
| aps-session-control-night-v1.tar | 894,576,640 | `artifact-223` |
| aps-session-control-cancel-v1.tar | 172,400,640 | `artifact-224` |

The Photo and AI archives were verified before pruning 1,408 / 520,319,882 bytes
and 564 / 430,661,078 bytes of duplicate tmpfs files respectively. Their RAW
artifacts are archive-only. All six Photo/AI JPEGs and embedded HDR gain maps,
and the cancellation JPEG/gain map, decode with correct local capture time and
orientation. None of this establishes matched stock image-quality parity.

Next: attach the reusable session to native preview and separate shutter/result
identities, start it before capture, maintain rolling history, and reduce capture
preparation/processing delay. The earlier Night crash investigation and the full
remaining stock feature/lens/video/quality/UI scope remain open. All pictures,
RAW dumps and proprietary runtime artifacts stay in ignored private directories;
no staging, committing or publishing occurred.

Final Night JPEG/gain-map decoding also passes (ten outputs total, including
cancellation), with correct orientation and local capture timestamps. All four
archives match on host and phone. Night/cancellation pruning compared every
candidate before removing 976 / 892,670,430 bytes and 467 / 171,537,041 bytes of
tmpfs duplicates. All current session-control RAW evidence is archive-only.
Final MemAvailable is 9,291,012 KiB, DSP users/contexts are zero, no capture cgroups
or private preview listeners remain, and desktop 715 / provider 6969 / bridge
6974 are alive. No reboot or installed-app change occurred. The manually started
camera lab still lacks the exhausted startup loop's automatic recovery.

Source checkpoint aps-session-control-source-v1.tar: 1,044,480 bytes, checksum
`artifact-225`.
The support checkpoint below references the four separate full evidence archives
through session-control-evidence-v1.json; it does not duplicate their RAW contents.
Previous Android runtime, GPU and native preview artifacts are still required.

Support checkpoint aps-session-control-support-v1.tar: 1,966,080 bytes, checksum
`artifact-226`.
Host/phone hash, safe member paths and collector/Java identities pass. Keep this
support archive together with the four evidence archives listed above; source
is nested inside support, while RAW remains in those separate evidence archives.
The final working tree passes `git diff --check`; staging is empty.

### Native multi-shutter session and persistent preview connection (2026-10-17)

The native experimental path now uses the reusable HAL/APS loop through
`OMARCHY_CAMERA_APS_SESSION=1` with live preview. StockApsJob keeps its supervisor
process and preview socket alive, sends numbered capture/close commands over
stdin, and validates numbered photo/closed events on stdout. Each photo has a
fixed expected path, size/hash, job/mode/focus identity and capture number.
Duplicate/out-of-order events fail. StillWriter saves each checked stock JPEG;
the backend returns to preview readiness while APS remains initialized. A later
native shutter reuses that same job/session rather than reopening the stack.
The first shutter still starts the stack; this is not prewarmed capture yet.

The supervisor's `--session-control --stream-results` path reads bounded JSON
commands, rejects skipped/duplicate capture identities or commands during an
outstanding capture, and treats caller EOF without close as failure. Normal
close verifies the helper's final capture count and the last delivered JPEG.
Existing single-result and early-result modes remain separate. The private
command-protocol check passes eight cases: next, close, skipped number, queued
second command before result, boolean number, extra fields, caller EOF and
malformed JSON. The existing cgroup owns cancellation of all descendants.

GPU buffer ownership required an additional change. ApsPreviewSocket now belongs
to the HAL session rather than one keepPreview call. It sends layout/FDs once
and preserves its renderer leases between shots. At each capture transition,
only nonleased buffers enter the HAL free lists. Leased preview buffers remain
held across warmup/capture and are recycled after an actual native RELEASE.
The same native FD map/generation and increasing sequence/timestamps survive
subsequent captures. Per-shot native-leases.tsv and preserved-native-leases.tsv
record this ownership boundary; the independent audit confirms no observed
live-preview HAL buffer completion occurred inside an outstanding lease interval,
and preserved/released sets are disjoint. The maximum native lease count stays
four. This validates the existing renderer lease contract, not a new GPU fence
implementation or unlimited-duration resource guarantee.

Full hidden Qt/GPU tests saved three independently requested photos in each of
Photo, 120× AI and Night modes. All nine saved files match the corresponding APS
JPEG bytes exactly. Each test has one HAL open/configuration/allocation/close,
one APS initialization/destruction, and exactly one native preview connection.
Fresh decisions, increasing RAW timestamps, autofocus/default regions and
precollection checks pass. Each 120× image passes the ordered real stock AI
encoder, UNet, decoder, blend and final-enhancement checks. These use the existing
lights-on scene and do not establish matched stock quality or dark-scene parity.

| Native mode | Processing-preview frames by third save | GPU draws by third save | Idle frames before shutters 2 / 3 | Helper duration including waits and close |
| --- | ---: | ---: | ---: | ---: |
| Photo | 416 | 412 | 42 / 44 | 36.30 s |
| 120× AI | 235 | 235 | 35 / 36 | 31.88 s |
| Night | 493 | 490 | 40 / 45 | 41.21 s |

These are individual integration runs, not stock-speed benchmarks. Preview
updates during RAW preparation still pause; the connection and last image remain
valid while the same graph collects the next capture. Warmup is still 39 frames
for each tested shutter. Rolling history and shorter preparation/processing are
needed for near-instant capture. The native next-shutter readiness improvement
removes per-shot teardown/reopen, not the multi-second RAW/processing cost.

After the third AI photo, changing zoom to 119.9× gracefully closed the resident
session, reopened ordinary preview with the new setting, rendered another 30
preview frames, and closed with pending zero. The extra teardown preview adds
102 GPU draws beyond the 235 photo-processing draws in the table. Settings
changes during a capture are retained and handled after its checked result.
Mode/focus/flash setters also request session closure when incompatible with the
current fixed settings, but those transitions have not all received equivalent
hardware tests. Pinned focus uses the existing single-capture path. Rotation
changes discovered on the next shutter currently reject that request and restart
preview; smooth rotation handling remains unfinished.

Cancellation test app_photo_job-069 closes the native
camera after eight processing-preview frames of its second shutter. The first
JPEG remains saved and byte-identical, the second capture produces no checked
result, cancellation is reported once, and the UI ends off with pending zero.
The job cgroup disappears and DSP users/contexts return to zero. Subsequent three
Night captures pass, proving recovery. No new provider crash occurred; the
previous intermittent Night transition crash remains unresolved.

The source/build remain private opt-in integration, not installed-app deployment.
The initial 8 GiB floor, diagnostic RAW retention, command idle timeout and
bounded helper/supervisor lifetimes are still lab constraints. Preview caches
remain bounded to 128 distinct FDs; Night's three-shot run used 21 distinct FDs
(maximum buffer ID 63). Explicit pool-size negotiation and longer variable-focus
sessions remain necessary before claiming indefinite native-session support.
Manual/RAW, remaining lenses/modes/video, stock quality comparisons, zoom UI and
production packaging retain their original scope and are not completed here.

Build identities:

- Collector cam-aps-burst-native-session-v1:
  `artifact-227`.
- Complete Qt module native-session-v1/imports/OmarchyCamera/libomarchycamera.so:
  `artifact-228`.
- Java unchanged from session-control-v1:
  `artifact-220`.

C++ collector and full on-phone Qt builds pass, as do Python/shell syntax,
protocol rejection cases and whitespace checks. Private helpers live in
native-session-helpers-v1 and hidden harnesses/module in native-session-v1.
No installed app, kernel or desktop configuration was changed.

| Private full evidence archive | Bytes | SHA256 |
| --- | ---: | --- |
| aps-native-session-common-v1.tar | 542,750,720 | `artifact-229` |
| aps-native-session-ai120-v1.tar | 435,804,160 | `artifact-230` |
| aps-native-session-cancel-v1.tar | 338,974,720 | `artifact-231` |
| aps-native-session-night-v1.tar | 920,606,720 | `artifact-232` |

Photo/AI/cancellation archives were verified on host and phone before pruning
1,415 / 520,597,869 bytes, 571 / 430,619,546 bytes, and 653 / 330,938,086 bytes
of individually compared tmpfs duplicates. These RAW jobs are archive-only.
All seven corresponding JPEGs and HDR gain maps decode with correct orientation
and local capture time. Test images/dumps remain ignored and private; staging,
committing and publishing were not performed.

Night's three JPEGs/gain maps also decode correctly (ten reviewed outputs total).
Its 983 duplicate tmpfs files / 899,695,591 bytes were individually compared with
the verified archive before removal. All native-session RAW evidence is now
archive-only. Final MemAvailable is 9,325,272 KiB, DSP users/contexts are zero,
no photo-job cgroups remain, and desktop 715 / provider 6969 / bridge 6974 remain
alive. The unbound private handoff socket was removed; the production listener
was preserved. No reboot occurred. The manually started lab still requires
manual recovery if the unresolved provider crash recurs.

Source checkpoint aps-native-session-source-v1.tar: 1,054,720 bytes, checksum
`artifact-233`.
The support checkpoint includes the complete native module/source/harness,
updated collector/helpers, unchanged Java worker, review/protocol checks and
inspection summaries. The four full evidence archives remain separate and are
referenced by native-session-evidence-v1.json. Previous Android/GPU runtime
checkpoints are still required for restoration.

Support checkpoint aps-native-session-support-v1.tar: 52,367,360 bytes, checksum
`artifact-234`.
Host and phone checksums match. All 98 member paths and collector/Java/Qt module
identities pass validation. Keep the four separate full evidence archives with
this support archive. Source is nested in support. Final whitespace checks pass
and staging is empty. Full feature/quality parity and stock capture speed remain
unproven and unfinished; the goal remains active.

### Preview during capture preparation (2026-10-17)

The private native APS path now renders fence-ready preparation frames before
RAW export, as well as during subsequent stock processing. PreparationPreview
in cam-aps-burst.cpp runs alongside autofocus/decision/capture waits, copies
completed callback records under their lock, and owns the preview socket until
it joins before keepPreview. The same socket, frame sequence, cached descriptors
and maximum four outstanding display leases survive this handoff and later
shutters. Rejected preparation buffers and RAW/DOL buffers are never displayed.

Display release during preparation does not relinquish capture ownership: all
those buffers remain retained for the stock decision and diagnostic exports.
After export, keepPreview may recycle buffers returned by the display; the
between-shot transition still preserves every outstanding display lease.
preparation-native-leases.tsv and preparation-preview-timing.tsv record the
additional delivery phase. Destructor cleanup joins the publisher on ordinary
error returns; cancellation still terminates the entire supervised job cgroup.
This retains the existing renderer retirement contract, not an explicit new
GPU completion-fence implementation.

The private APS OPENED packet declares the fixed preview pool in i[5]. Native
StockApsJob validates 1..1024 declared buffers and bounds both IDs and cached
descriptors to that allocation. Zero retains the older collector's original
limits (IDs through 1024, at most 128 distinct cached descriptors). The ordinary
camera bridge's OPENED JPEG-width field is separate and unchanged. Actual Photo
and Night pools have 153 buffers, exceeding the old cache bound; AI's pool has
71. This removes a latent failure during longer autofocus preparation without
making the cache unbounded.

All three modes completed three native shutters with one HAL configuration,
one APS initialization and one preview connection. Every shot still performs
39 preparation requests. The numbers below measure first native publish from
preview request submission, not from the UI shutter press or app launch.

| Mode | Preparation frames displayed per shot | First publish: first / subsequent shots | First publish before RAW export |
| --- | ---: | --- | --- |
| Photo | 39 | 354 / 153 / 153 ms | 3.70 / 2.23 / 2.30 s |
| 120× AI | 38 | 490 / 162 / 156 ms | 3.56 / 2.56 / 2.54 s |
| Night | 38 | 319 / 144 / 140 ms | 4.26 / 3.27 / 3.36 s |

The nine-shot renderer reports 538 / 366 / 595 GPU draws during capture for
Photo / AI / Night. Helper runtimes, including deliberate idle intervals and
closure, are 36.84 / 32.82 / 41.40 seconds. These are responsiveness checks, not
evidence of near-stock shutter or processing latency. No new frames arrive while
the HAL has exhausted submitted preview requests during the initial APS decision
wait; RAW preparation/export can also leave gaps. Moving initialization ahead of
the first shutter and keeping fresh rolling capture history remain necessary.

Independent review checks fresh per-shot decisions, capture timestamps, focus
and precollection where applicable, input wrapper release, one HAL/APS lifetime,
and the combined preparation/live lease timeline. No observed buffer completion
overlaps its display lease; at most four leases remain outstanding. The tests
used 63 distinct native buffer IDs. A separate test of the actual C++ receiver
passes 160 declared descriptors, accepts legacy high IDs within its 128-cache
bound, and rejects an out-of-pool ID, a 129th legacy descriptor, an oversized pool
and a negative pool. This protocol test does not substitute for a long hardware
autofocus test reaching all 153 pool buffers.

Cancellation app_photo_job-070 occurs during the second
shot's preparation, after eight capture-state preview callbacks. Its second HAL
session-reuse/preparation-start markers exist, but no second RAW submission or
complete manifest exists. The first saved JPEG is preserved, one cancellation
is acknowledged, pending returns to zero, the job cgroup disappears, and DSP
users/contexts return to zero. Three subsequent Night photos pass. The previously
observed intermittent Night transition crash remains unresolved; no new provider
crash occurred in these tests.

All ten saved JPEGs and their HDR gain maps decode, with requested orientation
and capture timezone. All three 120× captures pass the stock AI execution
checks; removing one UNet execution from the evidence is rejected. These checks
prove neither matched stock image quality nor full feature parity. Images and
archives remain private and ignored; no staging, commits or publishing occurred.

Private runtime paths are preparation-preview-v1, preparation-preview-helpers-v1
and cam-aps-burst-preparation-preview-v1 under the existing lab. Collector checksum
`artifact-235`.
Final native Qt module checksum
`artifact-236`.
Photo/AI used the earlier module
`artifact-237`;
the final module restores legacy undeclared-pool ID compatibility and was tested
by cancellation, Night and the six receiver cases. Both binaries are retained.
Java remains aps-sdk-probe-session-control-v1.jar with checksum
`artifact-220`.
The installed app, production camera service and kernel were not replaced.

| Private full evidence archive | Bytes | SHA256 |
| --- | ---: | --- |
| aps-preparation-preview-common-v1.tar | 543,764,480 | `artifact-238` |
| aps-preparation-preview-ai120-v1.tar | 436,234,240 | `artifact-239` |
| aps-preparation-preview-cancel-v1.tar | 183,654,400 | `artifact-240` |
| aps-preparation-preview-night-v1.tar | 921,282,560 | `artifact-241` |

The full goal remains active: stock-quality comparisons, near-instant shutter,
prewarming/rolling capture, all lenses/modes/video, zoom controls, manual/RAW,
production lifecycle and packaging remain unfinished. This change improves the
native preview path needed by that work and does not replace stock algorithms.

Recovery checkpoint aps-preparation-preview-support-v1.tar is 53,964,800 bytes,
checksum `artifact-242`.
Host/phone hashes match; it includes both Qt builds, current native source,
collector, unchanged Java worker, helpers, receiver tests and validation reports.
The nested source checkpoint aps-preparation-preview-source-v1.tar is 1,054,720
bytes, checksum `artifact-243`.
Keep the four full evidence archives separately, as recorded in
preparation-preview-evidence-v1.json, plus the earlier stock Android/GPU runtime
checkpoints. All four job trees are now archive-only after bytewise comparison:
Photo 1,422 files / 521,474,611 bytes; AI 578 / 431,044,948; cancellation 494 /
175,983,830; Night 990 / 900,318,334. The saved native photos remain private.

Final health: desktop 715, provider 6969 and production bridge 6974 remain alive;
DSP open_users/contexts are zero, no photo-job cgroups remain, MemAvailable is
9,334,428 KiB, and /root plus /root/.ssh ownership remains 0:0. No reboot occurred.
The manually started camera lab still needs manual recovery if its unresolved
provider crash recurs. The new code remains a private opt-in prototype.

### Initialize stock APS without startup images (2026-10-17)

APS_OVERLAP_INIT=1 now separates stock algorithm initialization from the first
capture decision. It requires the existing shared, refreshed, session-first
capture path. After configuring and allocating the real HAL graph, the collector
publishes initialization-ready and an initialization directory containing only
session/static metadata, before submitting its first preview request. The helper
starts ART/APS at that boundary while the collector performs autofocus warmup.

ApsProcessProbe imports the configuration and calls stock command 4 without any
AHardwareBuffer image input. It explicitly loads aps-worker-loader.so first:
the old image importer had implicitly loaded the metadata JNI entry points too.
The first decision then waits for decision-preview-ready, verifies matching
session metadata, imports exactly eight fresh 640x480 YUV frames, and establishes
its dimensions/timestamp from those real inputs. Those focused frames, their
stock decisions and matched RAW inputs retain all existing validation. No dummy
image, startup decision, artificial capture identity or recreated processing
algorithm is used. Later shutters reuse the same HAL and APS session as before.
The unset/zero flag retains the previous initialization sequence.

Final private paths are overlap-init-v3, overlap-init-helpers-v3,
cam-aps-burst-overlap-init-v3 and aps-sdk-probe-overlap-init-v3.jar. Collector
checksum `artifact-244`;
Java checksum `artifact-245`.
The native Qt module is unchanged from preparation-preview's final build,
checksum `artifact-236`.
The collector was built in overlap-init-client-v2; v3 fixes the Java loader
dependency without changing that binary. C++ and Java builds pass, with the same
18 Java resource-analysis warnings as the earlier baseline. Shell syntax and
whitespace checks pass; invalid overlap/session combinations exit before camera
actions. No installed app, production helper or kernel was replaced.

Photo, 120× AI and Night each pass three native shutters, one HAL/APS lifetime,
one preview connection, fresh decisions/RAW identities, input-release barriers,
and preparation/live lease checks. Each shot still has 39 preparation requests;
Photo uses four DOL RAW frames/eight inputs, AI seven Hybrid RAW inputs, and Night
five DOL RAW frames/ten inputs. Stock AI model-execution evidence passes for all
three AI shots; removing a UNet execution is rejected. All nine saved JPEGs and
HDR gain maps decode with requested rotation and capture timezone.

Comparison with the immediately preceding preparation-preview runs:

| First capture measurement | Photo: earlier → current | 120× AI: earlier → current | Night: earlier → current |
| --- | --- | --- | --- |
| Focused preview ready → refreshed decision applied | 1,507 → 81 ms | 1,185 → 81 ms | 1,106 → 101 ms |
| Preview submission → first RAW submission | 3.395 → 2.063 s | 3.338 → 2.278 s | 3.000 → 2.008 s |
| Preview submission → RAW export complete | 4.059 → 2.698 s | 4.054 → 2.991 s | 4.583 → 3.768 s |

These are individual diagnostic runs using the same collection path, not a
stock-app benchmark, randomized performance comparison, or UI shutter-to-save
measurement. HAL intervals use its own monotonic clock. Initialization parameter
files precede focused-preview readiness by 236 / 412 / 224 ms in the current
runs; Java's relative timings separately confirm init completes before loading
focused inputs and making the capture decision. No cross-clock subtraction of
Java relative timestamps and HAL boot timestamps is used. Three-shot helper
runtimes including deliberate idle periods/closure are 35.86 / 31.80 / 40.29 s.
The native renderer records 557 / 361 / 584 GPU draws during capture.

Startup cancellation app_photo_job-071 closes the camera
after 20 capture-state preview callbacks. ART entered the worker, but it had not
published init-ready or loaded focused inputs. There is no RAW submission,
completed RAW manifest, output JPEG or photo event. One cancellation is delivered,
pending returns to zero, the job cgroup disappears, and DSP users/contexts return
to zero. Three Night captures subsequently pass. This tests cancellation during
startup; it does not establish every possible later cancellation boundary.

An earlier eight-image startup variant (v1) successfully produced three Photo
outputs, but its actual command-4 parameter file was still 180 ms after focused
preview readiness. Starting the runtime earlier reduced the decision wait to
243 ms; the final metadata-only path removes the image dependency entirely.
The first metadata-only trial (v2) failed with UnsatisfiedLinkError for
registerVendorTypes because the image import no longer loaded its JNI library.
That setup failure, not a provider crash, led to the explicit loader fix above.
Both experiments are preserved separately. The known intermittent Night provider
crash remains unresolved; none occurred during this work.

| Private evidence archive | Bytes | SHA256 |
| --- | ---: | --- |
| aps-overlap-init-common-v3.tar | 544,010,240 | `artifact-246` |
| aps-overlap-init-ai120-v3.tar | 436,305,920 | `artifact-247` |
| aps-overlap-init-night-v3.tar | 921,579,520 | `artifact-248` |
| aps-overlap-init-cancel-v3.tar | 2,928,640 | `artifact-249` |
| aps-overlap-init-common-v1.tar | 550,584,320 | `artifact-250` |
| aps-overlap-init-failure-v2.tar | 11,202,560 | `artifact-251` |

This is an initialization dependency removed, not completed prewarming: the
native app still starts the helper on its first shutter press. The next step is
a real idle state with the configured HAL/initialized APS and live preview before
capture, followed by a command that obtains fresh focus/decision/RAW history.
That needs explicit ready/capture-first/close-without-photo protocol states and
bounded rolling buffers; it must not simulate readiness with a throwaway photo
or reuse stale autofocus/decision data. Near-stock shutter/shot-to-shot speed,
stock quality comparisons, remaining lenses/modes/video, zoom controls,
manual/RAW, production lifecycle and packaging all remain in the active goal.

Recovery checkpoint aps-overlap-init-support-v3.tar is 47,882,240 bytes, checksum
`artifact-252`.
Host/phone checksums match. It contains current runtime builds, native module and
harnesses, helpers, reviews, comparison/inspection reports, earlier deployment
evidence and the source checkpoint. aps-overlap-init-source-v3.tar is 1,064,960
bytes, checksum `artifact-253`.
Keep the six separate evidence archives listed above and the earlier stock
Android/GPU runtime checkpoints. preparation-preview's archives remain the
baseline used by compare-overlap-init-v3.py.

All six job trees are archive-only after per-file bytewise comparisons. Duplicate
RAM cleanup: v1 Photo 1,459 files / 528,432,218 bytes; v2 failure 70 / 10,106,118;
v3 Photo 1,425 / 521,712,846; AI 581 / 431,169,541; cancellation 27 / 2,473,525;
Night 993 / 900,579,146. Native saved photos and all evidence remain private and
ignored; staging is empty and nothing was committed or published.

Final health: unchanged boot, desktop 715 / provider 6969 / bridge 6974 alive,
DSP users/contexts zero, no photo-job cgroups, MemAvailable 9,199,292 KiB, and
/root plus /root/.ssh ownership 0:0. No reboot or user action was needed. The
manually started lab still requires manual recovery after any provider crash.
The full feature/quality/speed goal remains active and unproven.

### Native idle prewarming before the first shutter (2026-10-17)

The private native prototype now configures the stock HAL and initializes stock
APS while displaying live GPU preview, before any shutter command. Enable it
with OMARCHY_CAMERA_APS_PREWARM=1, OMARCHY_CAMERA_APS_SESSION=1 and
OMARCHY_CAMERA_APS_LIVE_PREVIEW=1. These remain opt-in lab
paths; the installed app was not replaced. The native job supplies
APS_OVERLAP_INIT=1 and the supervisor's --prewarm option. APS_PREWARM=1 is
restricted to overlapped, controlled sessions.

Readiness requires both stock processor initialization and live preview. The
supervisor publishes ready/shot=0 without producing a photo or incrementing
pending photos. Capture 1 uses its own startup command, drains idle requests,
preserves display leases and monotonic frame IDs, then obtains fresh focus,
decision inputs and RAW frames. Later captures reuse the same configured HAL,
APS instance, buffer pools and preview connection. Startup close uses a separate
command and verifies zero RAW captures/JPEG outputs before reporting closure;
stock uninitialization, destruction and DSP cleanup still run.

Idle preview remains bounded to eight outstanding requests and four native
display leases. The capture preparation path still issues 39 requests per shot;
this is not rolling RAW history or zero-shutter-lag capture. Fixed settings,
existing session time limits, diagnostic RAW retention and the unresolved
intermittent Night provider crash remain limitations. The new starting state
does not advertise shutter readiness merely because preview frames arrive.
Startup failures do not automatically loop; reopening explicitly permits retry.

One native session each captured three Photo, three 120x AI and three Night
images. Reviews checked one HAL/APS initialization per session, fresh capture
metadata, stock processing success, capture input releases and display-buffer
ownership. Independent host inspection decoded all nine JPEGs and HDR gain maps
and checked orientation and capture timestamps. All three 120x captures included
stock model execution evidence; removing one UNet execution record caused the
validator to reject the log. Preview continued through preparation/processing.
The original Photo idle-close test showed 166 native preview frames and closed
with zero captures and full DSP cleanup.

Measured UI command-to-photoSaved times from these single diagnostic sessions
(lights on; no simultaneous stock benchmark):

| Mode | First shot | Second shot | Third shot |
| --- | ---: | ---: | ---: |
| Photo | 7.278 s | 8.272 s | 8.570 s |
| 120x AI | 6.966 s | 6.493 s | 6.465 s |
| Night | 8.679 s | 9.198 s | 9.245 s |

These are not near-stock shutter or shot-to-shot performance. The separate
review field first_command_to_raw_submit_ms starts at the collector's
prewarm-capture-requested marker **after** idle preview drains; it must not be
reported as UI shutter latency. prewarm-ui-timing-v1.json records actual harness
command-to-saved timings.

Night's first attempt and the first AI idle-close attempt stopped at the existing
8 GiB available-RAM guard because diagnostic buffers from completed sessions
remained in tmpfs. Neither reached APS capture; neither was a provider crash.
Successful archives were copied to the host and checked before duplicate RAM
files were removed, then the tests were retried. Preserve both tiny RAM-guard
archives as evidence. Production capture must avoid accumulating these debug
buffers; lowering the guard is not the solution implemented here.

Runtime collector cam-aps-burst-prewarm-v1 checksum
`artifact-254`.
Java aps-sdk-probe-prewarm-v1.jar checksum
`artifact-255`.
Native libomarchycamera.so checksum
`artifact-256`.
The C++, Java and native Qt builds passed; Python/shell syntax checks and
16 supervisor protocol cases passed (eight legacy and eight startup cases).
All images, archives and proprietary runtime files remain private and ignored.
Full feature, quality and speed parity remains unfinished.

AI and Night idle-close tests also passed, forwarding 122 and 163 native preview
frames respectively, with zero capture decisions, RAW captures or JPEGs and
normal APS uninitialization/destruction. All tests ended with DSP users/contexts
zero. No camera-provider restart, phone reboot or lighting change was needed.
The provider remained PID 6969 and production bridge PID 6974 on boot
run-008.

Full private evidence archives are aps-prewarm-{common,ai120,night,idle,idleai,
idlenight}-v1.tar plus aps-prewarm-{night,idleai}-ram-guard-v1.tar. Their exact
sizes and SHA256 values are recorded in prewarm-evidence-v1.json in the recovery
support checkpoint. Photo, AI and Night capture job trees and the first Photo
idle job were removed from tmpfs only after archive checks and per-file byte
comparisons; the two later idle job trees remain small private diagnostics.
Settings changes during startup, cancellation before readiness, rotation changes
and production packaging still need validation before enabling this by default.

Recovery checkpoint aps-prewarm-support-v1.tar is 43,100,160 bytes, checksum
`artifact-257`.
Host/phone copies match; all 150 member paths were checked. Its source snapshot,
aps-prewarm-source-v1.tar, is 1,075,200 bytes, checksum
`artifact-258`;
all 78 files matched the worktree before this final checkpoint note was appended.
Deployed native sources and collector/Java/module hashes also matched. Keep the
eight separate full evidence archives and earlier stock Android/GPU checkpoints.
Final health at [local time]: same boot/provider/bridge, desktop PID 715, DSP users
and contexts zero, no photo-job cgroups, MemAvailable 9,124,292 KiB. Staging is
empty; nothing was committed or published.

### Share captured HAL RAW buffers with APS (2026-10-17)

The opt-in APS_SHARED_RAW=1 path now transfers retained HAL capture buffers to
the stock APS worker using HardwareBuffer Unix-socket handle transport. It
requires the existing prewarmed, controlled session. It does not allocate a
replacement RAW buffer or copy file pixels into that replacement, and does not
change stock capture decisions or algorithms. Default operation remains the
previous file importer; selecting shared RAW never silently falls back to it.

The collector imports its allocator's native handles with CLONE ownership and
serves at most 16 capture surfaces, keyed by frame number, exposure role and
sensor timestamp. Each surface is delivered once. The worker verifies the
received dimensions, format and HardwareBuffer identity before creating the Java
wrapper. This identity proves the matching transferred HardwareBuffer, not a
stable pool-buffer number across separate imports. Same-UID peer checks, private
socket permissions and two-second connected I/O timeouts bound the local
transport. The existing checked APS wrapper/input-release barrier still precedes
HAL pool reuse. The server stops and drops its cloned handles before that reuse.

Import/mapper operations must run in the initialized omarchy_aps linker
namespace; ART's libandroid performs only the JNI conversion. The first
experiment used the system-side mapper and stalled looking for its allocator.
Cancelling its supervisor cleaned the cgroup and DSP. The second attempt tried
to call aps_worker_library from a separate library, but that symbol is hidden;
it exited with UnsatisfiedLinkError and normal stock teardown. The working
version obtains the already-exported namespace through libdl_android and loads
libnativewindow there. Both failed experiments are preserved privately.

Three Photo, three 120x AI and three Night captures passed the collector/native
review with live GPU preview. All 75 RAW surface transfers (24 Photo, 21 AI,
30 Night) matched frame/exposure/timestamp and buffer identity at both ends.
For this validation stage, RAW files and full pixel readback are deliberately
retained: every received buffer was compared byte-for-byte with its corresponding
capture dump before APS processing. The normal stock input-reference checks
passed before every subsequent capture. This is a verified shared-buffer
transport, not yet a file-free or bounded-storage capture path.

Runtime collector cam-aps-burst-shared-raw-v3 checksum
`artifact-259`.
Java aps-sdk-probe-shared-raw-v3.jar checksum
`artifact-260`.
New aps-shared-buffer.so checksum
`artifact-261`.
The native Qt module is unchanged from prewarm-v1. C++/Java/C builds passed,
including -Werror for the new JNI library; Java reported its existing 18 warnings.

Removing diagnostic RAW export/readback from the shared path is the next step.
The initial Photo import plus full validation took 315.9 ms versus 291.6 ms in
the prior single-session diagnostic, so this validation build does not establish
a speed improvement. Thirty-nine preparation requests and several seconds of
stock processing remain. Near-stock responsiveness requires further capture and
background-processing work; full quality/feature parity remains unverified.

Independent host checks decoded all nine JPEGs and HDR gain maps and validated
capture time/orientation. All three AI model execution sequences passed; deleting
one UNet execution record made the verifier reject the evidence. A separate
private JNI build deliberately incremented the requested sensor timestamp by one.
The collector rejected it: zero imported buffers, zero processing submissions
and zero JPEGs, followed by normal APS/DSP teardown. Its wrapper restored the
verified importer automatically, with the expected checksum. This establishes
that a mismatched identity does not fall back to file pixels.

Single-session shutter-to-saved timings with diagnostic export/readback enabled:
Photo 6.998 / 8.017 / 7.935 s; 120x AI 7.108 / 6.555 / 6.539 s;
Night 8.788 / 9.232 / 9.512 s. shared-raw-comparison-v3.json records the full
comparison. Stock processing alone took roughly 2.4–4.0 s; the current input
transfer change does not remove that work or establish stock-speed parity.

One AI attempt stopped at the existing RAM guard before processing because
completed Photo diagnostics were still retained. Its tiny archive is preserved;
retry after verified duplicate cleanup passed. During Night archive transfer,
an inspection attempted too early saw a truncated archive and checksum mismatch.
No files were deleted. Automatic approval review later rejected cleanup on that
basis; a fresh complete host scan and a read-only byte comparison of all 1,016
phone duplicates proved the final archive intact, and the same cleanup was then
approved and completed. This was evidence-transfer timing, not a camera failure.

The private evidence set is aps-shared-raw-{common,ai120,night}-v3.tar,
aps-shared-raw-failure-{v1,v2}.tar, aps-shared-raw-ai120-ram-guard-v3.tar and
aps-shared-raw-stale-v3.tar. Preserve all seven with the support checkpoint.
The installed app, kernel and production bridge were not replaced. No provider
restart, phone reboot, movement or lighting change was needed. The known
intermittent Night provider crash and all remaining full-parity requirements
remain open.

Recovery checkpoint aps-shared-raw-support-v3.tar is 38,215,680 bytes, checksum
`artifact-262`.
Host/phone copies match; 118 member paths were checked. The nested source
checkpoint aps-shared-raw-source-v3.tar is 1,095,680 bytes, checksum
`artifact-263`.
All 81 source files matched the worktree before this final note was appended;
deployed helpers and collector/Java/JNI/Qt hashes matched too. The seven separate
full evidence archives remain required. Final health at [local time]: same boot,
desktop 715, provider 6969, bridge 6974, DSP users/contexts zero, no photo-job
cgroups and MemAvailable 8,978,832 KiB. All large test job trees are archive-only
after per-file comparisons. Staging is empty and private artifacts remain ignored.

### Process shared RAW without diagnostic pixel files (2026-10-17)

The new shared-only-v1 runtime removes RAW pixel export/readback from the opt-in
APS_SHARED_RAW=1 path. The collector still writes capture metadata and hands the
retained HAL buffers to APS through the verified handle transport. It does not
map and serialize RAW pixels; the Java importer does not read RAW files,
allocate pixel byte arrays, or export the received RAW pixels for comparison.
Descriptor, frame/exposure/timestamp and buffer identity checks remain, as do
the stock decision, processing, input-release and pool-reuse barriers.

APS_VERIFY_SHARED_RAW=1 explicitly restores diagnostic RAW dumps and full
pixel-by-pixel comparison, and is accepted only with shared RAW enabled. New
RAW manifests declare pixel_transport=shared or shared-verified, including the
paired DOL manifest. The consumer requires that declaration to match its mode;
shared-only mode also rejects an unexpected RAW pixel file. Legacy non-shared
capture retains its existing file importer and manifest. There is no implicit
fallback from a shared capture to file pixels.

Three Photo, three 120x AI and three Night captures passed the native reviews
with no RAW10/RAW16 files. All 75 surface transfers retained the matching
identity and stock ownership checks. All nine JPEGs and HDR gain maps decoded
independently with matching capture time and orientation, and the three AI
model execution sequences passed. A visual comparison of the first Photo with
the preceding verified-transfer build showed no obvious corruption; this is not
a stock quality comparison.

Single-session measurements, with lights on:

| Mode | First RAW import: verified → shared-only | RAW dump bytes avoided over three shots | Shutter to saved, three shots |
| --- | ---: | ---: | --- |
| Photo | 315.9 → 25.8 ms | 360 MiB | 6.754 / 7.298 / 7.831 s |
| 120x AI | 193.2 → 40.1 ms | 315 MiB | 6.282 / 6.317 / 6.142 s |
| Night | 580.3 → 47.6 ms | 720 MiB | 7.735 / 8.392 / 8.587 s |

The comparison uses shared-raw-v3 as its diagnostic baseline. It measures that
specific import/verification stage, not startup or stock shutter parity. Remaining
archived job files still total approximately 130 / 98 / 133 MiB for the three-shot
Photo / AI / Night sessions, mostly metadata, preview diagnostics, JPEGs and logs.
These are file-byte counts, not peak process RAM measurements. Bounded diagnostic
retention and a measured production memory budget are still needed. Thirty-nine
preparation requests and stock processing remain on the shutter-to-save path;
background processing and capture readiness still need substantial work.

Runtime cam-aps-burst-shared-only-v1 checksum
`artifact-264`.
Java aps-sdk-probe-shared-only-v1.jar checksum
`artifact-265`.
The JNI shared-buffer library and native Qt module are unchanged from the previous
checkpoint. C++/Java/C builds and shell syntax checks passed; Java retained its
existing 18 warnings. The installed app, kernel and production bridge are unchanged.

Use aps-shared-only-{common,ai120,night}-v2.tar for the complete evidence packages,
although the tested runtime is v1. The initial Photo/AI review script accidentally
shadowed its native-folder variable while checking DOL manifests. Its v1 archives
retained all primary job data but duplicated the last RAW directory instead of
including the native test folder. The v2 packages preserve all primary data and
add the native logs/photos after matching their hashes to the checked outputs.
The originals are retained. Night used the corrected packager from the start.
The same review also initially matched a primary transport line as a prefix of
its DOL line; exact newline matches corrected that verifier error. Neither issue
was a camera failure or loss of captured evidence.

The optional shared-verified mode also passed three Photo captures, including
24 full RAW pixel comparisons and independent JPEG/HDR inspection. A deliberate
consumer/manifest transport mismatch then failed before any buffer import,
processing submission or JPEG output, followed by normal APS/DSP teardown.
Its private evidence is aps-shared-only-mismatch-v1.tar (35,399,680 bytes), checksum
`artifact-266`.
The verification-mode evidence is aps-shared-only-verify-common-v1.tar
(534,435,840 bytes), checksum
`artifact-267`.

Health check at [local time]: boot remains
run-008, provider 6969 and bridge 6974 are running,
DSP users/contexts are zero, and MemAvailable is 8,873,324 KiB. No phone reboot,
provider restart, movement or lighting adjustment is needed for this checkpoint.

Recovery checkpoint aps-shared-only-support-v1.tar is 55,736,320 bytes, checksum
`artifact-268`.
Host/phone copies match; 146 member paths, all 81 current source files, seven
deployed helpers and collector/Java/JNI/Qt hashes were verified. Nested source
aps-shared-only-source-v1.tar is 1,095,680 bytes, checksum
`artifact-269`.
Source matched before this final checkpoint note was appended. Preserve the
seven separate archives in shared-only-evidence-v1.json, including the original
Photo/AI packages for audit. All current large job trees are now archive-only
after full archive verification and per-file comparisons. Staging remains empty;
private artifacts are ignored. Full stock feature/quality/speed parity remains
incomplete.

### Start stock processing while preview resumes (2026-10-17)

The input-overlap-v1 runtime removes another serial wait in the shared RAW path.
Previously the collector had finished all RAW inputs, but the shell/controller
waited for eight post-capture preview frames before letting APS consume them.
The preceding shared-only-v1 captures spent 453–583 ms between export completion
and preview readiness. The collector now atomically publishes inputs-ready after
all metadata/manifests are closed and the retained-buffer server is listening.
Shared capture uses that marker for the first and subsequent RAW handoffs.
Legacy file capture continues to use live-preview-ready.

Processing can therefore overlap preview restart. The controller still requires
both the checked stock result and live preview readiness before publishing a
saved result or accepting a subsequent capture/close. Existing input-wrapper
release and HAL pool-reuse checks remain. Shared-only and optional verified RAW
transport retain their manifest/identity checks; there is no file fallback.
APS_BOOTTIME now accompanies process-relative APS_TIMING using Android's
elapsedRealtimeNanos, the same CLOCK_BOOTTIME domain as APS_HAL_TIMING. This
allows direct measurements across the collector and Java processing worker.

Three Photo, three 120x AI and three Night captures passed the native GPU tests
and ownership/freshness checks. All 75 shared RAW surface transfers matched;
all nine JPEGs and HDR gain maps decoded independently with correct capture time
and rotation. The three AI executions were confirmed, and removing one model
execution record still caused the evidence checker to reject the result.
Actual stock processing began before live-preview-ready on every shot:

| Mode | Processing head start before preview readiness | Shutter to saved, three shots |
| --- | ---: | --- |
| Photo | 399–447 ms | 5.984 / 6.891 / 6.874 s |
| 120x AI | 481–496 ms | 5.954 / 6.056 / 6.047 s |
| Night | 408–425 ms | 7.229 / 7.950 / 8.139 s |

Manifest-to-handoff waiting fell from 462–616 ms to 8–20 ms across these sessions.
This is single-session, lights-on evidence, not a controlled stock-speed or
quality comparison. In particular AI model processing took longer in this run
than in the preceding baseline, so the removed wait did not translate into an
equal end-to-end improvement. Diagnostics remain enabled and capture still
allows only one pending result.

input-overlap-stages-v1.json separates the remaining delays: shutter to stock
preparation took 1.82–2.02 s; RAW submission to all results took 0.53–0.64 s for
Photo/AI and 1.46–1.53 s for Night; processing to callback took 2.82–3.81 s.
Checked-result-to-native-save was approximately 0.15–0.57 s. That final estimate
anchors boot time to capture-time-ms immediately after prepare-submit-start;
the other cross-process durations use the common boot clock directly. Fresh
rolling preview/decision history and background capture processing remain the
major speed work. Merely reducing the 39 preparation requests would not prove
correct autofocus, exposure or stock decisions.

Four private controller protocol cases passed: shared handoff before preview,
legacy waiting, invalid marker rejection and symlink rejection. They also check
that a temporary marker cannot release inputs and that a completed result is
withheld until preview readiness. Processing is simulated in those protocol
cases; real stock processing is covered by the nine native captures. C++/Java/C
builds and shell/Python checks passed; Java retained its 18 existing warnings.

Runtime cam-aps-burst-input-overlap-v1 checksum
`artifact-270`.
Java aps-sdk-probe-input-overlap-v1.jar checksum
`artifact-271`.
JNI and native Qt are unchanged from the shared-only checkpoint. Private full
evidence is aps-input-overlap-{common,ai120,night}-v1.tar; the separate manifest
records checksums. The installed app, kernel and production bridge were not
replaced. No reboot, provider restart, movement or lighting change was needed.
The known intermittent Night provider crash and remaining full-parity scope
are still open.

Recovery checkpoint aps-input-overlap-support-v1.tar is 37,908,480 bytes, checksum
`artifact-272`.
Host/phone copies match; 94 member paths, 81 current source files, seven deployed
helpers, collector/Java/JNI/Qt hashes and the evidence manifest were verified.
Nested source aps-input-overlap-source-v1.tar is 1,095,680 bytes, checksum
`artifact-273`.
Source matched before this final note was appended. Keep the three full evidence
archives separately. All large completed test job trees are archive-only after
host verification and per-file comparison on the phone.

Final health at [local time] UTC: same boot, desktop 715, provider 6969, bridge 6974;
DSP users/contexts zero, no photo-job cgroups, MemAvailable 8,814,100 KiB.
/root and /root/.ssh remain owned by root. Staging is empty and private artifacts
remain ignored. This turn made verified speed progress; full stock feature,
quality and responsiveness parity remains incomplete.

## Shot latency: where the time goes, and the fast shutter (October 17)

The goal is to match the stock camera's features, speed and usability.

Harness: `claude-v1/run.sh MODE RUN [HELPERS]` in the lab's checkpoint
directory runs Astra's three-shot native session (hidden Qt/GPU window,
handoff bridge) into a fresh directory; `claude-v1/stages.py RUN` splits each
shot by CLOCK_BOOTTIME (collector `APS_HAL_TIMING`, worker `APS_BOOTTIME`,
UI wall clock anchored by `capture-time-ms`). Baseline Photo (input-overlap
runtime), milliseconds:

| Stage | Shot 1 | Shot 2 | Shot 3 |
| --- | ---: | ---: | ---: |
| tap → collector sees the command | ~260 | ~260 | ~260 |
| preparation (39 requests) → prepare | 1,580 | 1,630 | 1,600 |
| prepare → RAW submitted | 165 | 167 | 160 |
| RAW submitted → all results | 535 | 562 | 536 |
| stock processing (command 7 → callback) | 3,016 | 3,673 | 3,666 |
| checked result → saved | 309 | 479 | 517 |
| **tap → saved** | **5,984** | **6,891** | **6,874** |

**Stock processing is mostly the OpenCL import adapter.** ArcSoft's
`RawNightHDR_RGB_Run` takes 2.7–3.4 s of the ~3 s. `aps-cl-import-bridge.h`
now prints `IMPORT_STATS` every 64 commands: per photo about 440 adapted
commands, 1,100–1,400 whole-buffer `DMA_BUF_IOCTL_SYNC` calls over 16–27 GB
(1.2–1.8 s) and 0.85 s inside the per-command `clFinish`. APS's own
`algoCostEstimate` for the capture is 2,935 ms. The imports are
non-coherent because mainline `msm_gem_import()` maps every dma-buf as
`MSM_BO_WC` without `IOMMU_CACHE`; the A830 has
`ADRENO_QUIRK_HAS_CACHED_COHERENT`, so a coherent GPU mapping for stock's
IO-coherent imports would remove the syncs (next).

**Fast shutter (`APS_FAST_SHUTTER=1`, prewarmed sessions only).** The
collector used to unlock AF at the shutter, trigger it 15 frames later,
check it at 30, export 8 decision frames and then run 8 more frames to settle
the new decision: 39 preparation requests. Now:

- AF is cancelled during the idle preview once the shot's checked result
  exists (`capture-ready`; Astra's provider crash came from resuming earlier),
  so CAF tracks between shots; the shutter's first request locks it.
- The 8 frames after that are the decision frames: 9 requests to prepare.
- The preview keeps the previous decision applied (stock's repeating request
  does); the session parameters stay the first shot's. The settling frames
  run only when the new decision changes the sensor/AIS state
  (`Plan::sameState`). `decision-preview/carried-decision.tsv` records the
  decision those frames ran with; the worker checks it is byte-identical to
  the previous shot's `capture-plan.tsv` and that the preview request carries
  its AIS state and sensor modes.
- NOT_FOCUSED_LOCKED no longer fails the shot (stock shoots anyway).

| Mode | Shot 1 | Shot 2 | Shot 3 | Before (Astra) |
| --- | ---: | ---: | ---: | --- |
| Photo | 5,377 | 5,930 | 5,924 | 5,984 / 6,891 / 6,874 |
| 120× AI | 4,583 | 4,033 | 4,476 | 5,954 / 6,056 / 6,047 |
| Night | 7,004 | 6,720 | 7,199 | 7,229 / 7,950 / 8,139 (5-frame plan) |

Preparation is now 450–900 ms (the first shot still settles once). All
outputs decode with HDR gain maps; 120× ran the AI-HD models.

**Night in a brighter room** now chooses Photo's unbracketed four-frame DOL
plan (feature 50, bracket 0, EV 0, all four precollected) in night mode;
the plan reader, the job's select step and the worker accept it.

Lab note: the 8 GiB RAM floor tripped on the harness's own memory; the test
helper copy (`claude-helpers-v1`) uses 7 GiB. Still open, in order: coherent
imports, background processing (shutter ready after RAW, not after the JPEG),
the 8-deep idle queue (~260 ms before the collector acts), a rolling idle
decision, production install, live zoom without a session restart.

## In the app, after a reboot, at viewfinder resolution (October 17, later)

Between the section above and this one (see the commits): coherent GPU
imports (`kernel/camera-stock/gpu/msm-coherent-import`, `APS_CL_COHERENT_IMPORT`)
halved stock HDR processing; background processing (`APS_PIPELINE`: two RAW
sets, the shutter re-arms once the RAW is handed over, ~0.6 s); stock
decisions from the idle preview's newest frames; and the production install
(`install-camera-aps.sh`, `aps-ready.sh`, `/run/omarchy-aps/ready`) with the
app's badge (HDR / Night / HDR starting / Basic photo).

**Reboots.** `boot_a` now holds the probe21 image with the CDSP's reserved
memory (`out/cdsp-probe/image/boot-persistent.img`, SHA256 `8ca770b8…`,
same kernel release as test107, whose tree lacked only the CDSP split),
marked successful. `aps-ready.sh` runs `cdsp-start.sh` once a boot:
`cdsp-probe-dt apply=1` (the CDSP boots), stop the CDSP alone,
`cdsp-fastrpc-dt context=2 release_driver=1` (new option: selects
`fastrpc-cdsp-release` directly instead of the test→mmap→signal→release
selector chain), start it. The installer rebuilds the release driver from its
pinned source and refuses anything but the tested hash (`ee4084c2…`). After a
cold boot the badge reads HDR 58 s after power-on with no hand steps.

**Viewfinder.** Stock's `previewDecision` reads only each frame's result
metadata, so the stock session's viewfinder is now the app's own size
(`APS_PREVIEW_SIZE`, 1440×1080) and decision frames go to APS without pixels
(`pixels=none`; no 18 MB of I420 per decision at that size). The chroma
offset comes from the mapper's planes and is checked against the dma-buf
before the app maps it. The prewarmed AF extension is capped at 40 frames,
which bounds the retained viewfinder pool: 89 buffers, ~210 MB at
1440×1080. Telephoto sessions stay at 640×480: from a large viewfinder's
results stock zooms in the sensor at 120× (feature 64, sensor mode 5,
`izoom_c`) instead of the binned AI-HD plan (63), and that capture graph is
not ported.

**Failures found on the way.**

- The idle ring skipped the AF-resume request and handed APS a
  non-consecutive decision set ("frame sequence gap"); it now restarts after
  any gap.
- A failed session hung the app for up to the 6 h resident deadline: the lab
  script stopped the collector in the first shot's directory while it idled
  in the newest one. Cleanup now stops it in every shot directory; the app
  sees the error in about a second.
- Night: right after a Night capture its trailing preview made stock start
  two more physical sensors (`sensor_mode_list` 3,-1,-1 → 3,-1,2,2), and that
  switch crashed the provider. Night's next shot now decides from the idle
  preview (no trailing-frame fast path). As a precaution, any sensor/AIS
  switch in a pipelined session also waits for the previous shot's
  `capture-ready` (that wait alone did not prevent the crash).
  Night, 120× and Photo then passed 3/3 shots each.
- A provider crash can leak ISP contexts in `camera.ko` (later sessions:
  "all compatible CSIDs are busy"). Unloading `camera_extension` to reset it
  oopsed the kernel; the reset is a reboot (now cheap, see above).

Timing at 1440×1080 (pipelined, harness): Photo re-arm 0.6–0.7 s, saved
2.5–3.3 s after each tap; Night re-arm 0.7 s (first shot), saved
2.5–4.2 s; 120× saved 3.1–5.5 s (DSP-bound). Open: stock's in-sensor-zoom plan (feature 64), live
zoom without a session restart, other apps' camera access (webcam/PipeWire
bridge, Waydroid HAL), front/ultrawide/flash/video in stock modes,
viewfinder stabilization at high zoom, quality A/B against stock.

## Live zoom, stock's zoom plans and a basic-photo fallback (October 17)

**Live zoom.** Zoom no longer restarts the stock session inside one capture
graph: main 1–3×, telephoto 3–60×, AI-HD 60–120×. The app sends
`{"command":"zoom","ratio":R,"sequence":N}`; the supervisor writes
`<job>/zoom`; the collector's idle preview (`pollZoom`) puts the ratio into
its preview and still requests, restarts the decision ring and asks for a
new idle decision 8 frames later. A shutter right after a zoom change
decides from its own frames (the ring export is skipped). A reused session
keeps its configured session parameters. Live 1× → 2× → 2.5×: 3/3 shots.

**Stock's plans by zoom** (ApsAdapterConstant names; this room, daylight):

| Zoom | Plan | Status |
| --- | --- | --- |
| 0.6–1× (ultrawide) | 50 on APS camera 2, master pipeline 0, `aps_algo_rectify` (± CFR) | supported (own session/band; zero-shutter-lag frames sometimes missing) |
| 1× | 50 TURBO_RAW_2DOL / 48 TURBO_RAW | supported |
| 1–2× | 73 TURBO_RAW_2DOL_QBC: four DOL pairs, then one full-resolution quad-Bayer readout | supported (`APS_FULLSIZE_RAW=1` in the ready file, below) |
| 2× (live, 1×-configured session) | 74 TURBO_RAW_IZOOM_2DOL_QBC: sensor zooms in itself, 4096×3072 crop | supported (same DOL capture as 50) |
| 2×, 2.5× (session configured there) | 50 | supported |
| telephoto 5–6× | 48 (occasionally 65) | 48 supported |
| telephoto 10×, 20× | 64: Hybrid RAW with HDR fusion, one EV −21 frame, sensor mode 5 | not yet |
| telephoto 15×, 30×, 120× | 63 Hybrid RAW | supported |

Telephoto's choice follows the scene (64 when it wants HDR), not the zoom.
**Fallback:** when a shot's decision is a plan the collector cannot capture,
it records `unsupported-plan`, waits until the previous pipelined photo is
delivered, and ends the session; the supervisor reports
`unsupported stock plan N`; the app takes that shot as a basic photo once
its preview is back (~3.5 s after the tap) and keeps that zoom/mode basic
for 20 s (badge: Basic photo). Basic photos carry
`xmp:CreatorTool="Omarchy Camera (basic)"` (Exiv2 is not on the phone).

**Autofocus across zoom.** The automatic AF lock covers the whole main band
(1–3×). A sensor-mode switch (to 74's in-sensor zoom) moved the lens during
the settling frames, and some precollected RAW frames came from before the
move; the preparation now extends until the lens has held its distance over
the last frames.

**Stabilization lead (not fixed):** the provider logs
`register NCSOISMgrType result 1`, `No Provider Object with cameraId: 2`,
`EnableOIS failed` and, for EIS, `no imu data for current timestamp`: the
HAL's gyro feed through the sensor hub (NCS/SSC) does not reach OIS or EIS in
the lab.

Closer look (same day): the sensor hub's QMI client service (QRTR service
400 on the ADSP) is published and the HAL's direct channel to the sensors
PD opens, so the link exists. But CamX probes sensor 38 and times out,
reports "QSEE connection is not running" for NCS types 34, 35, 40 and 43,
receives config events with sample rate 0 for type 43, and the EIS/GME
nodes see gyro samples about 0.6 s apart ("gyrorate too low", "gyro not
ready yet [PARTIAL]"); types 33, 36 and 39 are on OPLUS's own disabled list
(expected). The SoC counter (CNTVCT, 19.2 MHz) sits a steady 4.536 s ahead
of BOOTTIME with no drift, so it is not a clock mismatch. Next: map CamX's
NCS type numbers (NCSGyroType, NCSOISType...) to these, and compare the
stream request the HAL sends with what SEE accepts.

Later the same day (after the reboot) the feed looks alive: the HAL's EIS
library reports the gyro at 398 Hz against the 832 Hz it is configured for
("Actual sample rate is less than 90%"), with only occasional frames of
"Partial Stabilization Effect" (a few extrapolated points) and rarely "No
Stabilization Effect"; OPLUS's sensor-hub OIS path starts with the OIS gyro
at 500 Hz (`opluscamxncsintfqsee OisStart`) and receives OIS samples, while
CamX's generic OIS node still logs `EnableOIS failed`. The HAL advertises no
OIS to apps (`lens.info.availableOpticalStabilization` is OFF only on the
logical and every physical camera; the preview template asks for ON anyway
and results report ON, plus video stabilization ON). Whether a handheld
60-120x preview is steady can only be judged with the phone in a hand.

**Feature 64 (later the same day).** `HYBRIDRAW_HDR_SR_IZOOM_QUADBAYER`: 7
frames, 6 precollected, the 7th at EV about −22, telephoto sensor mode 5,
`zoom_feature` 4; stock picks it whenever the telephoto scene wants HDR (it
took over 120× in afternoon light). It needs no new stream: the collector
and worker now capture and process it (the preview also carries
`com.oplus.aps.zoom.feature`, and preparation writes `totalRequestNum`/
`burst.capture` only for stock's feature list in
`Camera2Impl.updateEVListValue`, which leaves out 63, 64, 73 and 74). But its
photos have black bands: 52 rows every 772 (rows 586, 1358, 2130, 2902 of
the stored 4096×3072 frame), i.e. the seams between the HDR fusion's
720-row patches are never filled. The RAW frames are clean, coherent and
non-coherent GPU imports give the same bands, and no OpenCL call fails; a
DSP library (`libqaisw_oem.so`) fails to open in the same run. Until the
seams are fixed, 64 is lab-only (`APS_HDR_FUSION_TELE=1`) and the app falls
back to a basic photo when stock picks it.

**Feature 73 (`APS_FULLSIZE_RAW=1`, on in the ready file).** Stock's `sat_photo_case`
always configures `capture_raw10_fullsize`: logical RAW10 8192×6144 (the size
from `com.oplus.custom.support.raw.size`), use case 0. For QBC plans,
`Camera2Impl.filterQBCCaptureSurface` routes each frame by the decision's
`request_sensor_mode_list` (here `3,3,3,3,6`): the frame in mode 6
(`SENSOR_MODE_FULL_QBC`) goes only to the full-size stream, the others to RAW
+ DOL. The collector now does the same (the stream only with the variable;
14 buffers, ~63 MB each), and the worker gives APS the nine images (four DOL
pairs, then the full frame). What else it took:

- **Which frame is the full one.** APS picks the frame for its resolution
  enhancement in `APSUtils::getResolutionEnhanceIdx` (logged as `qbc index`):
  the last input whose per-frame `request_sensor_mode` is 6. Stock's
  `ApsProcessor.addPictureMeta` sets it for features 73, 75, 77, 88, 92 and
  93, together with `captureStreamNumber` 1 for that frame and `mergeNumber`
  = frames × 2 − 1 (jadx drops that block; it is in the dex bytecode,
  `dexdump -d`). Without it the index was −1 and Turbo HDR read a null
  8192-wide 16-bit plane (`quad_to_bayer_down2_stripe`, SIGSEGV). Stock also
  sends `full_qbc_out_size_type` (0 unless the decision says otherwise).
- **The unpacked full frame on the GPU.** Turbo HDR imports it (96 MB) as a
  dma-buf host pointer, allocation type `0x411D` (not in Khronos' headers;
  libCB reads it with the ION layout) with `CL_MEM_READ_WRITE`; the coherent
  import bridge (`aps-cl-import-bridge.h`) accepts both now.
- **Preview around the full readout.** The HAL returns ERROR preview buffers
  for about a dozen frames after the full frame (under HAL buffer management
  often without a buffer id); the collector treats those within 30 frames as
  dropped and recycles them. In a shot on a settled session the preparation
  request *is* the full readout: its preview buffer is an error, and its
  exposure becomes the last frame (stamped with the preparation's
  timestamp, all five frames "precollected"), as with 63 and SAT 48. Both
  capture manifests carry `full_frames=1`; the DOL one counts only its own
  frames.
- **Partial results.** A standard tag sometimes differs between a frame's
  partial results (AE state on the full frame; a color-correction entry on an
  idle preview frame, which ended a session): the final partial now wins,
  as a deterministic stand-in for the framework keeping both.

Result at 1.5× (daylight, desk): 4096×3072 photos with real fine detail at
100 % (small panel print and barcode digits legible), ~3 s from shutter to
saved. While shots still failed half-way (the preparation's error buffer
counted as a failure, merge failures), the camera provider often crashed
when the session was torn down with full-size requests in flight
(`ChiMulticameraBase::ClearOldRequests` → `ChiMetadata::ReleaseReference`
on a stale pointer). With those fixed: six sessions of three pipelined shots
(1.5 s apart) all saved, no provider crash; Photo 1×, live zoom 1 → 1.5 →
2.5× (50, 73, 50), Night, the ultrawide and 120× pass 3/3 with the
full-size stream configured, which costs two 63 MB buffers. One earlier
session ended in a phone hang: the stock camera driver's CSID messages from
a tasklet, drawn on the framebuffer console at `loglevel=8`, stalled a CPU
(RCU stall); the session now keeps the console at warnings
(`kernel.printk`), and no CSID storm came back in the runs above.

**Debugging tools from this work.** `scripts/camera-stock/lab-tombstoned.py`
runs stock's tombstoned inside the lab, so provider and APS worker crashes
leave tombstones in `/run/cam-hal/data/tombstones` (the worker's private
/dev now binds `/dev/socket` through; sockets through overlayfs refuse
connections). Restart it after every lab restart. An APS worker that died
with GPU work in flight once left the GPU deadlocked (the SMMU fault
handler and GPU recovery waiting on each other, `runtime_status`
`suspending`, render clients in D state): only `sysrq` `s`, `u`, `b` got the
phone back.

## Front camera (October 17)

**Built.** Omarchy Camera's front camera takes stock photos in Photo at 1x
(`--camera front` → `aps-photo-lab.sh --front` → `--stock-sdk-front-session`):
camera index 1 at the sensor's binned 3280×2464, stock's `front_night_case`
streams (RAW10 captured; preview, RAW16 and YUV configured), face detection in
preview requests, no AF lock (fixed focus), no SAT tags. The worker takes APS
camera and logical camera 1 from the snapshot's lens facing, the front's
algorithm list from the device config (`common`, entity 1) and the decision
fields below. Things that only showed on this camera:

- APS keeps static metadata per logical camera: without `logic_camera_id` in
  the init parameters it stored the front's under 0, and Turbo HDR then read a
  null sensor name (`TurboRaw::setProcessOtherParams`, SIGSEGV).
- The front's `aps_algo_rotate_mirror` turns the pixels (orientation 270 →
  2464×3280, EXIF 1); the rear leaves the turn to the JPEG (EXIF 6). Mirroring
  stays off (`mirror_enable` 0), as for the app's basic selfies.
- In this room stock decides its dim-light plan, `ALGO_TURBO_HDR_NIGHT`:
  feature 48, eight RAW10 frames after the request, bracket 28, EV
  0,0,0,−32,−16,0,0,0, night shutter (Night's burst contract, in Photo).
  The five-frame daylight Turbo HDR (four precollected) is accepted too;
  QUADCFA (feature 5, one remosaiced YUV frame) is not ported yet.

Result: 3/3 pipelined shots, 3.2–3.4 s from shutter to photo, stock face/mirror/upscale nodes
included; the rear (1×, live zoom, Night, ultrawide, 120×) unchanged.

### What stock does (research)

From the unit SDK (jadx), stock's camera configuration and the static
metadata.

- **Camera.** HAL id "1", IMX615 ("dodgefront"), facing front, orientation
  270, not a logical multi-camera, fixed focus (AF modes OFF only). RAW10,
  RAW16 and RAW_OPAQUE only at 3280×2464; YUV and PRIVATE up to the same. A
  6560×4928@15 sensor mode exists but no stream for it (QCFA factor 2).
- **Session.** No `front_photo_case`: from the main menu with offline night
  processing (`night.offline.r2y`=1) `PhotoMode.getSurfaceUseCase` picks
  `front_night_case`: preview (YUV or P010), `raw16_output` (RAW16),
  `raw_output` (RAW10) and capture (YUV), all on id "1" at 3280×2464;
  operation mode 0x8001, session parameters from the preview template. No
  DOL or full-size stream, no physical streams.
- **APS parameters.** `camera_id`/`logic_camera_id` 1, `camera_type`
  `front_main`, `multicamera_camera_mode` 0, `sat_open` 0, `mirror_open`,
  `upscale_open`, face restore/retouch and face info 1, `face_beauty_enable`
  from the UI, `is_from_main_menu_app` true (it gates the plans). APS's
  algorithm list for id 1 ("common") adds face beauty/restore/rectify/info,
  `rotate_mirror` and portrait super-night to Turbo HDR and MFNR.
- **Plans** (`APS_CAPMODE_FRONT_NORMAL`): daylight without HDR → feature 5
  (QUADCFA remosaic: one NV12 frame on the YUV capture stream, the decided
  `com.oplus.preview.remosaic.type` copied into `com.oplus.remosaic.type`);
  otherwise Turbo HDR 48 (5 frames, 4 precollected; 6–7 with EV-minus frames
  when HDR is detected); night 48 with up to 7 frames. Not from the main
  menu: MFNR (feature 3, one NV12 frame).
- **To port:** the worker's camera id 0 assumptions (ApsProcessProbe and the
  algorithm list), the collector's physical-stream loop and plan checks
  (features 5 and front 48), face detection plus `com.oplus.auto.hdr.enable`
  in preview requests (QUADCFA vs Turbo HDR depends on face count, face luma
  and HDR detection), `com.oplus.zoom.scale` on requests, no AF waits, and
  mirror/rotation done by APS. Which RAW format stock captures (`request_format`
  32; RAW16 by `getRawFormat`) is to be logged on the first run.

## Flash with stock processing (research, October 17)

Not built: the app takes basic photos with the flash on. What a lab probe
showed (1x, flash forced through the session's requests):

- With `CONTROL_AE_MODE` ON_ALWAYS_FLASH on the preview and still requests the
  HAL reports AE state FLASH_REQUIRED, flash READY and
  `com.qti.stats_control.is_flash_snapshot` 1, but OPLUS's
  `com.oplus.flashtrigger.state` stays 0 and stock's decision still plans
  the flashless DOL burst (feature 50, `capture_need_flash` 0, an all-zero
  `flash_type_list`). Adding the SDK's `flash_open_trigger` (or
  `flash_auto_trigger`) decision field, as `setPreviewMetaCommonParameters`
  sends it, changed nothing.
- In stock the flash is mostly the camera app's: `ha/c.D(mode)` lets APS
  decide the flash only for modes in the app's
  `com.oplus.flash.decision.by.aps.modelist` when
  `com.oplus.precapture.flash.support` is on; the app runs its own
  precapture with the flash, AI flash and flash-type lists
  (`KEY_PREVIEW_FLASH_TYPE_LIST`, `KEY_CAPTURE_FLASH_NEED` →
  `com.oplus.capture.flash.need`). Porting it means recovering that app
  flow (APK resources for the mode list, the precapture sequence) before the
  capture side.
- Later the same evening: the SDK's own flash key
  (`com.oplus.preview.flash.mode`, "on"/"auto"/"off"/"torch") is not a HAL
  tag. `Camera2Impl.setFlashMode` (bytecode; jadx drops it) turns it into
  the standard `FLASH_MODE` and `CONTROL_AE_MODE` (on: ON_ALWAYS_FLASH,
  auto: ON_AUTO_FLASH), which the probe above already sent, plus
  `com.oplus.flash.status` (1 on, 2 auto, 3 torch), which this HAL does not
  list either. APS plans a flash shot only through
  `isCurrentModeSupportFlashPreCapture`: `com.oplus.precapture.flash.support`,
  the mode in `com.oplus.flash.decision.by.aps.modelist` and
  `Util.isSystemCamera()`, the stock camera app itself (its flash bracket
  then rides feature 81, `processCaptureRequestForTurboRaw`). A third-party
  client of the SDK gets the HAL's flash JPEG, as Omarchy Camera's flash
  photos are now. The HAL's flash tags, for a later look:
  `com.oplus.capture.flash.need`, `com.oplus.flash.snapshot.trigger.list`,
  `com.oplus.flashtrigger.state`, `com.oplus.customfeature.flash`. Both
  decision configs (`oplus_camera_preview_decision_config.json`,
  `oplus_preview_decision_params.json`) are encrypted on disk.

## Android apps' cameras (Waydroid, October 17)

Android apps in Waydroid (WhatsApp, Signal) had no camera: the arm64_only
vendor image runs no camera provider. `adapter/waydroid-camera` is AOSP's
external camera provider built as a 64-bit vendor service, taking the two
webcams (`adapter/webcam`, fed from `cam-bridge`) as a back and a front
camera; its README lists the changes. Two fixes were needed on the phone:
the provider no longer asks gralloc for CAMERA_OUTPUT usage (minigbm's
gbm_mesa refused every preview buffer), and Android's shared storage now
mounts (`docs/waydroid.md`: an OMX entry in the vendor manifest hung
MediaProvider, so photos could not be saved). Aperture then showed a live
preview at about 27 fps and saved photos from both cameras 170 ms after
the tap. Stills are the webcam's 1280×720 frames, not stock-processed
photos, and Android cannot use the camera while Omarchy Camera has it.

## One session for the ultrawide and the main camera (October 17, evening)

Owner's test: zooming paused between lens ranges ("HDR is starting", then
"Camera is starting"), where stock zooms smoothly from 0.6x to 120x; photos
against a bright window looked worse than stock's.

**Why the session was per lens.** Stock's `sat_photo_case` puts its RAW,
DOL and full-size RAW streams on the logical camera (`rear_sat`) and only
the YUV streams on each lens, so the HAL's master lens follows zoom inside
one session. Ours already had the same streams; what tied a session to one
lens were checks: the decision's master pipeline and physical camera, the
RAW frames' active physical camera and focal length, the AF lock (main
camera only), AI-HD chosen when the worker starts, and the bands the app,
supervisor, collector and worker compared.

**`APS_ANY_LENS=1`** (in the ready file since this change): a back Photo
session takes each shot's lens from its decision (`Plan::read(...,
anyRearLens)`: physical camera 3 with master pipeline 2 is the telephoto),
keeps every lens's focal lengths for the RAW checks, locks AF on any lens,
and the worker turns AI-HD on per shot (the telephoto's Hybrid RAW, feature
63, from 60x), printing `APS_AIHD_SHOT` so the result checks count AI-HD's
evidence for those shots only (pipelined, later shots' marks may already be
logged: marks count per `RAW beforeCapture` line). Night and the front
camera keep their own sessions.

**Telephoto still separate.** One session from 1x through 10x worked (1x
50, 10x telephoto, 0.6x ultrawide: three photos, no restart, 2.6-3.5 s from
shutter to saved), but after a live zoom from the main camera stock plans
the telephoto's in-sensor HDR zoom (feature 64) where a session opened at
10x plans Hybrid RAW (63), and 64 is still unusable (below). Resetting the
preview requests' decision state at the lens change did not change that:
the HAL's own state decides it. So for now the app keeps one session for
0.6-3x (ultrawide and main), and the telephoto (3-60x, 60-120x) opens its
own. Tested (harness, 3 shots each): 1 -> 0.6 -> 2x (50, 50, 50); 0.6 ->
1.5 -> 0.8x (50, 73, 50); telephoto session 10 -> 20 -> 10x (63 x3); 120x
AI-HD (63 x3); Night (50 x3); front (48 x3).

**Feature 64's bands, narrowed down.** `libOPAlgoCamHybridRaw.so` dumps
its stages when `/odm/etc/camera/config/debug.config` lists them
(`dump_Ev0MFModelOut: 1`, `dump_HDRFusionOut: 1`, `dump_HDRTMCOut: 1`,
`dump_Ev12SFModelOutWarpped: 1`, ...; the file goes into the lab's odm
overlay, dumps land in `/data/local/hybridraw_dumps`, ~160 MB per shot;
remove it afterwards). In a 64 shot the EV0 multi-frame model's output
(`Ev0ModelOut`, 2464x1848 RGBA FP32 at 10x) already has the zero rows
(353-383, 817-847, 1281-1311, 1745-1775); the warped EV-12 frame has none,
and HDR fusion and tone mapping only carry them on. The rows sit at the
same positions at 20x (1384x1040 output), so the tiling is fixed: tiles on
a 464-row stride (from y = -80), each writing only 433 rows. The bands that
remain are exactly placed (correlation against the EV-12 frame peaks at
offset 0), so the overlap of each tile row is left unwritten, not the
content shifted. In 64 every EV0 patch reaches `Case::onFeedback` before
RawFusion has finished and is parked ("restore ev0 patch wait RawFusion
finish"), then written by `HDRFusionPatchProcOpTask`
(`GPUHDRFusionPatchProcOp`); 63 writes the same model output (1384x1040)
without that path and has no bands. Next: that task's tile write height.

Lab follow-up the same evening: `APS_ANY_LENS_TELE=1` (app and supervisor;
not in the ready file) keeps one session through the telephoto too, for
reproducing 64. A preloaded probe that replaces the library's
`HDRFusionTele2F/3F::setPatchInfo` and `MFJDDSR::createPatchGrid` (they
are called through its PLT; the originals are reached at their offsets
from `dl_iterate_phdr`'s base) logs the patch grid: for 63 (binned) the
JDDSR patches are 208x288 with 16-pixel overlaps and 8 pixels of padding
(steps 176 and 256, as logged). `setPatchInfo(x, y, w, h, W, H, ...)`
draws a fused patch over `[y, y + h)` of the output using the patch
image's own size, so 64's 464-row tiles writing 433 rows means its EV0
patch images (or their content) are 31 rows short. Once the light had
faded stock no longer chose 64 indoors (10x and 20x gave 63), so 64's own
grid is still to be logged with a bright scene.

**Feature 64 taken as 63 (October 18, afternoon).** In daylight stock
plans 64 at every telephoto zoom from about 6x (the tuning's
`IZOOM_BINNING_TRIGGER_REGION`, lux index 360/390 in `dodgetele`: below it
the telephoto zooms in itself, above it bins; the decision rule is
`hybridrawLuxLimiter1`), so until now most daytime telephoto photos fell
back to basic ones. 64's grid, logged at 10x (lux index 322): EV0 patches
of 656x496 over a 2464x1848 region, fused at 640x480 on a 624x464 stride.
Every fused patch lacks its own rows 353-383: they are already zero in the
multi-frame model's output (`dump_Ev0MFModelOut`), while its inputs
(`dump_RawImagesRemap`, `dump_EvMFImages2Raw1xN`, 4096x3072) are clean
there. That model is `QuadBayerMFJDDSR`, on the NPU (HTP through QNN);
what was ruled out with a preloaded probe: the NPU count
(`SetJDDSRNpuNum`, 2, forced to 1: same bands), the parking of patches
(only 4 of 16 are parked, all have the gap), missing physical metadata (no
shot has any). Patches 384 rows high (`createPatchGrid` changed) leave no
gap but come out green and blocky; a larger overlap only moves the gaps
(and a much larger one crashes). The model's fault is not found.

The model alone (October 18, evening): `tele_quadbayer_ev0.bin` in
`/odm/etc/camera/hybridraw_models` is a QNN 2.23 context binary (graph
`qnn_qmodel_quantized`; `input0` 5x124x164x17 and `input1` 1x124x164x16,
`output0` 1x496x656x3, all 16-bit fixed point; `scripts/camera-stock/qnn-model/
qnn-info.c` reads that through stock's `libQnnSystem.so`). Run by itself on
the CDSP's HTP with the QNN 2.25 SDK's `qnn-net-run` and synthetic inputs
(`qnn-model/model-run.sh`, the QNN probe's lab setup), its output has no empty
rows, with ordinary and with shared (zero-copy) buffers alike (identical
outputs). So neither the model nor the HTP nor zero-copy I/O drops the rows
(361-391 of its 496); what differs in the camera is the per-patch input the
library builds (on the GPU, through our OpenCL import) and ODNN's session
setup beside the other models (spill-fill sharing; this kernel's FastRPC has
no `sharedbufs` capability). Next, with a daylight 64 shot: hook ODNN's
session execution to dump one patch's inputs and output.

So the worker takes 64 as stock's binned plan, 63, which differs only in
the sensor binning (telephoto mode 0, zoom feature 0) and having no darker
frame or HDR fusion (`ApsRawCapture.binnedHybridRaw`, applied to the
decision the worker writes; the collector then keeps the preview binned and
captures 63). At 10x, 20x and 120x (with AI-HD) in that light: stock
processed photos with no bands, saved 3.0, 3.0 and 4.9 s after the shutter,
clean and natural, where 64 was also blotchy in the shadows.
`APS_HDR_FUSION_TELE=1` (lab) keeps 64.

## Video: stock's stabilisation pipeline (October 17, evening)

Our video sessions (`cam-bridge`) ask for `CONTROL_VIDEO_STABILIZATION_MODE`
ON in the session parameters and requests, with the standard operation mode
(0). With that the HAL builds no stabilisation node at all: no `sstab`, GME
or EIS lines in a stabilised recording. Stock's video mode opens the session
with a vendor operation mode from `camera_unit_config`
(`mode_operation_mode`: `video_mode` 0x800b; `feature_operation_mode`:
0x8021 at 60 fps, 0x8028 super stabilisation, 0x80a2 night video). With
0x800b the HAL builds `OplusVideoSATOfflineReprocess` with OPLUS's EIS
(`com.oplus.node.sstabdefer`, GME, `mvgsat`, MCTF), loading the
`SAT_EIS_30FPS` style configs; a 40 s 1080p30 recording came out clean
(1162 frames), EISv3 failing only on the first five frames after recording
started. (The video EIS asks the gyro for 832 Hz and gets the BMI26x's
400 Hz.)

At first, closing a 0x800b session left the camera unopenable (`Open camera
failed(-16)` in OPLUS's OEM layer) until the provider restarted: the
`MultiCameraReprocessRealtime` job fell behind (health monitor delay
factors) and its flush timed out with requests in flight. The bridge sent
the video stream only while recording; OPLUS's video pipeline stalls
without it. With the video stream in every request (its frames go straight
back while not recording) the stalls, flush timeouts and EIS errors are
gone. Shipped in the bridge: 1080p30, 1080p60 (0x8021), 4K30, 4K60 and the
front camera record, close and reopen back to back, a photo session after
them included.

### Ultra steady and night video

Stock's two other video switches are operation modes on the same pipeline.
Ultra steady is super stabilisation (0x8028, 0x802B on the front camera),
offered at 1080p30: a stronger EIS crop. Night video is `nightvideo`
(0x80a2), at 30 fps (1080p and 4K): in a dim room its frames came out much
brighter (mean level 118 against 86) and as clean, without the
stabilisation crop. OPEN's i[7] carries the stabilisation level (0 off,
1 on, 2 ultra) and `OCAM_OPEN_NIGHT`; night wins over ultra steady. The app
cycles the stabilise button off → on → ultra and has a Night button at
1080p30 and 4K30. Still open from stock's list: hyperlapse (`hyper_lapse`
0x800C) and AI night video (0x80a7).

### Time-lapse, and why hyperlapse needs stock's APS video pipeline

Stock's Time-lapse mode (`FastVideoMode`) records at 30 fps and gives the
recorder a capture rate of 30 / speed (`MediaRecorder.setCaptureRate`),
at speeds 15×, 30×, 60×, 120×, 240×, 480×, 960× and 1920× (default 15×),
1080p or 4K, silent. Its session is `fastvideo_mode` (0x800C) with the
`fovc` feature on, which the camera unit SDK ORs in because it does not
start with 8 (`OperationModeDecision.calculateOperationMode`): 0x830C, with
the configure keys `com.oplus.configure.video.fovc` = "on" and
`com.oplus.configure.fastvideo.hyperLapse` = "off" (stock's String keys:
bytes and a NUL). The HAL runs its `OplusVideoSATEIS2OfflineReprocess`
pipeline and `lib_fovctrl` for it; the picture is cropped a little tighter
than the video mode's. The bridge now registers the HAL's vendor tags with
the metadata library, so settings can carry them, and opens this session
for `OCAM_OPEN_LAPSE`; the recorder keeps the first frame and then one
every speed / 30 s of capture, stamped one after another at 30 fps.
Measured: 10 s at 15× → 20 frames (0.67 s), 8 s of 4K at 60× → 4, 8 s in
the app at 15× → 17.

Hyperlapse (stock's switch in Time-lapse, rear cameras, off by default
here) is 0x800C with `hyperLapse` = "hyper_lapse", FOV correction off,
a bigger preview (2560x1920; 4096x3072 for 4K) and the stream use case
`HYPER_LAPSE`. The HAL alone passes every frame (10 s → 300) and
uncropped, wider than time-lapse's: the selection and stabilisation are
stock's APS video pipeline (`APSSuperEISNode` with `libhyperlapse.so`:
`doHyperlapseAddImuSamples`, `is_selected`), fed through the SDK's
ImageReader (40 images). Taking every tenth HAL frame would make an
unstabilised time-lapse, not a hyperlapse, so it is not offered; it needs
the APS video pipeline running beside the recorder (and gyro samples, which
the SDK takes from Android's SensorManager). What the app offers instead is
a stabilised time-lapse: Time-lapse's Stabilize switch (off by default, as
stock's hyperlapse is) records from the video mode's session with its EIS
(0x800b, the EIS crop) and keeps the same evenly spaced frames; stock's
hyperlapse picks the steadiest frame of each stretch from the gyro.

### What else stock's video config names, and this HAL

`camera_unit_config` is shared across OPLUS phones. Of its video features,
8K looked absent: the largest stream in every format is 4096x3072 at 30
fps, 3840x2160 at 60, QTI's `VideoConfigurationsTable` stops at 4K60 (with
8192x6144 snapshots during 30 fps video), and CamX rejects a 7680x4320
stream in the 8K mode (0x80A9: `CheckValidStreamConfig() Invalid
streamStype: 0, format: 35`) from any client but stock's own app; as that,
it records (see "8K video", October 18). No fixed 120 fps AE range for ordinary video
(`video_120fps` 0x80AE); 120/240/480 are the constrained high-speed modes
slow motion uses. 24 fps is offered (AE 24-24). The stock app never sets
`ai_night_video` (0x80a7) here.

### Photos while recording

Stock's video session is `video_recorder_snapshot_case`: preview, capture
and recorder streams. The bridge now configures the camera's JPEG stream
(4096x3072) beside the video one in every non-slow-motion video session
(without it if the HAL refuses the three), and a CAPTURE while recording
goes out as one request with the viewfinder, video and JPEG streams, the
video's own settings and capture intent VIDEO_SNAPSHOT. Measured at 1080p30:
the JPEG stream costs no frames (three alternating runs each: 0 gaps with
it, 0/0/31 without; the occasional stretch at 15 fps is a separate,
intermittent thing), and a photo 2 s into a recording left the video
whole (three runs: 149-151 frames, no gaps). Works in 4K30, 1080p60, ultra
steady, night video, time-lapse and on the front camera. The app shows a
photo button beside the shutter while recording.

## Giving the camera back sooner (October 17, night)

Leaving a stock session (a zoom across lenses, Video, closing the app)
waited for the whole session to end: after its last photo the lab script
waited for the worker, whose APS teardown deinitialises all 24 algorithms
and unloads the DSP models (about 3 s), and only then stopped the
collector, which closed the HAL camera; the app reopened its own preview
when the job ended. Now the collector is stopped as soon as the session
control has closed the session (or the startup preview of a session that
took no photo), the lab script writes `camera-released`, the supervisor
streams a `released` event and the app reopens its preview then; the
worker tears down meanwhile, and the next stock session still waits for
it (one job at a time). Measured: a zoom from 1x to 10x after two shots
gave the preview back 3.4 s after the zoom (7.8 s before) and the 10x
photo 11.7 s after it (14.2 s); Photo to Video with a prewarmed session
2.5 s (5.4 s).

## The telephoto in the same session (October 17, night)

`APS_ANY_LENS_TELE=1` (with `APS_ANY_LENS`) keeps one stock session from
0.6x to 120x. In the dim room it works: 1x (feature 50), then 10x and 30x
(63) in one session, 15 s for the three shots, no restart; 1x, 10x, 120x
too (63 with AI-HD at 120x). In bright light a live zoom from 1x makes the
HAL plan 64 (in-sensor zoom), not ported: the app then splits the
telephoto off for ten minutes (`StockCamera::teleMerged()`) and takes the
shot again in a session opened at its zoom, which plans 63 (lab-tested
with a collector that reported 63 as 64: about 11 s for that shot, the
later 30x shot live in the new session). Fixed on the way: the AF lock
trigger is sent again while AF stays passive (one sent during the lens
switch was lost, and the collector waited 8 s and gave up), the worker
accepts a Hybrid RAW whose seven frames all came after the request (none
before were at the new zoom), and allows the locked telephoto 0.02
dioptres of reported drift (it moved 0.01 while FOCUSED_LOCKED).

A session's first shot right after zooming across lenses failed at
first: no zero-shutter-lag frames, AE still settling. The cause was ours:
the collector made its AF trigger and cancel requests from the preview
settings when the capture began, which for a prewarmed session is before
its startup preview, so before any zoom. The shot's first request (the
lock trigger) took the HAL back to 1x on the main camera: the decision
frames were 1x main frames and the telephoto only came up with the RAW
requests. They are now made again from the current settings when the
startup preview hands over to the shot. One more of our checks: right
after a lens switch the main camera's CAF can report a scan on a
precollected frame with the lens exactly where it locks, which the worker
now accepts (a moving lens still fails).

In the installed app, three times: zoom 10x then 30x and shoot a second
later, then 1x, then 120x: three stock photos each, one session, no
restart. Harness: first shots at 30x and 120x straight after zooming,
0.6x/2x/30x, 5x/1x/30x, Night and the front camera. `APS_ANY_LENS_TELE=1`
is in aps-ready.sh's environment.


## Switching cameras and modes (October 17, night)

Measured in the installed app (IPC, preview back / stock processing
ready): back to front 2.1 s / 8.3 s, front to back 2.8 s / 8.7 s (the
switch killed the stock session before 896af66: 5.3-5.5 s for the
preview), Photo to Night 2.5 s / 8.6 s, Night to Photo 2.5 s / 9.3 s.
Stock switches in well under a second: it keeps APS initialised.
Ours is one job per session: after the camera is released the old
worker still deinitialises APS (ODNN's unload thread waits a fixed three
seconds; exiting earlier raced QNN's destruction), then the next session
starts its worker (about three seconds, overlapped with the HAL open).
Overlapping two workers would put two sets of models on the CDSP, whose
address space has run out before. The way to stock's times is a worker
that outlives sessions: APS initialised once, the collector reconfiguring
the HAL for the new camera or mode and handing its frames to the same
worker (stock's APSClient keeps one adapter across modes). Not started.

Tried the same night: letting the app start the next session as soon as
the old one has released the camera (its supervisor left to finish the
worker's teardown alone). No gain, and not kept: aps-photo-lab.sh holds a
lab-wide lock for the whole job (`another APS photo job is active`), and
each job runs its own GPU allocator under one fixed service name over a
bind mount of the lab's /dev/dri, so two jobs cannot overlap without
reworking those too. Where the 8-9 s go after a switch: the preview comes
back at about 2.3 s; the old worker's teardown ends about 3 s later; then
the prewarm delay (0.6 s), the bridge handing the camera over (0.7 s),
supervisor and lab start, the collector's HAL open, configure and
allocate (1.3 s) and its first live preview and decision (0.8 s). The
worker's own APS connect and init take only about 0.2 s. A worker and
allocator that outlive sessions would remove the teardown and worker
start (to about 6 s); reaching stock's sub-second switch also needs the
collector to stay open and reconfigure the HAL for the new camera or
mode, serving the preview itself, as stock's single camera session does.
That is a redesign of the stock camera path, not a tweak.

### Plan: a stock session that survives switches (October 17; see October 18 below)

Today one job is one HAL session of one camera and mode: the supervisor
(aps-photo-supervisor.py), the lab script (aps-photo-lab.sh, lab-wide
flock), the GPU allocator (aps-gpu-allocator-lab.sh, a fixed service name
over a bind mount of the lab's /dev/dri), the collector (cam-aps-burst:
one `main()` whose session type comes from argv, `capture()` a lambda over
all of it) and the ART worker (ApsProcessProbe.process(): client create,
init, sessions, uninit, destroy, then the ODNN wait in ApsSdkProbe.main).
Stock keeps one camera session and one APS adapter and calls
`ApsAdapter.init(params)` per configure. Three steps, each worth testing
on its own in the claude-v1 harness before installing:

1. Resident worker and allocator (about 9 s to 5 s per switch). The lab
   starts the allocator and the worker once; the worker loops over job
   requests (a request file naming the job's directories and mode),
   points its stdout and stderr at each job's process.log (`Os.dup2`),
   re-initialises APS per job (uninit at the job's end, no destroy), and
   writes a job-done marker with its status; after a minute idle it
   tears down as today. The lab script hands the job over instead of
   launching a worker and waits on the marker instead of `wait $worker`;
   the flock then covers a job that ends in a fraction of a second.
2. The app goes straight from one stock session to the next on a switch
   (no bridge preview in between, the last frame held): about 1 s less.
3. Resident collector (to about 1 s, stock's order): one process owns the
   HAL across sessions and serves the preview all along; a mode change
   on the same camera reconfigures the streams (`configureStreams` with
   the new operation mode, 0x8001 / 0x8019), a camera change closes and
   opens the other device inside it; the supervisor and session control
   take a "switch" command instead of ending. `main()` has to become a
   session object first. The largest step, and it touches every stock
   photo path.

Done the same night: steps 1 and 2 in a cheaper form. The job no longer
waits for the worker's ODNN unload (bd05f87: it ends at the worker's
run-return, the cgroup kill ends the worker; release to job end 0.2 s),
and a switch to settings stock processing covers starts the next session
directly (46687e3). Stock processing ready after a camera or Photo/Night
switch: 8.6-9.6 s, then 6.0-6.8 s, now 4.1-4.7 s. What is left is the
HAL close (0.7 s), the new job's HAL open, configure and allocate
(1.3 s) and its first live preview and decision (0.8 s): step 3.
With the worker started beside the collector (52de3a7): ready 3.2-3.6 s
after a switch. One switch, timed from the job logs: the old session
starts closing at +0.30 s (its eight in-flight preview requests drain),
the HAL closes in 0.67 s (+0.97), the old job is gone at +1.04, the new
one opens the HAL at +1.22, has it configured and allocated at +2.54 and
its live preview and first decision at +3.38; ready at +3.40. The rest is
the camera device closing and opening: inherent between the back and
front cameras (stock closes one and opens the other too); between Photo
and Night on the same camera only step 3 (reconfiguring the open device)
removes it.

October 18, early (installed app, test harness): every switch (back to
front and back, Photo to Night and back) takes 3.3-3.9 s to the preview and
stock processing ready. One back-to-front switch, from the tap: the old
session's in-flight preview drains (0.25 s), the HAL closes the back camera
(0.97 s), the new job starts (0.28 s), the HAL opens the front (0.64 s),
configures and allocates (0.47 s), the first preview frame comes (0.56 s:
live at 3.18 s) and the first decision after eight frames (0.45 s: ready at
3.63 s). Close and open take two thirds of it, one after the other. Back
and front are the provider's concurrent pair (see Dual view): opening the
new camera while the old one closes would save about a second, but needs
two stock jobs at once (the lab-wide lock, the per-job GPU allocator's fixed
service name, two workers on the CDSP), as step 3 does.

### October 18: the HAL's open and close were the kernel's (switches 1.5 s)

**Two stock sessions never overlap.** Opening the new camera while the old
one still had its own works for the bridge's basic sessions (`mbb-test.py`
over two test bridges: the front's first frame 1.1-1.25 s after asking,
the back's close then off the path, as dual view runs). Two stock sessions
broke OPLUS's layer either way round:

- The front's stock session (0x8001, the collector's identity) configured
  while the back's requests ran: the provider crashed in
  `SensorModeSelector::SelectSensorModeForSystemCam` (libextensionlayer.so),
  from the back session's `ChiMulticameraBase::ExecuteCaptureRequest`.
- With the old session drained first, and closed only once the new one was
  configured (or had streamed eight frames), the new one's results came
  without buffers (`buffers=0`) once the old one closed. Its pipeline then
  hit CamX's start-of-frame watchdog ("consecutive frames with invalid
  requestId"), and the provider went down in its recovery, or the collector
  hung with requests in flight.

**Where the second went.** The provider's threads were sampled every 5 ms
through a bridge open, stream and close (`threadsample.py`, then
`dstack.py` for the kernel stacks of blocked threads). During both the open
(1.07 s) and the close (0.88 s), a binder thread spent over 80% of the time
in uninterruptible sleep in `close()`. The stack was `qrtr_release` ->
`qrtr_port_remove` -> `synchronize_rcu`: the vendor QMI clients close about
a dozen QRTR sockets per open and per close, and each close waits a full
RCU grace period (tens of milliseconds here, already at
`jiffies_till_first_fqs=1`). With `/sys/kernel/rcu_expedited=1`, as a
test only: the open took 0.95 -> 0.11-0.15 s, the first frame 1.25 ->
0.42-0.45 s and the close 0.9 -> 0.27-0.29 s. It was set back at once,
because expediting every RCU wait in the system costs IPIs everywhere.
`kernel/qrtr-expedited-port-remove.patch` makes only `qrtr_port_remove()`
wait an expedited grace period, which gives the same guarantee. QRTR is a
module, but the built-in initramfs loads its own copy for the ADSP, so it
went into the image. **Image test108** (`out/native-test108-qrtr`, probe21
#165, the CDSP image with the patched `qrtr.ko` in its initramfs, SHA256
`ad01173f…`) is RAM-tested, flashed to `boot_a` and marked successful.
ADSP, modem, CDSP, mobile data, Wi-Fi, sensors and audio all came up, and
stock processing was ready 57 s after power-on. A camera now opens in
0.07-0.31 s, shows its first frame at 0.17-0.42 s and closes in
0.14-0.21 s.

**The next session beside the last close.** A switch to other settings
stock processing covers (a camera, a mode, a zoom band), made from a session
with nothing left to deliver, now starts the next session as it closes the
last one (`StockCamera::startNextBeside`). Before, it waited for the close
to be reported back. The new job's start, its characteristics and its
collector's start overlap the close. The collector opens its camera the
moment the last one has closed: `StockSession` (cam-hal.h) is a lab-wide
lock held from before a stock session's open until after its close, and it
fails after 15 s rather than overlap. `HalTransition` keeps any camera's open
(through its first configure) from overlapping another's close, for the
bridge's sessions and the collectors alike. The job lock is taken just
before the allocator starts, so the next job's collector runs while the last
job ends (its worker then waits for the lock).

Results: the harness's switches (back/front twice, Photo/Night) take
1.41-1.69 s to stock ready, and the installed app's 1.48-1.66 s, with a
photo after each; the mode sweep is clean. One switch from the jobs'
timings, from the tap:

| Step | Time |
|---|---|
| Last session drained (its eight in-flight requests) | 0.27 s |
| Last camera closed | 0.40 s |
| New camera open, configured, buffers allocated | 0.57 s |
| First frame on screen | 0.78 s |
| Eight frames, the first decision | 0.99 s |
| Stock ready (the worker) | 1.38 s |

What was left: the drain (a flush would end it at once), and the worker's
start, which waited for the last job's end through the job lock.

**The worker ends with its run (0a1e07b).** The worker and the allocator
now run in a cgroup of their own under the job's. Once the worker logs
run-return (immediately after a close with nothing to process), they are
killed and the job lock is released, while the job's camera is still
closing. From the job timings: the new camera's first frame at about
0.75 s after the tap, stock processing ready at about 1.1 s. The harness
measures 1.07-1.36 s through IPC (back/front twice, Photo/Night). The
sweep is clean.

## Green flashes while zooming (October 17, night)

The owner saw green flashes during a pinch zoom (smooth otherwise, to
120x). They come from the HAL, not the viewfinder: a lab collector counted
strongly green chroma samples (U and V both below 100, every second
sample) in each preview buffer before publishing it. A smooth ramp
1 -> 10 -> 0.6 -> 1x at 30 Hz gave 20-60 green frames (up to half the
frame) out of about 500, the basic preview's session (cam-bridge,
NORMAL_MODE) none. In the frames' metadata,
`com.qti.chi.multicamerainfo.ActiveCameraMask` names two cameras in every
green frame: SAT's transition zones, where the second camera's frame is
blended into flat areas with green chroma (U about 55, V about 40, like
unbalanced sensor data) and dark outlines.

**Not the cause** (each measured over the same ramp): stock's decision
tags (none at all, or decisions following the zoom every few frames as
stock's per-frame decision does), `com.oplus.zoom.active` (stock's
ZoomPresenter sends it during a gesture; the AWB's "Read zoomActive
failed" warnings stop, the flashes do not), the zoom rate, the CPU clocks,
`org.quic.camera2.statsconfigs.MultiCamera3ASyncType` 0-2. Our client
identity cannot change: `com.oplus.packageName` com.oplus.camera aborts
the provider (HealthMonitor::CameraExtensionMonitorCheck), and
`com.oplus.is.sdk.camera.package` 0 trips a CamX assert in
PostPipelineCreate. The dlopen failures for libarcsoft_triple_sat.so and
libarcsoft_triple_zoomtranslator.so are normal here (stock's odm has
neither; this phone runs OPLUS's mvgsat).

**Cause found for the ultrawide: the main lens's controls.** The HAL's
request templates carry `android.lens.focalLength` 6.06 mm (with the main
lens's aperture and filter density). A session opened at 1x and zoomed to
0.6-1x gave 51 green frames, one opened at 0.6x 2; with those three tags
left out of SAT requests, the 1x-opened session gave 1. On a logical
camera the focal length is a lens control: it held the main sensor in
SAT's fusion on the other lens. The collector now leaves them out (the
zoom ratio picks the lens); photos 0.6-120x (plans 48, 50, 63, 73), Night
unchanged.

**Left: the main camera beside the telephoto.** On the telephoto with the
main camera active too (mask 9), frames still go green: every sixth frame
for the first two seconds of a session opened at 5x, and most frames of a
zoom through 5-10x. Cause unknown. The collector's GreenGuard covers it:
in two-camera frames, a jump in green samples over the single-camera
frames' level (more than 1 point) marks a bad frame; above 3 points it is
not shown (the viewfinder keeps the frame before, at most four in a row);
otherwise its green areas take the frame's average tint (specks vanish,
large areas turn flat). Full ramp: 33 bad frames from the HAL, 34 held, 12
repaired, none shown green; telephoto ramp: 18 bad, all held. Frames from
one camera are never touched.

**"Photo cancelled" after a zoom to the ultrawide (fixed the same night).**
The owner saw it too. After a lens switch the HAL returns a few preview
frames whose result is not their own exposure (sensor timestamp not the
shutter's). The idle decision's ring took them in; saving them as decision
frames failed ("missing or mismatched sensor metadata"), which ended the
collector's session; its exit reset the viewfinder socket (ECONNRESET with
the app's releases unread), and the app's previewError() terminated the
job with the next shot pending. Found by a supervisor copy logging
sigwaitinfo()'s sender (the app, SI_USER) and recvmsg()'s errno in the app.
Such frames are now shown but left out of the ring (it restarts after
them, as after a "behind" frame). Reproduced every time after a 30-120x
session, then 1x -> 0.6x and a shutter: 3 of 3 failed, 3 of 3 pass now.

**Also seen:** the ICP firmware logs `DMI_STATUS polling timed out`
(hundreds per run) during stock captures' offline IPE/BPS work, not during
preview: a lead for photo quality.

## 8K video, and a provider thread that spun a core (October 18)

**8K at 30 fps records** (HEVC Main, level 6, 56-58 Mbit/s against the
encoder's 60 Mbit/s cap; 7680x4320, 224 frames in 7.9 s before the CPU
floor below, 30 fps steady with it). The bridge opens stock's 8K mode
(operation mode 0x80A9) on the main lens's physical camera as stock's own
app (`com.oplus.packageName` com.oplus.camera in the session parameters):
CamX takes a 7680x4320 stream from no one else. As that identity, two
OPLUS monitors had to go, in the lab's copy of `CameraHWConfiguration.config`
(`scripts/camera-stock/camera-hwconfig.sed`, applied at every lab start):
`AllowOplusHealthMoniterAbort` (its health monitor aborted the provider over
a resource it counts unreleased) and `isNeedOisMonitor` (its OIS data
monitor stalled the session). Photos, stabilised 1080p, 4K60 and slow
motion were rerun with both off: unchanged. 8K takes stabilisation too
(the session reports it on and keeps 30 fps).

**The encoder refused the frames: the chroma plane's row.** Recording
failed at the first frame ("Failed to process frame"; GStreamer's
`VIDIOC_QBUF` returned EFAULT, "Bad address", nothing in dmesg). The bridge
put the video stream's chroma at luma rows rounded to 64, right for 1080p
and 4K by coincidence; the camera's video buffers are Venus NV12, rows to
32, as Iris lays them out too. At 8K the buffer is 49,766,400 bytes with
chroma at row 4320, not 4352: the app described a 50,012,160-byte frame,
more than the dma-buf, and `vb2_dc_attach_dmabuf()` refused it (its size
check returns EFAULT silently). 720p (480 fps slow motion) had the same
mismatch (736 against 768 rows). The bridge's VIDEO_OPENED now gives rows
to 32; colours were checked at 8K and 720p.

Each refused import also **leaked the buffer in the kernel**: three 8K
buffers and one 720p one stayed in `/sys/kernel/debug/dma_buf/bufinfo`
(count 1, no attachments, no process holding them) across provider
restarts, about 150 MB until reboot. `__prepare_dmabuf()` does not put the
dma-buf reference of a plane whose attach fails; the fix is in
`kernel/media/0001-...patch`, for the next kernel/modules build (not built
yet; the layout fix means imports no longer fail).

**Then a frame in four was lost to CPU clocks.** With recording working,
runs gave 21-30 fps: 66 ms gaps between 33 ms ones (the sensor at 30, the
HAL taking fewer requests, the bridge's request rate falling from 30 to 22
a second once encoding started). No provider thread was busy (10-16% each,
a long chain of them per frame), so schedutil kept the clocks low. CPU
floors on both clusters: 2.2, 1.79 and 1.56 GHz held 30 fps, 1.15 GHz gave
22; `cpu_dma_latency` 0 changed nothing. The bridge now raises a 1.79 GHz
floor for an 8K session (`CpuFloor` in cam-bridge.cpp: each policy's
`scaling_min_freq`, put back on close and by its SIGTERM/INT/HUP
handlers); the lab gives the camera's user those files and resets them to
the hardware minimum at every start and stop. Thermal caps still win
(the kernel keeps min under max). Stock's app gets its boost from the
framework (no camera library calls QTI's perf client). Slow motion is not
clock-bound: 64 requests a second at 240 fps with or without a 2.2 GHz
floor.

**A provider thread spun a whole core whenever the lab ran.** One thread
of the provider sat at 100% CPU, idle or not (27.8 CPU minutes in 22.9
minutes): OPLUS's ToF event manager (`camera.oemlayer.so`,
`otofeventmanager.cpp`) reads 24-byte input events in a loop that stops
only when read() fails. Without the laser focus sensor in the lab
("TOF Sensor Handle is NULL", see tof.md) its descriptor stays 0, the
provider's standard input: /dev/null, where read() returns 0 at once,
forever. The lab now gives the provider a FIFO it holds open for writing
itself (opened read-write), so that read waits; the thread sleeps there
and the provider idles at 0%. (The spin had kept one cluster's clock up:
8K ran at 30 and 24.5 fps with it, 21-22 without, before the floor.)

**Memory:** the HAL asks for 45 video buffers at 8K (2.2 GB) and held 3-7
at a time; the bridge now allocates video buffers up to 1 GiB (21 at 8K;
4K's 45 are 560 MB, unchanged).

**Slow motion** (720p layout right now; a recorder bug that wrapped
slow-motion timestamps, stretched as unsigned, fixed): see the next section.

**Results through the result queue.** The HAL sent each result's metadata
inline through binder, about 200 KB a preview result (OPLUS's debug tuning
data among it), and slow motion saw `-28 No space left` from binder. As
for Android's cameraserver, the lab now sets
`ro.vendor.camera.res.fmq.size` (4 MB) and every client reads the
session's result queue (cam-hal.h `ResultQueue`: the result's metadata,
then each physical camera's, in order; inline metadata still works).
Photos (plans 48-73), Night, video and zoom were rerun; it did not lift
slow motion's ceiling.

**Lab packaging:** `/opt/oneplus13-camera-stock/SHA256SUMS` is checked at
boot (start-native-camera.sh refuses the camera on a mismatch); files
replaced in place need their lines updated.

## Slow motion at its full rate: the HAL's compressed batches (October 18)

Slow motion recorded about 60 real frames a second at 120, 240 and 480 fps
whatever the requests looked like (bursts, private formats, settings in
every request, stock's identity). The HAL was right: in its high-speed
sessions CamX runs one request per batch of sensor frames (fps / 60: 2, 4,
8) and writes the whole batch into **one buffer** (`HALOutputBufferCombined`;
the realtime front end writes four RAW frames per buffer, frame-drop pattern
0x8 / period 3 being its one buffer-done a batch). The final IPE writes the
batch out only when the output buffer is a batch format
(`ImageBuffer::IsBatchImageFormat()`, from the IPE's "FW batch
isOutputBufBatched"): Qualcomm's `NV12_UBWC_FLEX_{2,4,8}_BATCH` (gralloc
0x128, 0x129, 0x130), which the HAL picks for an IMPLEMENTATION_DEFINED
encoder stream that also takes UBWC (gralloc's private usage bit 28,
`GRALLOC_USAGE_PRIVATE_ALLOC_UBWC`, as Qualcomm's encoder surfaces carry).
With our YUV_420_888 stream it wrote one frame a batch (a superframe-sized
linear buffer stayed three-quarters zero).

Found with a verbose CamX log (`logVerboseMask=0x10080`: CORE and HAL; every
request "batched index 0", OFE "numFrameSetsInBatch: 4", IPE 1) and the
disassembly of the IPE driver's batch check.

The bridge now asks for that stream in slow motion: 1080p240 comes as 60
buffers a second of 12,877,824 bytes, four compressed frames each (each
frame in a 3,219,456-byte slot: Iris's QC08C layout, 3,153,920 bytes, then
64 kB of padding); 480 fps as eight 720p frames a buffer, 120 as two.
VIDEO_OPENED says so (fourcc 'Q08C', bytes a slot, frames a buffer), and
requests go a thirtieth of a second at a time, two batches, so the
viewfinder runs at 30 fps (it got 7.5 with eight requests a burst).

The app hands each frame to the encoder in place, the same dma-buf at the
frame's offset (`VideoRecorder::pushDmabufFrames()`, GStreamer DMA_DRM caps
`NV12:0x0500000000000001`), the camera's buffer going back after the last.
Three fixes on the way:

- GStreamer's v4l2 plugin knew no Q08C, and its qbuf rewrote `bytesused`
  without the plane's `data_offset` (V4L2 counts it; vb2 refused the frame,
  "plane parameters verification failed"):
  `adapter/gstreamer/0001-...patch`, applied by `scripts/phone-gst-v4l2.sh`.
- Iris's firmware reads an encoder input frame from the buffer's base
  address and ignores `data_offset`: each batch came out as its first frame
  four times. `kernel/media/0002-...patch` points the base address at the
  frame; built for the running kernel (probe21, from
  `out/linux-op13-stockcam`) and installed as
  `/opt/oneplus13-audio/root/.../qcom-iris.ko` (that package's SHA256SUMS,
  checked by start-native-audio.sh, updated; the old module is in
  /root/op13-dev). The next kernel build needs the patch.
- appsrc's default `max-bytes` (200 kB) held one frame: three of every
  batch were dropped. The recorder sets it to 0 (frames counted only),
  which also gives ordinary recording the three waiting frames its comment
  always meant.

Results (harness, 3 s each): 120 fps 364 frames, 240 fps 712-744, 480 fps
(720p) 1456-1488, all at even 1 / fps steps. They are distinct exposures:
the room's light flickers at 120 Hz and the frames' brightness alternates
every frame at 240 and repeats every fourth at 480. Slow motion is offered
in the app again (with zero-copy recording).
Checked again in the evening (harness, 3 s each, `mp4frames.py`-style
sample counts of the saved files): 240 fps 728 frames (24.2 s of playback),
480 fps 1472 frames: the full rate. The owner checklist's old item about a
three-quarters rate (from before this fix) is gone.


## Pro mode: manual ISO, shutter, white balance, focus and EV (October 18)

Stock's Pro mode, in the app: a "Pro" mode beside Photo and Night with a chip
per control (ISO, S, WB, MF, EV), each automatic ("A" and the value the camera
uses now) until set on its scale, Auto giving it back (`ProControls.qml`). Pro
photos are the camera's own (the bridge's still capture), not stock
processing's, which takes no manual settings; stock's own Pro session
(0x8009, `professional_case`) runs them through APS, so ours lack its
multi-frame noise reduction.

The bridge (protocol `OCAM_MANUAL_CAPS`, `OCAM_MANUAL`, `OCAM_EXPOSURE`):

- **Ranges** from the characteristics (back camera: ISO 100-6400, exposure
  83 µs-30 s, focus to 10 dioptres, EV ±3 in sixths).
- **ISO and shutter both by hand**: AE off with SENSOR_SENSITIVITY and
  SENSOR_EXPOSURE_TIME. **One of them**: Qualcomm's `iso_exp_priority`
  (`select_priority` 1 with the exposure time in `use_iso_exp_priority`,
  or 0 with 8 and `use_iso_value`); CamX's AEC applies it only **with AE
  off**, picking the other (40 ms gave ISO 250 where auto had 10 ms at about
  1000; ISO 400 gave 1/60 s). With AE on it ignores the tags.
- The viewfinder exposes at most 1/15 s, made up with ISO (1 s at ISO 100
  previews as 1/15 s at ISO 1500); the photo takes the time asked (EXIF of a
  1 s shot: 1.0 s).
- **White balance in kelvin**: Qualcomm's manual white balance
  (`manualWB.partial_mwb_mode` 1 with `color_temperature`), which this HAL
  lists with a 2000-8000 range, changes nothing: with AWB off both 3000 and
  7000 K gave the same blue cast, with AWB on AWB wins, in the Pro session
  (0x8009) too. Standard colour correction works instead: AWB off,
  `COLOR_CORRECTION_MODE` TRANSFORM_MATRIX with gains and a transform the
  bridge computes as a DNG reader does, from the camera's calibration (D65
  and Standard A colour matrices interpolated in 1/T, the white of the
  temperature on the Planckian/daylight locus, the forward matrix to XYZ D50
  and on to linear sRGB). Under the room's ~2600 K lamp, 2700 K comes out
  neutral (R 102 G 100 B 100) and higher settings warmer, as expected.
- **Focus**: AF off with LENS_FOCUS_DISTANCE; taps then do not refocus.
- **EV**: AE_EXPOSURE_COMPENSATION (−2 EV: ISO 1233 to 246).
- **Readout**: ISO, exposure time, AWB's colour temperature
  (`AWBFrameControlCCT`) and focus distance from the results, four times a
  second. Pro mode keeps the bridge's session even with everything
  automatic (`pro`), so the readout runs.

Tested in the harness (`run-pro.sh` with `PRO_MANUAL`) and the panel offscreen
(render-check with ProControls over a live session; MobileTheme stubbed, as
OmarchyMobile needs Quickshell). Not yet: RAW/DNG, tint (OPLUS's
`manualWB.color_tone`), a histogram, focus peaking, remembering the values.

### Movie mode: video with Pro's controls

Stock's Movie mode (its master video) in the app: a "Movie" mode beside
Video with the same chips, over a video session, and kept while recording.
The bridge holds the frame rate: in video, SENSOR_FRAME_DURATION is the
format's frame (1/30 or 1/60 s) whatever the shutter, and a shutter longer
than a frame is cut to one and the ISO raised to match (1/15 s at ISO 400
recorded as 1/30 s at ISO 800, 89 frames in 2.98 s); the panel offers no
shutter slower than a frame anyway. 4K60 at ISO 800 1/100 s: 178 frames in
2.98 s. No slow motion or time-lapse in Movie mode (their batches and frame
skipping have their own timing), as in stock. Not yet: stock's log profile,
24 fps, audio levels, zebras.

## 50 MP (stock's Hi-Res): what it is, and three crashes (October 18)

No camera lists the ultra high resolution capability or full-resolution
streams (`cam-client list` prints them now), so there is no standard way to
50 MP. Stock's HI-RES (`highPixel` in the app, the unit SDK's
`high_pixel_mode`/HighPixelMode, APS capture mode `aiHighPixel`) runs as:

- operation mode 0x8001 (ordinary photo), use case `ai_high_pixel_case`
  (`camera_unit_config`) when `com.oplus.feature.ai.high.pixel.enable` is
  on: preview, `raw16_output` and `raw_output` (binned 4096x3072 RAW16 and
  RAW10), `capture` (YUV at the picture size 8192x6144,
  `com.oplus.high.picturesize`) and `capture_raw_mfnr` (RAW16 8192x6144);
- CamX's `OemCamSeamlessSettingMap` gives 0x8001 with setting 0x0014 the
  main sensor's mode 35 (8192x6144 QBC remosaic), as it does for the
  full-size frame of feature 73 (a request to the full-size stream only);
- APS picks among features 5 (QUADCFA, RAW SR), 48 (Turbo RAW) and 59
  (REMOSAIC_MFNR, the RAW16 full stream), output 8192x6144
  (`high_pic_size_enable`, `ai_high_pixel_enable`, `rawsr_enable`); its
  algorithm list: turbo_hdr, hybridraw, mfnr, ai_sr, upscale, fusion, cfr,
  ice_ainr. Flash only off or torch. Rear cameras only.

A JPEG (BLOB) stream of 8192x6144 in a 0x8001 session from the bridge
crashes the provider in all three ways tried: as the system camera
(`com.oplus.packageName` com.oplus.camera: the OEM layer's `SetCameraMode()
find cameraMode failed`), plain (while building the SAT offline reprocess
pipelines), and with the collector's identity tags and `high_pixel_mode`
(after configure, as it starts the ToF controller). The lab restarts itself
each time. Not tried: stock's own stream set (YUV capture beside the RAW
streams). The likelier way: the collector's full-size RAW10 frame (feature
73 already takes one) processed here, which RAW/DNG in Pro needs too.

**The full-size RAW10 stream from the bridge (later that morning).** A
bridge session (test build; patch kept in `out/hires-wip/`) with no JPEG
stream, as the collector opens stock's `sat_photo_case`, configures and
previews: operation mode 0x8001, the whole preview request as session
parameters, the collector's identity, and the streams in the collector's
order (binned RAW10, viewfinder, a YUV capture surface on each physical
camera, the full RAW10 last). What it took:

- **The physical capture surfaces.** Without them the OEM layer crashed in
  `MultiCamUsecase::UpdateRTConfigStream` (a null pointer, at configure,
  logged as it started the ToF controller). The physical cameras here are
  public cameras too: their characteristics come from their own device
  (the logical device's `getPhysicalCameraCharacteristics` is for hidden
  ones), as the collector reads them.
- **The RAW10 rows.** 10240 bytes (the allocator's stride is bytes for
  RAW10), 62,914,560 bytes in all. `AHardwareBuffer` cannot map it in the
  bridge (libui finds no mapper in the bridge's library path and aborts in
  `openDeclaredPassthroughHal`), so the bridge maps the dma-buf itself.

What the frame is depends on what the requests say:

- A request to the full-size stream alone, without stock's decision tags:
  the **binned** 4096x3072 picture in the corner of the 8192x6144 buffer
  (the sensor does not switch), and the frame's result never comes (SAT's
  offline reprocess loses the request: `GetRequestObject return NULL`,
  `pApsSensorMode is NULL`); CamX's recovery thread aborts the provider about
  5 s later, unless the session closes first (it then closes cleanly).
- With a feature-73 decision in the requests (`com.oplus.sensor.mode.list`
  3,6, `com.oplus.sensor.mode` 3, AIS state, master pipeline, feature type,
  bracket, zoom feature) and the plan's tags, a preparation request before
  the capture as the collector sends it: CamX routes the frame to its
  `OfflineRaw2Raw` session, whose format converter is given a binned ZSL
  buffer (15,728,640 bytes, 62,914,560 required): an error buffer.

Stock's own feature-73 sequence switches the sensor (the full readout is the
preparation request's frame on a settled session). The next step is to copy
it exactly: a real 73 shot's `prepare-request.metadata` and
`frame-N.request.metadata` (the collector keeps them with `APS_KEEP_JOBS=1`).
It needs light enough for stock to plan 73 (a dark room at dawn plans 50).

**Matching the collector tag for tag (October 18, morning).** A kept job
of the collector's (a 2-DOL day decision, feature 50, at 1.5x:
`APS_KEEP_JOBS=1`, its `session.metadata`, `preview-request.metadata`,
`prepare-request.metadata` and `frame-N.request.metadata`) compared with
the bridge test's own requests (`HIRES_DUMP=1` writes them): the
collector's session parameters carry no decision (only the template and
the identity), its requests no single `com.oplus.sensor.mode`, its mode
list is `3,-1,2,2,-1,-1,-1,-1` (main sensor first, mode 3), and its
sessions have a 2-DOL short-exposure RAW10 (stream use case
0x0800000000010000). The comparison also found a bug in `setEntry`
(`cam-hal.h`): a new entry got only 64 bytes, so a longer one was dropped
silently. That dropped the 20-entry `com.oplus.MFSRCaptureEVList` here,
and in Pro the manual white balance's colour matrix (9 rationals) after
any switch back from auto. Checked after the fix (`wbtest.sh`, the app's
`manual` IPC): a 7000 K photo after 3000 K and auto has the mean colour of
one taken at 7000 K straight away (139/106/75 against 137/104/73). With all of these the same, at 1x and 1.5x,
the frame still goes to the `ZSLSnapshotFormatConvertor` with a buffer
from the binned ZSL pool (`OEM_CHI_BUFFER_MANAGER_format_37_wxh_4096x3072`),
and the OEM layer logs the shot as feature 73 with one frame. The preview
buffers fail for a few frames around the preparation request, as they do
around stock's full readout. So the difference is still unknown, and the
next step is still a real 73 shot's trace, in daylight.

## RAW in Pro mode: a DNG beside each photo (October 18)

Stock's Pro mode keeps a RAW with the JPEG; ours does too (the RAW chip).
Every camera offers RAW16 at its binned size (4096x3072; the front
3280x2464), Bayer, so the bridge (`OCAM_OPEN_RAW`, cameras with
`OCAM_HAS_RAW`) opens the photo session with a RAW16 stream beside the
JPEG one, asks the still for the lens shading map, copies the pixels out
of the HAL's buffer at once and sends them (`OCAM_RAW`: a memfd with
`struct ocam_raw`, the pixels, the shading map) once the capture's last
partial result is in: the neutral point, dynamic black and white levels,
ISO, exposure, focal length and aperture, besides the calibration from
the characteristics (both colour, forward and calibration matrices with
their illuminants). The engine writes the DNG (`dngwriter.cpp`, DNG 1.4,
uncompressed, as Android's DngCreator: the lens shading as four GainMap
opcodes in OpcodeList2, one per site of the 2x2 pattern) beside the photo,
same name stem. libraw (dcraw_emu) develops it with the JPEG's framing,
orientation and white balance. Pro mode with RAW on reopens the bridge's
session (the stream is set up at open). The 4 viewfinder buffer errors
around a Pro capture predate RAW (plain Pro runs show them too).

## Exposure compensation with stock processing; pinned-focus photos (October 18)

Stock's sun slider beside the focus ring, in Photo (and video): the app's
`exposureCompensation` (the camera's 1/6 EV steps, its EV range). Stock
keeps its processing with it: Camera2Impl's capture EV list carries the
compensation (QComPlatformDiff checks `mCaptureEvList[i] -
mExposureCompensation >= 0`), the preview has it as AE compensation, and
ApsProcessor tells APS `exposure_composition_from_app`. The decision's EV
list does not (all zeros at -2 and +2 EV). So here:

- the bridge's preview and basic photos take it as pro mode's EV (AE on);
- the stock session gets it at start (`--ev` through the supervisor and
  aps-photo-lab.sh to the collector's `APS_EV`) and live (`{"command":
  "ev"}` -> `<job>/ev`, polled with the live zoom): AE compensation in the
  preview, and `Plan::apply` adds it to each frame's EV and to
  `MFSRCaptureEVList`; the idle preview decides again;
- the worker reads it back (the first frame's compensation less the
  decision's EV), checks every frame against EV + it, and sends it as
  `exposure_composition_from_app`.

-2/0/+2 EV in Photo: 1/200 s ISO 500, 1/83 s ISO 1250, 1/33 s ISO 2000
(mean luma 45/105/152). A session that takes no live commands (a pinned
focus point) starts again with it.

Pinned focus had no stock photos at all: capture() queued them behind a
prewarm, which the supervisor refuses without a controlled session, and a
shot's own session inherited the prewarmed one's options (APS_OVERLAP_INIT,
APS_SHARED_RAW, APS_PIPELINE, APS_FAST_SHUTTER), which the lab refuses
without a prewarm. Now such a shot starts its own session at once without
them: ~14 s to the photo (a fresh session each time); live focus
(below) made that the exception.

### Live focus in the resident session

A tap now goes into the running stock session (`{"command": "focus"}` ->
`<job>/focus`, polled with zoom and EV): continuous AF and the AE meter on
a box an eighth of the frame wide around the point, both in the preview and
the captures (the regions' coordinates are the zoomed view's), the idle
preview deciding again; a long press sends the whole frame back (-1, -1).
Sessions stay controlled with a pinned point, so prewarming, the fast
shutter and pipelining keep working: photos after a tap take 2.8 s, as
others, at any zoom and on the front camera too. The supervisor holds live
settings until the job's directory exists (a command may come first). A
shot's own session with the point at its start remains only where the lab
has no live sessions.


## Long exposure (October 18)

Stock's long exposure mode, in the app: seconds (2, 4, 8 or 15) of the 4K
video stream (stabilised, 30 fps) blended into one photo by the engine
(`longexposure.cpp`): the average of every frame (silky water, crowds and
noise gone) or each pixel's brightest, the chroma of a 2x2 block from its
brightest frame (light trails, light painting). A frame's turn runs in row
bands on all cores; BT.709 video range to RGB at the end. The photo
(2160x3840 upright) comes ~0.2 s after the time is up, its EXIF exposure
the time it took. No frame alignment yet: a phone held still or rested.

Photos the engine encodes itself got no EXIF on a build without Exiv2 (the
OnePlus 13's): StillWriter now writes it itself (the phone, the time,
exposure, sensitivity, upright), with the TIFF IFD builder the DNG writer
uses (`tiffifd.h`).

## Panorama (October 18)

Stock's panorama mode, in the app: while "recording", the stabilised 4K
video stream is stitched as the phone pans (`panorama.cpp`), slit-scan
style. Each frame's motion along the pan and its drift across it come from
two gradient profiles (edge strength summed across, and along, sampled
every 4 px) matched against the last frame's (least mean difference over a
third of a frame, refined on a parabola to 1/16 sample). The first frame
is laid down once the direction shows (either way), then each frame's
middle quarter where the camera has got to, its rows offset by the drift,
32 px feathered into what is there; the canvas stops at five frame lengths
(or the shutter ends it), and the picture is cut to the rows every strip
covered. Held upright the pan runs along the frame's columns, so the
panorama is 3840 px tall. Offline, a simulated pan across a photo (both
ways, with a vertical wobble) comes back without seams; a phone lying
still finds no motion and makes none. Exposure and white balance are held
for the sweep (RECORD i[1]: AE and AWB lock). Not yet: the
lens-distortion correction, the guide line stock draws.

## Document scan (October 18)

Stock's SCAN DOCS, in the app (Scan mode): after the photo a review shows
the page's corners, found by `DocumentScanner` and dragged where they
belong, and three looks; Save scan writes `IMG_…_scan.jpg` (only the scan
stays: the photo goes to the trash). Finding the page, on a 480 px grey
copy: Otsu's threshold (the page brighter than what it lies on), the
largest bright region, the convex hull of its rows' ends, the extremes
along the diagonals, then each corner moved over the hull to the largest
convex quadrilateral (15-97% of the frame, else the whole photo). Cutting
it out: the unit square to the four corners as a projective map, bilinear
at full resolution (up to 4096 px), sized by the page's longer sides.
"Enhanced" and "Grey" divide out the page's light: the brightest of each
neighbourhood (the paper) of a 1/8 copy, blurred, each pixel over it, then
a curve that deepens the ink. A synthetic tilted page with a light
gradient (4000x3000) comes back with its corners within 17 px and white
paper. Not yet: text recognition (stock's Breeno scan), several pages.

## Portrait (October 18)

Stock's portrait blurs behind the person with depth from a second camera
and APS's bokeh; ours (Portrait mode) works on the finished photo, stock
processing's or the camera's: MODNet (Apache-2.0, ONNX, 26 MB, fetched by
install.sh at a pinned revision and checked) gives a person matte at the
shorter side 512 (`portrait-matte.py` on ONNX Runtime: the camera's venv,
else the assistant's; 0.12 s), and `Portrait::apply()` blurs the rest at a
quarter of the size as a normalised convolution (each pixel weighted by
how much it is background, squared, so the person's colour does not run
into the blur), three box passes wide by the chosen aperture (f/4, f/2.8,
f/1.4), and lays the person over it at full size through the matte. The
JPEG keeps its metadata (StillWriter::withMetadataOf, the stale thumbnail
unlinked). About a second more than a plain photo. A test portrait's matte
holds hair strands; a room without a person blurs almost everything. Not
yet: depth for other subjects (objects, pets), bokeh shapes, the blur
in the viewfinder before the shot.

## QR codes and the front camera's screen flash (October 18)

QR codes, as stock's camera finds them: in the photo modes the engine
looks at the newest viewfinder frame's luma (every other pixel of a large
one) every 0.3 s, one at a time off the GUI thread, through quirc (ISC,
vendored unchanged in `src/quirc`), mirrored codes too; a chip names what
it found, a link opening in the browser, other text copied. A rotated,
blurred, noisy code in a 1440x1080 frame reads, mirrored or not; the app
costs about 5% of a core with it on.

The front camera has no flash; as stock, the screen is one: white at full
brightness (through omarchy-mobile-controls serve, not remembered) for
0.7 s before the shot so the meter sees the lit face, back to the level it
had once the camera is in preview again (2.5 s at most).

## Hyperlapse (October 18)

Stock's hyperlapse runs in APS's video pipeline (APSSuperEISNode,
libhyperlapse picking frames from the gyro). Ours: a time-lapse with
stabilisation on ("Hyperlapse on") records from the video session with its
EIS, and of each stretch (speed / 30 s) keeps the frame that moved least
from the last kept one, by the gradient profiles of `framemotion.h`
(columns and rows, every 8 px, best offset within a quarter frame): the
stretch's best so far is held (its buffer not yet given back), the others
returned at once, and when the stretch ends the best goes to the encoder
as it is (zero-copy); the recorder then keeps every frame it is given
(`setSelected`). 15x for 6 s: 12 frames, one a stretch. Walking shots are
for the owner to judge.

October 19: the kept frames are also warped, as stock's are
(`hyperwarp.h`): the move from the last kept frame (the same profiles,
8 px steps) adds to a camera path, a smoothed path follows it (30% a
frame), and each frame is shifted onto the smoothed path inside a crop of
6% a side, scaled back to the frame (bilinear, both planes, written into
the camera's buffer before it goes to the encoder; ours until the encoder
lets go). `scripts/camera-stock/test/hyperwarp-test.cpp`: a non-repeating
scene panned 12 px a kept frame with up to 14 px of jitter: 9.8 px of
jitter between kept frames before, 3.9 after (the 8 px measuring step is
most of what is left). A still 15x hyperlapse on the phone: 17 frames in
9 s, clean.

## Filters, zoom ruler (October 18)

Colour filters, as stock's photo filters (Vivid, Soft, Warm, Cool, Mono,
Noir): each is gains, saturation around Rec. 709 luma, contrast around mid
grey and a lift, composed in the app into one 3x4 affine matrix
(CameraSession.colorFilter). The viewfinder shows it through a layer
(`preview-filter.frag`); a photo goes through the same matrix after stock
processing (and Portrait), re-encoded at quality 94 with its metadata.
`StillWriter::withMetadataOf` now copies APP1 (EXIF, XMP) only, the
original's ICC profile only where the encoder wrote none, and never the
MPF index (its secondary pictures are not in the new file): two ICC
profiles made exiv2 refuse the file. Mono: saturation 0; Vivid: 39% mean
HSL saturation against 25% for the original.

Stock's zoom ruler: dragging sideways along the lens buttons zooms
smoothly (a doubling every 120 px), a ruler of the stops above them.

## Dual view (October 18)

Stock's dual view films with the front camera and the back one at once. The
provider says which cameras may stream together (`getConcurrentCameraIds`,
`cam-client concurrent`): one pair, cameras 1 and 0, the front and the logical
back. Two bridges in two lab sessions ran them together: back photo session
and front preview, both photos full size (4096x3072, 3280x2464), and the back
in stock's video mode (0x800b, stabilised 1080p30) with the front's 1440x1080
viewfinder, each at its own rate (back 28-30 fps, the front 15 in a dark room,
as alone). A 960x720 front viewfinder is refused at configure (not a listed
size), so it stays 1440x1080.

- **The bridge** serves the second camera from a second `Bridge` of the same
  process on its own thread and socket (`OCAM_DUAL_SOCKET_NAME`,
  `omarchy/camera-dual.sock`), the same protocol; the vendor tags are loaded
  once a process.
- **The engine** (`DualCamera`) opens the front there in video mode's dual
  view, while the back records 1080p30 (`StockCamera::updateDual()`), its
  frames in a queue of their own that a second `Viewfinder` (`secondary`)
  shows.
- **Recording**: before each back frame goes to the encoder, the newest front
  frame is drawn into it (`DualCompose::compose()`, on the CPU, in the HAL's
  own buffer, mapped writable, between dma-buf syncs): picture in picture (a
  third of the short side, top right, a white frame) or split (the back's
  middle in the upper half, the front's in the lower, each cut to fill its
  half), as both show upright, as held when recording starts. Both 1080p
  layouts recorded at 30 fps with no frame later than 50 ms.
- **Photos**: a JPEG from each camera (the back's from the video session's
  photo stream), both read upright, the front's laid into the back's in the
  same layout, the result turned back to the back JPEG's own orientation so
  its metadata stays right.
- **Mirroring**: the overlay in the viewfinder is mirrored, as the front
  camera's preview always is; recordings and photos follow the Mirror chip
  (`mirrorFront`, off: as others see it), checked by correlating a recorded
  frame with the front's own photo (0.996 as it should be, 0.19 mirrored).
- **Limits**: 1080p30 only (the pair was tried at that size); the viewfinder
  places the front for the phone held upright, while a recording started
  sideways places it in the corner of the sideways picture.
- **Leaving it**: the front camera is closed and its release waited for
  (CLOSE with a cookie, CLOSED back) before Photo's stock session opens the
  back camera. Without the wait, two sweeps in five ended with the provider
  aborted by OPLUS's open watchdog (`otimer.cpp CameraTimerFunc() OPEN
  TIMEOUT!`): an open while the HAL still closed the other camera. The same
  abort hit test runs started while the last run's stock session still tore
  down; camtest's stop now waits for it.

## XPan (October 18)

Stock's XPan mode (`xpan_mode` in camera_unit_config): Hasselblad's 65:24
panoramic frame, in a colour or a black-and-white film look. Ours is a photo
mode on the same path as Photo (stock processing), with the photo cut to
65:24 as the other aspect ratios are (losslessly, `StillWriter::reshape`;
4096x1512 from the main camera, a tall strip held upright and a wide band
held sideways, as our 16:9 is) and the look as a colour matrix like the
filters (colour film: a little less saturated, warmer, more contrast; mono:
black and white with more contrast), shown in the viewfinder the same way.
The viewfinder's frame takes the strip's shape.

## Tilt-shift (October 18)

Stock's tilt-shift mode (`tilt_shift_mode`): the miniature look, a sharp band
across the picture and the rest blurred, more with the distance from it.
Ours is a photo mode on Photo's path (stock processing), the effect applied
to the finished JPEG (`TiltShift::apply()`, after Portrait's place in the
chain): two blurs of the picture at a quarter of its size (box blurs, three
passes, 0.6% and 2.4% of the short side), mixed in by the distance from the
band over a quarter of the picture (smoothstep), and the colours of a
miniature (saturation 1.25, contrast 1.06). The band is set on the
viewfinder (drag to move it, the chip for its width: half-widths 6, 10 and
16%), where a shader (`preview-tiltshift.frag`) shows the same blur and
colours on the GPU. The band is across the screen; the phone's turn when the
shutter goes and the JPEG's own orientation (its pixels stay as stored)
place it in the picture, so a photo taken sideways has it across the
picture as held. The blur helpers are shared with Portrait (`imageblur.h`).
Back cameras only.

## ID photo (October 18)

Stock's ID photo mode (`id_photo_mode`): the person over a plain background,
cut to an ID photo's size. Ours (`IdPhoto::apply()`, where Portrait's helper
is installed) takes the finished photo upright, Portrait's matte of it
(MODNet), finds the head (the person's width row by row from the top, the
widest before the neck narrows), cuts around it (the head, taken as 1.3
times as tall as wide, about two thirds of the photo's height, its top a
tenth down, centred) and lays the person over the colour (white, blue, red,
grey) at the size (1 inch 25x35 mm, 2 inch 35x49 mm, passport 35x45 mm) at
600 dpi. MODNet finds bits of foreground in a scene with no one in it, as
confidently as a person (its matte is nearly all 0 or 1), so the photo is
made only for one region holding most of the matte, at least a twelfth of
the picture, down to its bottom edge (a framed head and shoulders); else the
shot fails with a message. The viewfinder shows an oval for the head.

## Text (October 18)

Stock's Text mode: the words in the viewfinder, read on the phone, to copy.
Ours reads the viewfinder as shown (`lensView` grabbed at about the preview's
resolution, 1440 on the long side) with tesseract 5.5.3 and its English data
(`tesseract IMAGE stdout -l eng --psm 3`; the Arch Linux ARM packages
tesseract, tesseract-data-eng and -osd, leptonica and openjpeg2, installed
from their signed packages with no other package changed), and shows the
text in a sheet to select from or copy (`wl-copy`); no photo is kept, as on
stock. A generated page of 1080x1440 read without a mistake in 0.36 s; from
the shutter to the sheet about 1.6 s. The mode appears where tesseract is
installed; back camera only (the front's viewfinder is mirrored). IPC:
`textMode(on)`, `text()`.

## Live photos (October 18)

Stock's live photo (`com.oplus.camera.feature.live_photo`): a moving moment
with each photo. Ours, in Photo mode (the Live chip): while it is on, the
engine keeps a copy of the viewfinder's frames (NV12, the last 2 s, about
150 MB at 1440x1080) on the camera thread; a shutter takes them, and the
frames after it until the viewfinder pauses or 1.5 s; a pool of one thread
encodes them (`VideoRecorder::encodeClip()`: the hardware H.264 encoder at a
fixed 30 fps, MP4 tagged with the photo's turn), and the photo, when it is
saved, waits for its clip (each shot carries its own, so clips cannot swap)
and is written as a motion photo, Google's format which galleries read
(`MotionPhoto`: GCamera MotionPhoto and MicroVideo XMP, the container
directory, the MP4 after the JPEG; `IMG_*.MP.jpg`, as Pixels name them). The
roll shows LIVE on them and plays the moment over the photo (the clip copied
out once to the cache). With stock processing the viewfinder pauses for
about 1.3 s at the shutter (stock's burst has the sensor), so the clip is the
2 s before the photo and ends on it, not 1.5 s either side as stock's own
video stream gives; no sound yet.

## Watermark (October 18)

Stock's photo watermark (Hasselblad's, in several styles); ours is plain: a
white band under the picture as it shows (a tenth of its short side), the
phone's name on the left (the device tree's model up to its model number:
"OnePlus 13") and how it was taken on the right from its EXIF (focal length
as 35 mm film's, aperture, shutter, ISO; a small reader in `watermark.cpp`,
the phone having no Exiv2), the name shortened where they would meet. It is
drawn upright and turned back to the JPEG's own orientation, its metadata
kept; after the photo's cut to its aspect ratio, so it sits under the
picture as saved. The Watermark chip in the photo modes (not ID photos or
scans).

## The thumbnail at the shutter (October 18)

Stock's thumbnail shows the new photo the moment the shutter goes, while
it is processed. Ours showed it when it was saved (2.5-3.3 s with stock
processing). Now each shutter takes the newest viewfinder frame (as the QR
reader looks at it: mapped, about 240 pixels across, upright as the
viewfinder shows it, mirrored on the front camera), saved to the cache in
a few milliseconds; the thumbnail shows it with a turning arc while photos
are processed, then the saved photo.

## One camera session closed before the next opens (October 18)

OPLUS's layer times opens and closes (`OemLayer::OTimerNotification`, the
"OPEN TIMEOUT!" watchdog) and does not survive one session opening while
another still closes: either the open watchdog aborts the provider, or the
close finds the timer's mutex destroyed (`OemLayer::close` ->
`TimerDeleteThread` -> `pthread_mutex_lock`, SIGSEGV). Three ways the app
did it, all closed now: Photo's stock session started straight after the
bridge's session (video, say) was dropped, without waiting for the bridge
to close (the switch back from video: one crash in four); dual view's front
camera dropped the same way before Photo's session opened; and test runs
started while the last run's stock session still tore down. The bridge's
session now always closes with a cookie and the stock session starts on its
CLOSED, as the switch from the basic preview always did; the front camera
waits for its CLOSED too; camtest's stop waits for the teardown. Mode
switches now show the last picture blurred until the new frames come
(about 3-3.8 s), front and back a blurred turn of it.

## Slow motion still hangs the GPU now and then (October 18)

The hang of October 16 is still there: in a sweep this morning a 240 fps
session hung the GPU about 8 s in (`a6xx_gmu_set_oob: Timeout waiting for
GMU OOB set GPU_SET`, then `hangcheck detected gpu lockup`, offending task
Hyprland) and Hyprland asserted on the reset (`CHyprOpenGLImpl::begin`); the
session's watchdog started it again. Once in about fifteen 240 fps sessions
today, never at other rates. The test sweep leaves slow motion out unless
SLOWMO=1. Leads: the GMU's out-of-band wakeups failing under the high-speed
session's bandwidth, so a GPU power or bandwidth floor while one runs.

**Later (image test108).** The GMU failures logged on this phone all come
at its transitions: the slow-motion hang's `GMU OOB set GPU_SET` timeout,
a `GMU firmware initialization timed out` on a resume, and a
`HFI_H2F_MSG_GX_BW_PERF_VOTE` that got no answer. A loop of 240 fps
sessions in the test app (`slowloop.sh N [hold]`: switch to 240 fps,
record 3 s, back to 1080p30) ran 45 sessions with msm's sysprof held at 1
(the GPU powered and out of inter-frame power collapse: `gpu-no-ifpc.py`)
and 45 without it, and neither hung. So the hang does not come back in that
loop on this kernel. The app now holds sysprof itself for sessions at 120
fps or more (`GpuAwake`, 67e91d9), as a precaution that costs only the
GPU's idle power while one runs. The sweep with slow motion
(`SLOWMO=1`) passes.

## 50 MP photos (October 18, later)

**The full readout comes from the collector, not the bridge.** Feature 73
forced onto a 2-DOL day decision in the collector (a lab experiment at
first) gave a real 8192x6144 frame even in a dim room. All four quadrants
of the frame have content, while the bridge's attempts got the binned
picture in one corner. It is quad-Bayer: 2x2 cells of one colour, RGGB at
the cell level (`SENSOR_MODE_FULL_QBC`). What the bridge never had, and
the collector's sequence has: the settle requests with the 73 state, the
preparation request (which is the full readout), and the four precollected
2-DOL requests before the full-size one. In the bridge, only stock's tags
(bracket 25, five frames, four precollected) still got the binned ZSL
buffer.

**CamX does not remosaic it here.** A full-size YUV output in the same
session (stock's Hi-Res capture surface) configured, but the request never
completed (`MCXSuperFG: No matching internal links`). A full-size RAW16
output (stock's `capture_raw_mfnr`) returned the same quad-Bayer cells,
unpacked. APS's decision in Hi-Res mode (`capture_mode` `aiHighPixel`)
still planned feature 50: stock's Hi-Res needs APS set up for it (its
8192x6144 picture size, `ai_high_pixel_enable`), not tried.

**How a 50 MP shot runs.** The app's capture command says `hires` (the
"50 MP" chip, Photo at 1x on the back camera). The supervisor writes
`<job>/hires-N`. The collector turns that shot's decision into stock's 73
plan (`Plan::toHires`: 2-DOL day decisions, features 50 and 74; a 73
stays) and marks the shot (`hires-shot`). The worker makes the same change
to its own decision (`ApsRawCapture.hires`; the preview's carried decision
after such a shot counts as issued too), so APS processes the shot as 73
and makes its 12 MP photo. The collector keeps the full readout beside the
shot (`hires-full.raw10`, its result metadata).

**The 50 MP photo** (`HiRes::compose`, in the app). It is APS's photo
upscaled twice (tone, colour, noise reduction and HDR from stock), times
the fine detail of the full readout's green, in linear light:
`(G - low) / low`, with `low` the readout's green low-pass at the 12 MP
scale. Green at the red and blue cells comes from the nearest greens across
and down, weighted toward the smoother direction. APS's photo and the
readout line up exactly: same orientation (EXIF turns both), and phase
correlation at the 12 MP scale finds no offset. Detail within the sensor's
noise is let go: a soft threshold at 0.6 sigma, from the result's noise
profile scaled to twice the binned mode's variance. That was picked from
four variants at ISO 930: without it the photo is grainy, and at 1.2 sigma
with four times the variance little detail is left. The JPEG (quality 92)
keeps APS's metadata, its size fields set to 8192x6144. Indoors at ISO
930, the panel lettering and a barcode read clearly sharper than in APS's
photo upscaled. In the installed app, the photo is saved 3.8-4.3 s after
the shutter.

The bridge's own hi-res sessions (the experiments above) are taken out
of it (5de16cc).

**Limits.** In dim light stock plans no 2-DOL shot (48 or Night), and
those shots stay 12 MP. Stock's own Hi-Res (APS's remosaic and multi-frame
noise reduction at 50 MP) would be better than one readout's detail on top
of a 12 MP photo, in low light most of all.
(Superseded the same afternoon by APS's own upscale in a session of its
own, below; this composite is now a lab variant.)

## 50 MP as stock's Hi-Res: APS's own upscale (October 18, afternoon)

The 50 MP photos above were 12 MP in dim light, and stock's Hi-Res is
better there. How stock's Hi-Res runs (the unit SDK, `HighPixelMode`,
`ApsProcessor`; its decision rules decoded from
`oplus_camera_preview_decision_config` with the worker's `--decision-config`):

- APS is initialised for it: `capture_mode` and `camera_feature`
  `aiHighPixel`, `high_pic_size_enable` 1. Its preview decisions carry
  `mode_name` `high_pixel_mode`; the SDK sets no Hi-Res request tag on the
  camera (`com.oplus.high.picsize.enable` belongs to another mode).
- In bright light (`PREREQUISITES_QUADCFA`: lux index under 240, DRC gain
  under 4.0, dark-boost gain under 1.5; odm's `dodgemain` tuning,
  `RMSC_MFNR_*`) it plans feature 59, REMOSAIC_MFNR: three full-size RAW16
  frames (`capture_raw_mfnr`), remosaiced and merged. Otherwise the
  Turbo HDR branch: in this room (lux index 318, ISO 443) feature 48 without
  2-DOL (`ALGO_TURBO_HDR_DAYTIME_NOLINT`), five binned frames, and APS's
  upscale node (`UP` in its list) makes the 50 MP picture. The dark-scene
  output size override (`com.oplus.high.pixel.dark.env.*`) is not
  configured on this phone: dark scenes are 50 MP too.

APS's upscale beats any upscaling of ours: asked for 8192x6144 in a shot's
`output_width`/`output_height`, the photo comes back at that size in the
time of a 12 MP one, and at 100% its lettering and barcodes are as sharp as
the full-readout composite's and cleaner (less grain), and clearly sharper
than the 12 MP photo upscaled by Lanczos with sharpening.

**The crash, and per shot again.** A 50 MP shot in an ordinary session
crashed APS one or two shots later (`SIGSEGV` in `refineProcess` ->
`faceRelatedProcess` -> `scaler`; tombstones from
`scripts/camera-stock/lab-tombstoned.py`, started with `nsenter -t LABPID
-m -p -r -w`). The mask refinement sizes its mask from the output (a
quarter of it: 4096x3072 for a 50 MP output, 2048x1536 normally) and
resizes into a buffer sized from the input, so it overran the buffer and
faulted whenever the overrun reached an unmapped page. Neither stock's
`high_pic_size_enable` at init nor `original_output_width`/`_height` (which
that code reads) changed it. 50 MP shots therefore leave
`aps_algo_mask_refine` out of the list APS runs (the decision keeps it).
With that, eight 50 MP shots in a row and mixed 12/50 MP sequences in one
session ran without a crash, and a 50 MP photo's tone matches a 12 MP
shot's (scaled down, its difference from one is that of two 12 MP shots:
RMSE 0.0466 against 0.0465). Here the mask refinement had no distortion
correction or faces to work on. (For a few hours the chip was a session of
its own with `high_pic_size_enable`, as stock's Hi-Res mode; that turned
2-DOL decisions off, so the full readout was lost, and it was not needed
once the mask refinement was out.)

**How it runs now.** The 50 MP chip (Photo, 1x, back camera) marks single
shots in the ordinary Photo session, so turning it on costs nothing. The
collector picks each shot's way as stock's Hi-Res does: in bright light
(`Plan::brightForHires`, stock's own lux index/DRC/dark-boost thresholds
from the decision's readings) and on a 2-DOL day decision, the full
readout of the section above (feature 73, `HiRes::compose` in the app:
real detail, the nearest we have to stock's remosaic MFNR); otherwise the
plan stays and APS makes the photo at 50 MP itself (`hires-upscale`: the
worker asks for twice the input size and leaves out the mask refinement).
In the installed app such photos are saved 2.9-3.4 s after the shutter.

**Stock's own bright-light Hi-Res, for later.** With the preview frames'
lux index set to 150 (the `AECLuxIndex`, `statsaec.AecLux` and
`rawhdr.isp.luxindex` entries of a kept job's `decision-preview`), APS in
`aiHighPixel` mode plans feature 59 (`ALGO_QUADCFA_MFNR`): three RAW16
frames, none precollected, sensor mode 0, algorithms
`aps_algo_mfnr,aps_algo_cfr,aps_algo_upscale`, scene 32 (Photo mode plans
2-DOL 50 on the same frames). The SDK routes 59 to `capture_raw_mfnr`
(RAW16 8192x6144) in stock's `ai_high_pixel_case` session; our
`sat_photo_case` full readout is quad-Bayer, and whether that session's
frames come remosaiced is untested. Doing 59 needs that session (and APS
initialised in `aiHighPixel`, whose dim-light plans then ask for binned
RAW16 too).
Which session that is: camera_unit_config lists `high_pixel_mode` under
`rear_main`, and the SDK maps `rear_main` to camera 0
(`CameraCharacteristicsHelper.REAR_MAIN_CAMERA_ID`), the same logical device
as Photo, with `ai_high_pixel_case`'s streams only (viewfinder, binned
RAW16 and RAW10, full-size YUV and RAW16, no physical ones). A probe
(`cam-client hires 0 FRAMES OUT`: those streams but the YUV, operation mode
0x8001, the preview template as session parameters) configured, but CamX
chose its multi-camera usecase (`MultiCameraReprocessRealtime`, "null
stream" for the physical inputs) and the provider died at the eighth
viewfinder frame. Stock selects a single-camera usecase through session
parameters not known here (the earlier `SetCameraMode() find cameraMode
failed` points the same way). Stock sets `com.oplus.camera.mode` to the
mode's name at configure (`BaseMode`: `getModeName()`); with
`high_pixel_mode` (and the collector's package identity) the OEM layer
crashed at configure instead (`MultiCamUsecase::UpdateRTConfigStream`, a
null stream looked up by camera id). With all four streams on physical
camera 2 as well (camera_unit_config's `var_camera`), the session
configured and the sensor started (three shutters), but no result came
back and requests then blocked; with the binned RAW10 in every viewfinder
request too, each of those buffers failed (`CAM_PREVIEW_STREAMS=0,2`). A
verbose CamX log (`logVerboseMask=0x10080` in the lab's
`camxoverridesettings.txt`; the lab installs that file into its vendor
overlay and leaves it there, so remove it from
`/run/cam-hal/vendor/etc/camera/` afterwards) shows why the full-size
RAW16 never comes: the OEM layer makes it offline from the realtime
pipeline's RDI buffer of the same frame (`[TBM_RDI_0] Wait for target buffer
of seqId 8 timedout`, `CreateInputResourceForOffline failed`), which never
arrives, with or without the 59 plan's tags in the requests
(`CAM_PREVIEW_TAGS`, `CAM_CAPTURE_TAGS`, `CAM_CAPTURE=3`); the viewfinder's
buffers fail now and then too. With stock's fifth stream (the full-size
YUV, `CAM_HIRES_YUV=1`) it is the same, and with the binned RAW16 and RAW10
in every viewfinder request (`CAM_PREVIEW_STREAMS=0,1,2`) those fail the same
way (`CreateInputResourceForOffline failed` for frames 0, 1): in this
session every RAW output is made offline from realtime RDI buffers that are
never filled, so the realtime raw feed is not set up at configure, by
something stock passes that these probes do not. (The OEM layer's `Fail to
matched operation:32769, from json file` is its
`isSupportReturnPrivateChiPhyMetaEarly` lookup, not the use case.) Each
stall needs the provider restarted (`/tmp/camtest/hrprobe.sh`-style runs
restart it). A
trace of stock's Hi-Res session (stock Android) would
show the streams and requests that make the sensor deliver.
Test: `scripts/camera-stock/test/hires-seq.sh h p h h p` (harness app).

### Stock's Hi-Res session, traced (October 18)

A third stock run ([recovery](recovery.md), "Third stock run") traced the
stock camera's Hi-Res mode in daylight (lux index 187): four 8192x6144
photos by the owner, then two more taken over adb with the camera service's
tag monitor armed. The trace and photos are in
`out/stock-hires-20261018/` (stock's data, kept off git); the tools are in
`scripts/camera-stock/stock-trace/`.

- **The camera:** stock opens **camera 2** (the rear main lens as its own
  device: 4096x3072 active array, 6.06 mm, not a logical camera), not
  camera 0 with physical streams as our probes did.
- **The session:** operation mode 0x8001 and five streams in this order:
  1440x1080 YUV (an ImageReader, CPU and GPU read), 4096x3072 RAW16,
  4096x3072 RAW10, 8192x6144 YUV, 8192x6144 RAW16. The preview requests
  (158 entries) carry `com.oplus.camera.mode` = `high_pixel_mode`,
  `com.oplus.aps.feature.type` 59, `com.oplus.sensor.mode.list` [0 -1 ...],
  `aps.sat.snapshot.master.camIndex` 0, `enableMFNR` 1 and
  `availableStreamMap` (Photo mode sends the last two as well).
- **The shot:** three requests in a row, each to the viewfinder and the
  full-size RAW16 only (stream ids 0 and 4), with: capture intent
  STILL_CAPTURE; aberration, edge, hot pixel, noise reduction and shading
  HIGH_QUALITY; lens shading map on; tonemap GAMMA_VALUE; AWB lock on;
  `com.oplus.MFSRFrameNum` 3, `capture.request.num.list` [3 0],
  `capture.request.idx` 1, 2, 3, `CustomNoiseReduction` 102,
  `supernight.mode`, `night.offline.r2y`, `burst.capture.type` and
  `remotedump.path` 0, and `outflash.flashtype` left out.
- **What the sensor does:** for those three frames only, the results show
  sensor mode 0 (`sensor_meta_data.current_mode` 0, `sensorbps.mode_index`
  0, `sensor.mode.list.result` [6 ...]), `sensor.qcfafactor` 2, a raw size
  of 8192x6144, `OfflineCamera.NumHWInputFrames` 3, `feature.frame.type` 1
  and `aec.binningfactor` 0.7; the next frame is back in mode 1 (4096x3072).
  The sensor switches to its full readout per request, inside one session.

**In our lab** (`scripts/camera-stock/test/hrstock.sh`, cam-client `hires`
with `CAM_STOCK_LAYOUT=1`: camera 2, stock's streams and order, stock's 92
preview vendor tags, the shot's tags): the full-size RAW16 came back for
all three shot requests, 8192x6144, a remosaiced Bayer mosaic (2x2
period, black level about 64), real detail at 100%. The viewfinder buffers
of those three requests failed (error 4) and the viewfinder ran slowly
before the shot (2 of 8 frames back); stock's own viewfinder is an
ImageReader drained at once, which the probe's buffer accounting may not
match. Left to do for stock's Hi-Res in the app: a Hi-Res session on
camera 2 in the collector (APS initialised in `aiHighPixel`), the three
RAW16 frames to APS's feature 59 (`mfnr,cfr,upscale`), and the viewfinder
kept running through the shot. The streams' order does not matter: with
the binned RAW10 listed first (`CAM_STOCK_LAYOUT=raw10-first`, the order the
collector's sessions use) the full-size RAW16 came all the same.

**In the app (the 50 MP chip's default since October 18; per-shot 50 MP in
the Photo session with `OMARCHY_CAMERA_HIRES_SESSION=0`):** the chip opens a
Hi-Res session of its own, as stock's mode (zoom held at 1x, 1.1 s to switch
in, 1.25 s back): the supervisor's and
photo job's `--hires`, the collector's `--stock-sdk-hires-session` (HAL
camera 2, operation mode 0x8001, `com.oplus.camera.mode` high_pixel_mode,
stock's five streams with the full-size RAW16 first; camera 2 lists 8192x6144
only among its RAW sizes, not its stream configurations) and the worker in
APS's `aiHighPixel` capture mode (camera_id 0, logic_camera_id 2, camera
type rear_main, mode high_pixel_mode, `camera_feature` aiHighPixel,
`high_pic_size_enable`). In the window's daylight (lux index 187) APS plans
59 (`ALGO_QUADCFA_MFNR`: three RAW16 frames, none precollected, sensor mode
0, scene 32, `mfsr_frame_count` 3, `mfnr,cfr,upscale`); the collector takes
them from the full-size stream (with `MFSRFrameNum` 3 and
`CustomNoiseReduction` 102 in the requests, as stock's) and APS runs its
offline MFNR scene (MFNRInit, MFNRProc, MFNRUninit), rectify, CFR and
upscale: 3/3 shots, each an 8192x6144 JPEG 3.1 s after the shutter. With the
preview frames' lux index set to 400 (`luxpatch`-style, offline decisions)
the same session plans 48 instead (`ALGO_TURBO_HDR_DAYTIME_NOLINT`: five
RAW16 frames, four precollected, bracket 25, `turbo_hdr,cfr,mask_refine,
upscale`): binned frames from before the shutter, upscaled; at 600 and 900
stock's night burst (`ALGO_TURBO_HDR_NIGHT`: eight frames after the request,
bracket 28, two of them darker, meta index 7, Turbo RAW scene 3, a 213 ms
night exposure). All three are taken: the session's stream 0 is the binned
RAW16 (the 48 plans and their precollected frames), every frame of a 59 shot
goes to the full-size RAW16 stream (as feature 73's full readout does), and
the dim plans are made 8192x6144 by APS's upscale (stock's Hi-Res picture
size, `com.oplus.high.picturesize`, in every light; mask refinement left out,
as for the per-shot upscale). Measured: 59 at 3.0 s, the five-frame 48 at
3.6-3.8 s, the burst at 3.7-3.8 s, all 8192x6144 (the dim ones with the lab
hook `APS_TEST_LUX=N`, which makes every metadata the worker reads report lux
index N).

Found on the way (October 18, both in the installed app too):
- The front camera's photos failed every time: its five-frame plan now ends
  with the preparation's exposure (precollect observed 5 of 5, that
  request's preview an ERROR buffer), which the worker took for an
  uninspected rejection. It is checked as a prepared sequence now (the
  preparation result's exposure must be the last frame's), as the rear's.
- The telephoto's Hybrid RAW (63) can carry CFR too
  (`aps_algo_hybridraw,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale`,
  at 10x and 30x on a backlit window): accepted beside the list without it.

How the request was caught: `dumpsys media.camera -m TAGS` makes the camera
service log every change of the named tags in requests and results (the
"Monitored tag event log", the last 100 events). Calibrate first: drop the
tags that change during plain preview (`mon-calib.sh`, 39 here), then arm
the rest (1292) and press the shutter with dumps right after
(`mon-shot.sh`). The tag list must not contain "3a" anywhere: the service
reads that as its 3A shorthand and cuts the list there
(`com.oplus.camera.3a.sync.debug`).

Stock's daylight telephoto in the same run (seven shots at 10x and up)
was feature 64 every time (`capturenum 7 zslnum 6`), processed in the
background up to a minute after the shots. At 10x stock's hybrid RAW
crops 2048x1536 (`target crop region: (1072, 808, 3120, 2344)`, "go to
3m") and feeds 16 EV0 patches (4x4) to the NPU model (`v1.1.1.0523_q_225172`
through `/odm/lib64/libODNN.so`), the same 4x4 grid of 640x480 patches as
ours ("Feature 64's bands"). So the bands are not the grid or the crop:
the model's output loses the same rows (353-383, about one 32-row tile) of every
patch in our NPU setup only; 64 stays taken as 63 here.

## The video codec's firmware watchdog (October 18)

In a mode sweep, the dual-view split recording failed ("The video did not
finish writing"). Iris had logged `skip power collapse ... failed to
suspend`, then `received watchdog interrupt`, a system error 0x5000001 and
an LPI handshake timeout. During the next sweep, about a minute later, the
phone rebooted, with nothing logged at the end (ramoops does not survive
here). The only earlier Iris watchdogs were in one boot on October 15. The
sweep passed in full on the fresh boot. So it is rare, it is in the
encoder's power collapse, and it can take the phone down: worth a look if
it comes back.

A closer look (the kmsg keeper's `kernel-warnings.log`): the firmware was
already busy and silent for the driver's 1.5 s autosuspend delay when the
power collapse was tried (`wfi=0x0, idle=0x0`: it skipped without telling
the firmware anything), and its own watchdog fired half a second later, so
the firmware hung first; power collapse only noticed it. The driver's
recovery (`iris_sys_error_handler`: power off, at once power on and boot
again) then met an MNoC LPI handshake timeout on the way down, a second
system error (0x5000003) four seconds after, and the phone kept running
for about 50 s before it reset with nothing logged, while the next sweep
began (whose Live photo encodes a clip). The likeliest cause of the reset
is the codec being powered up and used again after a power-off whose NoC
handshake never completed. Twenty dual-view recordings in a row (split and
picture in picture, 8 s each, `test/dual-loop.sh`) gave no Iris message at all.
Not changed: without a way to bring it on, a driver change (refusing to
power the codec again after a failed handshake, until a reboot) could not
be checked.


## The grow-light run, and the camera with the screen dark (October 18, evening)

The owner took four 10x photos under a strong grow light with the harness
app (stock's daylight telephoto plan kept, `APS_HDR_FUSION_TELE=1`, and a
preloaded probe of ODNN's tensor calls). All four planned 63, not 64: the
grow light did not reach 64's lux index either, so 64 still needs
daylight. All four came out black. The probe did it: with it, every model
run failed (`Execute error 6`, ODNN's `dynamic_cast<QNNIONTensor*>` null in
`RunSession`); the same shot without it was a normal photo, and an empty
preloaded library changed nothing. Its `dlsym(RTLD_NEXT)` found nothing
(the hybrid RAW library dlopens libODNN.so locally), and even with the
real functions resolved by the library's handle the runs failed. So the
earlier finding that the 64 model's registered outputs "stay zero while
watched" was the probe's doing too. The probe is gone from the lab; a
next look at 64 must not interpose ODNN.

The first grow-light try ended with the phone asleep under the
always-on clock while the stock session streamed: the camera then hung at
"starting the camera" and USB stayed dead until a forced restart.
Suspending under a live session warns `cam_cc_titan_top_gdsc status stuck
at 'on'` (genpd's noirq power-off) and the ISP reports a SOF freeze on
resume. Hyprland keeps the camera's window on its workspace with the
display off, so the app went on running. Now (11fe874), as Android pauses
a camera app with the screen off, the session stops while the screen is
off or shows the always-on clock, once the photos taken are saved (a
sleep inhibit file holds the phone up for those); and the screen stays on
in the viewfinder, as stock's camera keeps it: an idle inhibitor while
recording and for two minutes after the last touch or shutter. The
suspend adapter refuses while the camera block is powered (0485172).
Headless IPC tests with the screen dark set `OMARCHY_CAMERA_IGNORE_SCREEN=1`
(camtest.sh, volume-keys.sh).

## The viewfinder's 20 fps is not the light (October 19)

`scripts/camera-stock/test/preview-fps.sh` (installed app, desktop account,
lab copy of the settings): 20 fps in the night's lamp light (lux
index 351, ISO 2400, 14 ms) and still 20 fps in the morning (lux index 330,
ISO 436, 8.3 ms); the single-camera Hi-Res session 21-22 fps in both.
Nothing on our side holds the HAL (`APS_FENCE_TIMING=1`): no preview buffer
carries a release fence, and its buffer requests are answered at once with
about 75 of the pool free. Each submission still blocks about 50 ms
(`APS_SUBMIT_TIMING=1`): the HAL keeps about six requests in flight, each
about 290 ms from submission to its result, of which exposure to buffer is
about 105 ms (three frames). So it is the requests' path through the HAL,
not exposure or our client. Our idle requests name only the preview
stream (the zero-lag RAW ring is the HAL's own).

Stock's camera service dumps from its Hi-Res run (October 18,
`out/stock-hires-20261018/trace`, 30 fps) list its in-flight requests: 6
or 7, of which 2-3 already exposed. So stock keeps about 4 requests ahead
of the sensor (about 133 ms) and each completes in 200-233 ms; ours keep
about 6 in flight at about 290 ms, the HAL refusing a seventh (submissions
block), and leave one sensor slot in three empty. Post-exposure time is
about the same (about 105 ms here). Our own counts (`APS_FENCE_TIMING=1`,
at each submission): 5.5 in flight before it (6.5 after), 2.0 of them
exposed: about the queue stock keeps. So the HAL holds as many of ours,
but they need more lead time before their exposure (about 4 waiting take
about 200 ms here, 133 ms for stock), and one sensor slot in three goes
without a request. Not settings parsing (`APS_REPEAT_SETTINGS=1`: the same
20 fps). The standard controls match stock's last preview request
(dumpsys: PREVIEW intent, AE on [15, 30], continuous-picture AF, FAST
edge/noise/hot-pixel/tonemap, OIS on, video stabilisation off): ours are
the HAL's PREVIEW template with only zoom, the AE range and face detection
(off; stock SIMPLE) set. Left: the vendor tags. Next: stock's exact
preview request replayed through the lab client
(`scripts/camera-stock/test/hrstock.sh`, CAM_PREVIEW_TAGS from
`stock-trace/request-tags.py`) and its frame rate against ours.

**Solved the same morning: the CPU clocks.** With both CPU clusters held
at their maximum the viewfinder ran 30.0 fps (longest gap 34 ms) and the
queue matched stock's (6.0 in flight, 2.7 exposed, a submission every
33 ms). Stock's exact preview request through the lab client
(`hrstock.sh`, stock's vendor tags) ran 21.6 fps like ours: the requests
were never the difference, Android's CPU boost for its camera HAL was.
Floors: 1.7 GHz still 20 fps, 2.2 GHz 30; the six-core cluster carries it
(29 fps with only its floor). The supervisor now holds both clusters at
2 GHz or more (2.23/2.25) for a stock session's life and puts the
minimums back after (`APS_CPU_FLOOR_KHZ`, 0 for none), as the bridge does
for 8K: 30.0 fps in Photo and in 50 MP, and a 12 MP stock photo in 2.4 s
(3.9 s before).

Zoom sweeps with the floor (October 19 morning, indoor light, as the desktop user):
30 fps at rest at every zoom but the ultrawide (about 27 at 0.6x, its
longer exposures); while the zoom moves, 2-second windows of 24-26 fps
with single gaps up to about 100 ms, mostly through the telephoto range
and across tele and main (SAT's two-camera frames, some held back by the
green guard); no session restarts in a 1-10-0.6x sweep. The hand check is
whether that reads as smooth.

## Green and ghosts at 3.1x on a monitor (October 19)

The owner's photos of the viewfinder at 3.1x on a close monitor: a double
image (two lenses' views blended out of register) and large flat-green
areas; that session logged over 500 green two-camera frames, and the guard
let the lasting ones through (green that stays counts as the scene's after
15 frames, for a monitor's own green text). `APS_FENCE_TIMING=1` now also
logs the cameras each preview frame came from (SAT's ActiveCameraMask:
0x1 main, 0x8 telephoto). On the room scene at 3.1x the HAL ran the
telephoto alone (0x8) in one session and main+telephoto (0x9, the blending
state) in others, so which it picks varies (focus, light); 3.5x and up
settled on the telephoto. Stock's 3x is 3.038 and its request carries
`com.oplus.light.sensor.lux`; sending that (`APS_SAT_LUX=N`, a lab switch)
did not decide the lens (one run each way). The vendor tag list
(`out/lab-1019/camera.vendor.tsv`) has SAT controls stock's request leaves
unset (`com.qti.chi.transitionMode.TransitionMode`,
`com.oplus.aps.sat.preview.sensors.mask`, multi-camera `LowPowerMode`).
Next, with the monitor in view: count two-camera and green frames per
candidate (`/tmp/camtest/zcams.sh`-style), and the guard's long-run rule
for two-camera frames only.

Later that morning, the phone propped at the monitor where the owner's
test showed it, SAT in its two-camera state (0x9) at 3.1x and 3.3x in
every run: at the app's 1440x1080 viewfinder the guard saw 200, 1, 0 and
300 green frames in four runs, at stock's own preview size (1920x1440,
`APS_PREVIEW_WIDE=1`) none in four. 30 fps and photos (1x, 3.1x) hold at
it, so a 4:3 viewfinder now asks stock's size for its stock sessions
(stockapsjob.cpp). The double image did not show in this placement at
either size (the screen's text single and sharp in screenshots of the
viewfinder); it is SAT's blend out of register at some distances, still
to be caught (`APS_FENCE_TIMING=1` is on in the ready file until the next
boot, so desktop sessions log the lenses).

## Soft above 10x: focus distance and binning, not a missing sensor mode (October 19)

The owner found 10x and up soft on a monitor's text. The lenses' closest
focus (`lens.info.minimumFocusDistance` in each physical camera's static
metadata, calibration "approximate"): main 10 diopters (0.10 m), ultrawide
25 (0.04 m), telephoto only 1.72 (0.58 m). So text nearer than about 60 cm
cannot be sharp through the telephoto. From 3.1x to 10x SAT can keep the
main camera streaming too (mask 0x9; once with the telephoto pinned at
1.72 dpt), but from about 15x it ran the telephoto alone (0x8) in every
run, whatever the distance.

In-sensor zoom (the telephoto reading a full-resolution 2x crop instead of
binning) is APS's choice, and the collector already passes it on: an idle
decision's `previewdecision_sensor_mode_list` and zoom feature go into the
preview request (`Plan::applyDecision`). The kernel shows which mode each
sensor streams (`dmesg | grep cam_sensor_handle_res_info`: the telephoto
at `res index: 4` SHDR binned, `res index: 20` INSENSORZOOM). At the desk
(20x: ISO 3344, 25 ms, lux index 357) every decision was feature 63 with
the telephoto binned (mode list `3,-1,-1,0`, zoom feature 0), and none
was a 64 taken as 63: stock's own rule bins here. A lab switch that forced
stock's daylight modes at 6x and up (`sensor.mode.list` `3,-1,3,5`,
`sensor.mode` 5, `aps.zoom.feature` 4) put the telephoto in res 20 at each
zoom change, and the next decision put it back in res 4 within a second
(the sensor switching modes at every decision, the frame rate down to 24
at 20x), and denser noise would come with it at that ISO anyway. It is
gone. In daylight stock plans 64 with the sensor's crop; we still take
that as 63, binned, because of 64's black bands (above): that is the
remaining gap for sharp daylight telephoto shots, both viewfinder and
photo.

## Feature 64's bands, indoors (October 19)

64 reproduces indoors: `APS_TEST_LUX=300` (every frame the worker reads
reports lux index 300) with `APS_HDR_FUSION_TELE=1` (now also passed to the
worker) gives 64 at 20x and, when SAT runs the telephoto, 10x: the
telephoto streams its in-sensor crop (res 20) and the photo has the bands
(rows 586-637, 1358-1409, 2130-2181, 2902-2953 of a 10x photo). Where the
rows go, step by step:

- **Not the NPU.** `aps-qnn-trace.c`, a wrapper of `libQnnHtp.so`'s C
  interface (`APS_QNN_TRACE=1`; ODNN's C++ is left alone), dumps the EV0
  model's tensors: plain client buffers (not shared memory), two patches
  running at once, and all four dumped outputs (1x496x656x3) have every
  row, with clean inputs.
- **Not the CPU.** `aps-hybridraw-probe.c` (`APS_HR_HOOK=1`) hooks
  `CPUPatchDequantationOp`'s `DequantizationInOriRectHard::process`: each
  fused patch (640x480 from model rows 8-487) is written as RGBA16F into a
  new AHardwareBuffer (system dma-buf heap, 2,457,600 bytes) through
  `HwImageBuffer::lock`; all 480 rows are there before unlock, and a mapping
  kept afterwards shows them intact for 30 s. Cleaning the patch from the
  CPU caches to memory before unlock changes nothing.
- **So the GPU loses them.** The missing patch rows 352-383 are bytes
  0x1B8000-0x1E0000 of that buffer: 160 KiB, one 640x32 block (Mesa aligns
  A830 bins to 32 rows), read through stock GL's EGLImage or lost in the
  per-patch draw.
- **Ruled out:** stale GPU TLB or UCHE lines (a test kernel, test109 in RAM,
  with `msm.always_switch_pagetable`: the table update and its invalidations
  on every submission, same bands); the buffer's place in the GPU's address
  space (every patch buffer at 0x1027dd000, nothing else mapped over it, far
  from the A8xx GMEM window at 64 MiB); freeing too early (buffers kept
  alive, same bands).
- **Noted on the way:** stock GL asks the kernel for GMEM size (12 MiB) and
  base (0, although this kernel puts the A8xx GMEM window at 64 MiB);
  `aps-gsl-drm-probe.c` now logs those, buffer sizes, GPU addresses and
  imports. One run had two UCHE write faults on a live 8 KiB buffer: msm
  maps a buffer only when a submission lists it, which KGSL-era userspace
  need not do.

Also ruled out: the A8xx slice count in the chip ID (msm adds it on GEN2
only; reporting 0x44050031 to stock GL made EGL refuse to initialise).

**Capturing stock GL's command stream.** msm's `rd` debugfs records each
submission; Mesa's `cffdump` (built for the host from
`out/mesa-a830/mesa-26.2.3` with `-Dtools=freedreno`, meson from the
Pixel's build venv, the venv first in PATH for mako) decodes A8xx streams,
stock's included. `rd_full` dumps every buffer of every process (the
desktop's framebuffers first), so the GSL adapter instead marks the
worker's own buffers `MSM_SUBMIT_BO_DUMP` while `hrhook/dump-bos` exists,
and the probe drops `hrhook/first-dequant` so `rdcap.sh` (phone `/tmp/camtest`)
records from the first patch on. A 64 shot so captured (340 MB, the shot
9 s instead of 3) held three worker submissions, of an earlier stage (a
4096-wide target in 480x768 bins), not the patch draws: dumping slows the
pipeline that much. Marking only buffers of 4 MiB or less (the adapter
learns sizes from GEM_NEW and PRIME imports) fixes that: 14 worker
submissions, 58 draws, the patch draws among them (`64c.rd` in
`out/lab-1019`). What they show at 20x:

- The patch texture's descriptor is right: 640x480 RGBA16F, linear, row
  pitch 5120 bytes, 2,457,600 bytes (the A8xx line offset is in bits).
- The first draw downsamples it into a 320x240 target. (A row scan of
  that target's bytes found no empty rows, but the target is tiled and
  UBWC-compressed, see below, so that says nothing about the pixels.)
- There is no full-size 640x480 stage: the fused patch is drawn straight
  into the 1408x1040 output (RGBA16F, linear, binned 1152x1152) from the
  patch, 320x240 and 160x120 RG32F pyramids (fusion weights) and a 160x120
  R32F one. Those pyramids are tiled (TILE6_3), so their rows need Mesa's
  untiling to inspect; imported buffers (the patch) have no contents in an
  rd dump, and the output is above the 4 MiB limit.

Next: untile the pyramid levels across the patch's draws (a zero band at
176-191 in a 320x240 weight, or 88-95 at 160x120, would be the cause), or
raise the limit for the output alone.

The weight pyramids are UBWC-compressed (`LOSSLESSCOMPEN`, a flag buffer
each), so their contents need a UBWC decoder; Mesa's layout code (built
for the host as `out/lab-1019/lt/lt`) gives the same layout as stock's for
the 320x240 RG32F level (pitch 2560, 4 KiB of flags) and a wider pitch for
the 160x120 ones (1536, stock 1280). Against KGSL's own source (public:
github.com/qualcomm-linux/kgsl, `adreno_gen8.c` and the gen8_0_1 entry this
phone's device tree names): KGSL programs the same UBWC 5.0 bits, highest
bank bit 16, minimum access length 32 and GMEM window (12 MiB at 64 MiB) as
msm does. KGSL also tells userspace that GMEM address (64 MiB) where msm
says 0; giving stock GL 64 MiB (the adapter rewriting `MSM_PARAM_GMEM_BASE`)
left the bands as they were. GSL asks the kernel nothing about UBWC (only
GMEM size, chip ID and GMEM base), so UBWC cannot be turned off from the
adapter.

## Feature 64 fixed: stock GL never learned the A830's UBWC mode (October 19)

A GL probe (`aps-gl-patch-probe.c`, run through the stock-DRM lab as its
EGL test) drew a 640x480 RGBA16F texture whose texels encode their own row
and column through stock GLES into a float target. Uploaded with
`glTexImage2D`, exactly half the texels came back from the wrong place: in
every 128-pixel span, 16-pixel columns 1 and 5, and 3 and 7, traded places.
Generated by the shader instead (no upload), render and readback were
exact. That is the 8-channel macrotile's extra swizzle term (Mesa's
`fd6_tiled_memcpy.cc`: `b2 ^= x2 ^ y2`): the hardware is in 8-channel mode
(`RBBM_NC_MODE_CNTL` 1, set alike by KGSL and msm), while GSL tiled its CPU
uploads for the 4-channel one.

GSL takes the UBWC mode, highest bank bit and minimum access length from its
device info. Its KGSL backend fills them from KGSL properties
(`ioctl_kgsl_device_getinfo_ext`); the DRM backend's
`ioctl_drm_device_getinfo_ext` knows three Adreno 6xx chips and for the A830
leaves the UBWC mode at NONE, the bank bit unset and the access length at
64. The GSL adapter now wraps that function and gives the A830 what KGSL
gives it on this phone (UBWC 5.0, which GSL numbers 7; bank bit 16; access
length 32; UCHE GMEM at 64 MiB): the probe's uploads come back exact, and
feature 64's photos have no bands. 1x, 0.6x, 3.1x and 10x HDR photos are
unchanged (all stock GPU work goes through the same uploads, so anything
that uploaded textures was quietly scrambled before: the "blotchy shadows"
seen in 64 on October 18 may be the same fault).

So 64 is kept now (installed): in daylight the telephoto's viewfinder
follows stock's decision into its in-sensor crop (res 20) from about 6x
and the photo is stock's HDR-fused Hybrid RAW. `APS_HDR_FUSION_TELE=0`
brings back the binned 63 fallback.

## SAT's viewfinder at 3.1-10x: two sensors (October 19)

`APS_FENCE_TIMING=1` now also logs SAT's own result keys every 60 frames
("sat state": `multicamerainfo.MasterCamera`, `aps.sat.preview.sensors.mask`,
`fusion.info`, `fallback.recommendMaster`, `dualscene.master`; bytes or
integers). At the desk (monitor at about 0.6 m, near the telephoto's 0.58 m
closest focus), 3.1-10x: master 1, preview sensors `0,1,1,0` (main and
telephoto both feed the viewfinder, mask 0x9); 15-20x: `0,0,1,0`
(telephoto alone). If SAT blends the two there, their small time and colour
differences would show as the owner's double image when moving and the
occasional tint at 4-10x. Whether stock's viewfinder does the same at that
distance is the hand test to make (same spot, stock app, same zooms).
`APS_SAT_PREVIEW_MASK=N` (lab) sends that key as a request: SAT ignores
it (2, main only: still `0,1,1,0` at 4-10x, the telephoto pinned at its
1.72 dpt limit, so SAT keeps the main lens as master with the telephoto
streaming beside it). Narrowing the viewfinder to one lens there would
have to come from the zoom handling itself, if the hand test says stock
shows one.

## The ghost while zooming: SAT's two-camera frames, and stock's zoom keys (October 19)

The owner saw a "ghost/double image" while zooming, through the lens
changes and even 10-20x, gone a second or two after the zoom stopped.
Screenshots at 30 fps could not show it, so the collector can now keep the
HAL's own viewfinder frames: `APS_PREVIEW_DUMP=N` (lab) saves N of them from
just before a live zoom step (`APS_PREVIEW_DUMP_SKIP`: steps to let pass
first), with the zoom asked for, each frame's own zoom and SAT's camera mask
(`live-zoom.tsv`). `scripts/camera-stock/test/pinchtest.sh` drives a real
two-finger pinch (`pinch.py`, uinput, 240 Hz) in the lab viewfinder.

What the frames hold: on one camera (10-17x on the telephoto) they are clean
during a pinch, and each frame's reported zoom matches its content (the
logo's size against the ratios), so the viewfinder's catch-up scaling
(viewfinder.cpp `zoomed()`) shows the right size. In SAT's two-camera zones
(0.6-1x ultrawide and main, mask 0x5; 2-10x main and telephoto, 0x9) many
frames are garbled in their flat areas: walls and screens posterised into
blotches with dark outlines, doubled objects, green patches, while detailed
areas stay sharp. It lasts until SAT drops the second camera, a few tenths
of a second to a second after the zoom stops. That is the ghost.

Stock's ZoomPresenter sends `com.oplus.zoom.active` (on at the gesture's
start, off at its end) and `com.oplus.zoom.target` (a ratio only while it
animates to a tapped zoom, otherwise -1). Measured on 0.6 -> 1.3x pinches
(bad frames of the dumped ones):

| Keys | Bad frames |
| --- | --- |
| none (as before) | 22 of 36, 16 of 36 |
| active, target -1 throughout | 35 of 42, 25 of 42 |
| active, target the zoom asked for | 9 of 36, 4 of 42 |
| the same, target -1 when settling | 3 of 50, 5 of 50 |

On a 2 -> 5.75x pinch (main to telephoto) the run without keys was clean;
with the target left at the ratio when the zoom settled, SAT woke a third
camera (mask 0xD) for a few frames and 8 came out garbled; settling with
target -1 gave 0 and 4. The collector now sends active 1 and the asked
ratio as the target with every step, and active 0 with target -1 400 ms
after the last (`APS_ZOOM_ACTIVE=0` leaves them out, `APS_ZOOM_TARGET=-1`
sends -1 throughout; lab A/B). The remaining bad frames come in ones and
twos at the start of a zone; heavy green ones the GreenGuard already holds.

The "double image" in some desk captures was the monitor's black areas
reflecting the room behind the phone, not the pipeline. The cause of the
garbled frames themselves is below.

## SAT's blend had no GPU: the provider never had one (October 19)

The owner's next test: at 9.2x the viewfinder went white with orange and
yellow blotches (photographed with another phone), plainly worse than the
ghost, and the zoom still glitched while moving. With
`persist.vendor.camera.mvgsat.log` set (a lab property file in
/run/cam-hal-logs/props), the provider logged, each time SAT set up:
`Algorithm_sat: getOpenCLDeviceName unknow device` and
`OplusOpenCLWrapperCstyle() Error -30 : with clCreateCommandQueue`. Stock's
own trace, with SAT running, has neither.

SAT's blend of two cameras' frames is libmvgfusion.so (OPLUS's MVG fusion:
alpha-blend kernels for Adreno, MediaTek and Mali), on OpenCL in the camera
provider. `getOpenCLDeviceName` looks for "Adreno" or "Mali" in the
device's name, and the APS worker's GPU reports "QUALCOMM Adreno(TM) 830".
But the provider had no GPU at all: the lab's /dev (cam-hal-lab.sh) held
the camera, EVA, synx and DSP nodes and an empty, root-only dri/. Stock
libgsl takes its MSM DRM backend only for /dev/dri/renderD129, which the APS
lab scripts make (a renderD128 alias) only in the worker's own namespace,
with aps-gsl-drm-probe.c preloaded. So every GPU stage in the provider had
been failing since the lab began; SAT's blend ran without its kernels and
pasted the second camera's unprocessed or stale buffers into the frame.

The lab now gives the provider the GPU (renderD128 and the renderD129
alias in its /dev) and preloads gsl-msm-shim.c: the two functional parts of
the worker's probe without its tracing (write-back allocations through
GSL's write-combined path, which its MSM backend supports, and KGSL's A830
device info). With both, SAT's OpenCL comes up (it compiles its kernels:
`/data/vendor/camera/mvgsat_render_sabs.cache` is first written then), and
every dumped frame of a 0.6 -> 1.3x pinch is clean even without the zoom keys
(0 of 50, against 16-22 of 36 before); with them, 0 of 50 there and 0 of 50
on a 2 -> 5.75x pinch, three cameras for a moment included. Photos at 0.6,
1, 3.1 and 10x and a 1080p30 video (181 frames in 6 s) come out right; no GPU
faults in the kernel log. The shim alone, without the GPU node, changed
nothing (as the first try showed).

The photo supervisor now also keeps the last failed session's logs in
/run/cam-hal-logs/aps-failed/: the app opens a new session at once, and
aps-last/ then holds that one's (the owner's failed shot of 12:48 was lost
that way).

## 60 fps video smeared its bottom quarter (October 19)

Every 1080p60 and 4K60 frame (and the viewfinder in those modes) had its
bottom quarter smeared into vertical streaks, since the video moved to
stock's pipeline (186904d, October 17; the last clean 4K60 clip predates
it). The provider, only at 60 fps: `camxofegeolibpass FillMultiPassInitInput()
Sensor size mismatches OFE input size ... sensor 4096x2304, ofe input
4096x3072`. In stock's 60 fps video mode (0x8021) the OFE's geometry pass
takes the sensor for stock's DCG 60 fps mode (CameraHWConfiguration's
isEnableDCG60FPSMap: 4096x2304), while the HAL runs the main sensor's 4:3
60 fps mode (res 2, 4096x3072): 2304/3072 is the three quarters that came
out right. Stock's app reaches the DCG mode through session state the
bridge does not reproduce (Feature1ModeMatch keys on resolutionType and
cameraMode). The bridge now opens 60 fps in 0x800b as well, where the 4:3
mode stays consistent: 1080p60 and 4K60 at 60 fps (243 frames in 4 s),
clean, stabilised or not; 30 fps unchanged. Whether the stabilisation is as
strong at 60 fps as in stock's own 60 fps mode needs a handheld check.

## The white viewfinder: the main lens's in-sensor zoom mode (October 19)

The owner's "screen goes fully white after zooming in and out", reproduced
with the phone propped at a salt lamp: from about 2.5x to 10x the viewfinder
turned grey-white a few tenths of a second after stock's idle decision
switched to plan 74 (TURBO_RAW_IZOOM_2DOL_QBC). That plan puts the main
sensor in mode 7, the HAL's res 38 (`SHDR(2EXP) SHDRINSENSORZOOM
(2EXP)QPD`), and every viewfinder frame from then on had no chroma at all
(U and V 128 +-1) and lifted blacks (5th percentile 48 -> 149), with a fine
grid in it: quad-Bayer data going through as Bayer, by the look. It happens
with the main lens alone (2.5x, mask 0x1), so not SAT. A photo taken in that
state (plan 74, from res 38's RAW through APS) came out right.

Not the cause: SAT's GPU (fixed above), `com.oplus.camera.livephoto.enable`
(stock's preview always carries it; OPLUS's OFE colour override logged "Get
camera livephoto enable tag failed" without it, and the collector now sends
0; the grey stayed), `com.oplus.enableIzoom` 1 (`APS_ENABLE_IZOOM`, lab), the
ICP firmware's "DMI_STATUS polling timed out" (about 30 a second at 1x as
well). Stock's SDK forwards the decision's sensor modes into its preview
(BaseMode.updateDolParameters), so stock's viewfinder runs res 38 too; what
it configures differently is still open.

The worker now takes 74 as 50 (ApsRawCapture.dolForMainIzoom): a 74
decision differs from a 50 one only in the feature and remap types, the
main sensor's mode (7 -> 3) and the zoom feature (4 -> 0). The viewfinder
stays on res 13 in colour through 1-12x cycles at the lamp, and photos at
2.5x and 6x come out right (50's two-exposure capture, cropped).
`APS_IZOOM_MAIN=1` keeps 74 (lab). The cost: 2-3x photos lose the in-sensor
zoom's extra detail until 74's preview is understood.

Session parameters tried for 74 (lab switches `APS_SESSION_IZOOM`,
`APS_SESSION_IZOOM_SNAPSHOT`, with `APS_IZOOM_MAIN=1`): Qualcomm's
`EnableInsensorZoom` 1 leaves the viewfinder grey; with
`EnableSnapshotOnlyInsensorZoom` 1 the HAL never puts the main sensor in
res 38 at all, neither for the viewfinder (in colour) nor for the shot, so
74's photo is taken from mode 3 frames like 50's and gains nothing (its
detail measured as 50's; the one 74 photo taken in res 38 earlier was
visibly sharper). The 74 -> 50 mapping stays.

Where 74's grey comes from (lab diff of the provider's warnings, 2.5x, main
lens alone, res 38 kept vs taken as 50): only with res 38 does the
viewfinder go through an offline OFE (`OplusSATFusionOfflineReprocess ...
OFE`, `[2expQBC]-RAW OFE`) that reprocesses the two-exposure quad-Bayer
RAW, with OPLUS's CFA colour-gain override declined (`[OFEIQControlCFACGType]
Unsupported OEM config. Only support to overwrite/calculateNoApply`) and
CamX's `SetUnfilledTagRegion() ... tag size mismatch` for the offline
gamma, GTM, UV gamma, ADRC, CST and black-level tags (logged with equal
sizes, so possibly noise). The next look: what OEM config value the OFE
receives there, and whether stock's preview reaches that OFE at all.
