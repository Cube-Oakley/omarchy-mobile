# CDSP bring-up checkpoints

Read the [camera guide](../../../docs/camera.md) for integration details.
The initial checkpoint below predates the working QNN and AI-HD tests.
Labels of the form `artifact-NNN` denote local archive digests removed
from the public log. The build scripts retain their actual hash checks.

## Initial test

The exact captured CPH2655 CDSP firmware boots on the native kernel and
answers FastRPC capability queries, creates the original unsigned user process,
and loads the stock QNN DSP library and queue. This is not yet numerical QNN
inference, an AI camera result, or a production startup service.

The probe archives named below were made on the phone in
`/root/op13-dev/cdsp-probe-20261016/`; since October 18 they are kept on the
laptop (`out/op13-lab-archive/cdsp-probe-20261016/`, 53 GB), and the phone
keeps only the camera test harness at that path (`claude-v1` without its run
outputs, `claude-helpers-v1`, `native-aps-v2`, `input-overlap-v1`,
`input-overlap-helpers-v1`, `native-gpu-render-v1`).

`scripts/prepare-probe-dtb.py --cdsp` retains and validates the stock CDSP
firmware region (0x9d200000, 0x1900000 bytes), DT region (0x9eb00000,
0x80000 bytes), and shared global-sync region (0x82600000, 0x100000 bytes).
It preserves the consumer phandles and does not enable CDSP. Without this
flag, the first two regions become part of `stock@9d200000`; the disabled
remoteproc has dangling references. Adding reserved-memory nodes through
a runtime overlay cannot fix the kernel's early reserved-memory registry.

Build the diagnostic modules against the exact built kernel:

```sh
bash devices/oneplus13/kernel/camera-stock/cdsp/build.sh \
    devices/oneplus13/out/linux-op13-stockcam \
    devices/oneplus13/out/cdsp-probe/new-module-build
```

`cdsp-probe-dt.ko apply=1` verifies the machine, disabled/unpopulated CDSP,
register address and all three **registered** reserved-memory resources,
then enables PAS with `qcom/oneplus13-cdsp/cdsp.mdt` and `cdsp_dtb.mdt`.
The FastRPC child stays disabled. Firmware must be installed in the native
PID 1 firmware root, not just the Arch chroot. The tested arrangement links
`/proc/1/root/lib/firmware/qcom/oneplus13-cdsp` to
`/run/arch/opt/oneplus13-cdsp/firmware`. Verify every staged file against the
private extraction manifest before loading. Exact MDT hashes:

- cdsp.mdt: `02eb8ced84d33077bc27fd8389bd142d0a810c172ac7507344a64e04ea7a01ee`
- cdsp_dtb.mdt: `aa4e4106bae5b69c85ce3587c72db7655c0b6e73044f748b2549fbc6b235bc43`

After booting, locate the CDSP remoteproc by name and parent address, check
its state, and disable automatic recovery during diagnosis. The initial
probe successfully rejected the old boot image before any device was added.
The normal remoteproc driver authenticates and boots the unmodified firmware.

For FastRPC, stop **only CDSP**, then load
`cdsp-fastrpc-dt.ko context=1` and restart CDSP. This module refuses a running
remoteproc. It checks the selected context's complete stock IOMMU stream
list and leaves all other contexts disabled. `fastrpc-capabilities` reads
the native kernel ABI without creating a DSP process. Run under a bounded
timeout. Both context 1 (root) and context 2 (unsigned-user) passed capability
queries; context 2 also passed unsigned shell creation and a real getASID call.
Choose the context on a fresh boot; neither module has an unload handler.
Never force-unload them. Reboot restores the original device tree.

Do not enable the ADSP-specific `qcom,static-pd-contexts` option here. Its
process types 1–3 are not the CDSP's unsigned/pool process types 7 and 9.
The full stock context-pool policy, concurrent sessions and large allocations
remain unported. There are also upstream/stock stream-mask differences in
banks 12 and 14; neither is enabled by this diagnostic.

## Verified on October 16

RAM image `out/cdsp-probe/image/boot-persistent.img`, SHA256
`8ca770b840d84ac1916dd2b59552862159544345fe355a4de6d474b81bbafed8`, kernel
probe21 build #164, boot `run-007`:

- Repreparing the original board without `--cdsp` reproduced the installed
  embedded tree exactly after decompilation. With the flag, the reserved
  address union stayed identical; only the two CDSP subregions were restored.
- CDSP booted in about 140 ms and published GLINK channels, including FastRPC,
  IPCRTR, CDSPrm and CVP. ADSP and modem remained running.
- A controlled CDSP stop/start bound only root context 1. The running-state
  guard refused the first attempt, as intended.
- Native capability transport: unsigned PD support 1, six 128-byte HVX units,
  VTCM page size 8388608, count 1, architecture ID 0x8c79, async support 1.
  These are firmware-reported values, not throughput or inference validation.
- `aps-runtime-probe --fastrpc` verified the same essential queries through
  the original stock `libcdsprpc.so`. Optional driver-error-code attribute
  257 returns 0xe there; the newly built upstream library returns success
  with value 0. The diagnostic reports this difference without requiring
  optional support. Neither path fabricates DSP capabilities.
- A fresh full-resolution YUV capture passed with CDSP active. The restored
  ART/APS 6 exact-pixel mirror test also passed. The kernel taint stayed at
  its baseline 4608; expected OF overlay lifetime notices are logged.

The installed `boot_a` remains test107 (#163), hash
`f9e760186a7ae6a1412fd88e89b03c374293b3e28436707867138d23e0649644`.
No partition was flashed. Reboot normally returns to that camera checkpoint.
The APS lab archive is `out/op13-lab-archive/cdsp-probe-20261016/aps-lab.tar`;
private firmware, build logs and RPC evidence are under `out/cdsp-probe/`.

The next test is genuine QNN model execution with known input/output checks
and a clean worker shutdown. Merely loading QNN or reading
capabilities is insufficient. HDR/SR capture planning, GPU/OpenCL processing,
quality comparisons and native app integration remain separate work.

## Unsigned heap and queue checkpoint

On the same RAM image, boot `run-008`, bank 2
created the exact stock `fastrpc_shell_unsigned_3` (SHA256
`21a58491879dcf1c77d0b6b421652513d3989ae91a2f754da1ca4a78d5d16908`) and
returned ASID 4. Stock QNN subsequently exposed two missing kernel operations:

- `kernel/fastrpc/0004-unsigned-heap-mmap.patch`: ADD_PAGES with a DMA-buf fd
  and userspace address. The native `fastrpc-create SHELL --heap` probe mapped
  and unmapped 8331264 bytes twice and checked invalid fd/zero-size rejection.
  The original QNN `libQnnHtpV79Skel.so` then loaded on DSP.
- `kernel/fastrpc/0005-unsigned-dsp-signals.patch`: the signal subset of stock
  MULTIMODE_INVOKE plus eight-byte RPMsg signal packets. Signal creation,
  duplicate rejection, timeouts, cancellation of an infinite wait, destruction
  and reuse passed via `fastrpc-create SHELL --signals`. Stock QNN created and
  closed its DSP queue; the previous backend/device init errors disappeared.
  This does **not** prove numerical inference or signal traffic under load.

The queue's initial method-3 error `0x80000414` is intentional version probing
in Qualcomm's public `dspqueue_cpu.c`; it is followed by successful creation.
Optional process-notification and shared-buffer ioctls remain unsupported.
The full APS trial reports a destroyed-mutex FORTIFY error during native
teardown after its Java completion marker. It is not a clean worker pass;
the SDK runner now rejects that late error as well as a missing Java marker.

`APS_CDSP=1` privately exposes the two CDSP devices and a verified stock DSP
tree in the SDK worker. The shell loader requires `/vendor/dsp`; it ignores
ADSP_LIBRARY_PATH for shell lookup. The worker bind does not replace the
production HAL's ADSP files or globally expose new devices in its namespace.

### Isolated driver testing

Do **not** unbind/rebind a live CDSP FastRPC channel. That trial generated an
invalid GLINK open ACK and crashed only CDSP; a controlled stop/start recovered
it. Select the test driver while CDSP is offline, before its channel is created.
The main ADSP driver and its audio/sensor users stayed active throughout.

`build-fastrpc-test.sh BUILT_KERNEL RESIDENT_FASTRPC_SOURCE NEW_OUTPUT` builds
a separately named driver for `omarchy,fastrpc-cdsp-test`. It refuses changes
to shared context layouts or bank callbacks because the resident driver owns
those unchanged callbacks. On a **fresh diagnostic boot**, load this driver,
then use `cdsp-fastrpc-dt.ko context=2 test_driver=1` while CDSP is stopped,
then start CDSP. Do not unload either driver; reboot restores the baseline.
The generic builder and DT option compile, but this exact fresh-boot sequence
has not yet been run. The live tests used equivalent versioned private
selector modules while offline.

The current live diagnostic binding is `omarchy,fastrpc-cdsp-signal` from
`out/cdsp-probe/signal-driver-v1/`. Earlier no-unload test modules remain loaded
but unbound. All three DSPs are running; kernel taint remains baseline 4608.
The installed boot and module packages are unchanged. Exact build source,
checksums and native tests are in `out/cdsp-probe/{mmap-driver-v1,mmap-driver-v2,
signal-driver-v1}/`; APS evidence is `out/aps-sdk/decision-cdsp-{v1,v2,mmap-v1,
signal-v1}.log`. The live test modules are staged under
`out/op13-lab-archive/cdsp-probe-20261016/`. No partition was flashed.

Production readiness still requires transport stress/teardown testing,
concurrent-session policy, DSP notification support as needed, numerical QNN
validation, and actual HDR/SR capture plans and images. These compatibility
patches are experimental and are not installed by the camera service.

A fresh 4096×3072 YUV capture with this CDSP driver active also passed the
original APS 6 CPU mirror check: all 18,874,368 output samples matched. That
worker did not expose CDSP (`APS_CDSP` unset), so this is a camera/CPU-path
regression check, not an inference result. Logs:
`out/cdsp-probe/signal-driver-v1/camera-burst.log` and
`out/aps-sdk/process-cdsp-signals-v1.log`.

Protocol references: [OnePlus SM8750 FastRPC implementation](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750/blob/oneplus/sm8750_v_15.0.0_oneplus_13/vendor/qcom/opensource/dsp-kernel/dsp/fastrpc.c)
and its sibling `include/uapi/misc/fastrpc.h` and `dsp/fastrpc_shared.h`;
[Qualcomm DSP queue implementation](https://github.com/quic/fastrpc/blob/a56e9d4de3614a8d8f4b0e15ff561350c4b686e3/src/dspqueue/dspqueue_cpu.c).
Copies used for this comparison stay in the private `out/cdsp-probe/` tree.

The late-error guard was verified with `decision-cdsp-signal-v2.log`: it now
returns status 1 for the reproduced FORTIFY teardown failure. The latest lab
archive is `out/op13-lab-archive/cdsp-probe-20261016/aps-lab-with-signals.tar`, with
its sibling SHA256 file; final health evidence is
`out/cdsp-probe/signal-driver-v1/checkpoint.log`. It includes fresh captures and
current worker binaries but does not change any startup service. After a
fresh boot, restore it using the existing lab/APEX restoration procedure.

## Numerical execution and APS lifetime follow-up

The stock QNN HTP backend now passes a real quantized add graph: three input
pairs, 64 outputs each, all 192 exact. Explicit resource cleanup and process
exit pass (`out/qnn-probe/add-v3.log`). `adapter/userspace/camera-stock/
qnn-probe.c`, its builder, and `scripts/camera-stock/qnn-probe-lab.sh` reproduce
the test with official QNN 2.18 headers and the original on-phone runtime.
The backend must remain mapped through native exit (`RTLD_NODELETE`); an
on-phone backtrace confirmed a return into QNN code after its own unload.
No SDK runtime replacement or production installation was made.

APS's original destroyed-mutex failure was a second issue: asynchronous ODNN
unload was still running when the worker exited. The private worker now
observes that routine's completion with a bounded wait, without a fixed
sleep. It also requires explicit CDSP descriptor release before exiting; the
full decision path passes, while the incomplete Turbo HDR shutter-context
test still fails this check. No finalizer-based check is retained.
See `docs/camera-algorithms.md` for exact evidence, negative trials, and the
new capture-context diagnostic reaching ArcSoft Turbo HDR initialization.
Camera-model inference, correct HDR/SR pixels, transport stress, multishot
lifecycle and native UI integration remain unfinished.

Latest recovery archive: `out/op13-lab-archive/cdsp-probe-20261016/aps-lab-with-qnn-v1.tar`,
checksum `artifact-003`.
Final health and binary hashes are in `out/qnn-probe/checkpoint.log`; all three
DSPs remain running with baseline taint 4608. Core dumps are excluded.

Later RAW checkpoint: a complete five-frame stock Turbo HDR transaction
now reaches its image callback and closes ODNN/CDSP resources cleanly.
The output is rejected: stage dumps show real, exactly unpacked RAW input
followed by all-zero Turbo HDR output, then uniform-gray offline IPE output.
This narrows the pixel failure to HDR, where the stock GPU/OpenCL path is
still unusable; it does not validate stock camera-model inference or quality.
The request collector also measures zero of four requested precollected
frames, so stock session/capture parity remains unfinished. No kernel change
was needed. See the latest section of `docs/camera-algorithms.md`.

Newest on-phone archive: `out/op13-lab-archive/cdsp-probe-20261016/aps-lab-raw-v1.tar`,
checksum `artifact-004`.
It preserves the current worker, RAW captures and intermediate pixel evidence.
Current health and binary hashes are in `out/aps-sdk/raw-checkpoint.log`.

Subsequent GPU checkpoint: stock OpenCL arithmetic now passes on mainline
through libgsl's existing MSM DRM backend, a private renderD129 alias and
diagnostic allocation/fence fixes. Stock GLES pixel readback also passes,
but multiple contexts still cause ambiguous fence waits during teardown.
This is not yet a working HDR driver or a production configuration. The
RAW worker now rejects the separate stock algorithm-failure callback even
when APS returns fallback pixels. Both rejected RAW and exact mirror
regression still release resources cleanly. No additional kernel change.

Incremental archive (apply after `aps-lab-raw-v1.tar`):
`out/op13-lab-archive/cdsp-probe-20261016/aps-cltrace-v1.tar`, checksum
`artifact-005`.
Health/hashes: `out/aps-sdk/cltrace-checkpoint.log`. Full findings and next
steps are in the OpenCL/MSM DRM section of `docs/camera-algorithms.md`.

Latest GPU checkpoint: context-aware queue tracking now passes concurrent
OpenCL arithmetic and GLES teardown. APS reaches real GPU execution, then
stock HDR deliberately asserts on a RAW black-level/bit-depth mismatch.
Its IO-coherent external imports also fail; an isolated camera-sized
write-back dma-buf with explicit cache synchronization passes all 6,291,456
arithmetic samples. HDR quality is still unverified. Authorized stack/signal
diagnostics were retrieved; the full on-phone core was deleted.

Incremental archive after the two archives above:
`out/op13-lab-archive/cdsp-probe-20261016/aps-drm-context-v1.tar`, checksum
`artifact-006`.
Health/hashes: `out/aps-sdk/drm-context-checkpoint.log`. All DSPs remain
running with taint 4608, unchanged boot/kernel. The GPU context/cache-policy
section of `docs/camera-algorithms.md` has reproduction and next steps.

Latest RAW16 checkpoint: stock SDK inspection showed that Turbo HDR overrides
APS's RAW10 hint to RAW16. Capture and full byte-exact replay now support
RAW16, including a five-frame photo-mode burst. Actual values still occupy
10 bits, and HDR still asserts; the complete stock session/RAW-processing
contract is missing. A separate explicit SDK-client session experiment
killed the provider during configure; the supervisor recovered the lab.
New lab PID is **24516**. The worker now remounts ART APEXes privately on
each run. Fresh YUV capture and all 18,874,368 exact mirror samples pass
after recovery. All DSPs remain running, taint 4608, unchanged kernel/boot.

Incremental archive: `out/op13-lab-archive/cdsp-probe-20261016/aps-raw16-v1.tar`,
checksum `artifact-007`.
Health/hashes: `out/aps-sdk/raw16-checkpoint.log`. See the RAW16/session
section of `docs/camera-algorithms.md` before repeating the SDK experiment.

SDK session diagnostic checkpoint: the configure crash is now symbolized at
`camera.oemlayer.so+0xd0cd0`, `MultiCamUsecase::UpdateRTConfigStream+1560`:
an unchecked empty physical-camera RAW-size vector. Stock photo-mode
metadata was added to the experimental path but does not fix this failure.
Full stacks/registers were retrieved; no process core was transferred.
Lab PID is now **1189**, provider **1412**, same boot/kernel. Fresh capture
and all 18,874,368 stock mirror samples pass; all DSPs running, taint 4608.
Temporary debugger tools were removed. Next investigate the physical-camera
RAW10 configurations feeding `QueryStaticMetadata`; see the detailed camera
algorithm handoff. Incremental phone archive `aps-sdk-session-debug-v1.tar`
checksum `artifact-009`.

Physical SDK session checkpoint: configure and RAW capture now succeed.
The crash came from missing physical IDs on configured streams, not missing
RAW10 advertisement. Adding stock physical YUV streams plus the recognized
preview and forwarding genuine sensor-selection decisions delivers five RAW
frames and twelve previews with byte-exact replay. A fresh APS decision also
produces a verified four-frame main RAW capture, but that feature-50 mode
needs an additional DOL exposure stream; processing rejects the incomplete
group. RAW range and GPU external-import failures still prevent HDR parity.
Ordinary full-resolution capture and all 18,874,368 mirror samples pass.

Lab/provider remain **1189/1412**, all DSPs running, taint 4608, same boot and
kernel. No additional kernel change. Latest incremental archive (after the
SDK debug archive) is `aps-sdk-physical-v1.tar`, checksum
`artifact-012`.
Health/hashes: `out/aps-sdk/sdk-physical-checkpoint.log`. See the physical SDK
session section in `docs/camera-algorithms.md` for evidence and next steps.

Paired DOL checkpoint: exact device config enables capture-surface decisions,
so the SDK path now preserves APS's RAW10 selection; earlier RAW16-only
interpretation was incomplete. Four requests now capture eight matched
main/short buffers with exact replay of all 125,829,120 bytes. APS accepts
the complete pair group and invokes stock offline Raw2Raw/BPC. HDR still
fails. Live diagnostics identify a null read at `libCB.so+0x89ed88`, after
failed external GPU imports; intermediate RAW scaling and actual exposure
ratio remain unverified. No process core was created or transferred.

Fresh ordinary capture, all 18,874,368 mirror samples and two-context real
OpenCL arithmetic pass after diagnosis. Same lab/provider 1189/1412 and
kernel/boot, all DSPs running, taint 4608. Latest incremental archive after
`aps-sdk-physical-v1.tar`: `aps-sdk-dol-v1.tar`, checksum
`artifact-016`.
Health/hashes: `out/aps-sdk/sdk-dol-checkpoint.log`. See the APS-selected RAW10
and paired DOL section in the camera algorithm handoff for the corrected
stock branch, live-debugger procedure, caveats and next work.

Import checkpoint: coherent HDR-style imports fail before the GSL external
memory dispatch; the CL driver does not advertise the coherent extension.
Write-back import passes four full-buffer ownership cycles both with
explicit DMA sync and with CL map/unmap alone (25,165,824 exact uint32
results per run). Stock HDR host-access behavior still needs inspection;
no cache-policy fallback or new HDR success is claimed. Lab/provider and
remoteprocs remain healthy. Latest diagnostic archive is
`aps-import-trace-v1.tar`, checksum
`artifact-019`;
see the external-import section in the algorithm handoff for restore roots.

Synchronous import prototype: `APS_CL_SYNC_IMPORT=1` in the private CL
wrapper now bridges coherent-descriptor requests through real write-back
imports with DMA cache synchronization and actual GPU completion. Direct
host-access arithmetic passes all 25,165,824 values without caller map/
unmap. Stock HDR advances beyond the old null crash (79 imports, 206 kernel
enqueue successes), then intentionally exits 86 on a shared-context thread
guard. No HDR image or quality pass. Context-4 unsubmitted-timestamp warnings
also remain unresolved and are now diagnostic failures. Next work is
per-command buffer/alias tracking and shared-context ownership, retaining
the existing guards until tested. Mirror and two-context GPU recovery pass.
Latest incremental archive: `aps-sync-import-v1.tar`, checksum
`artifact-022`.
See the synchronous-import section in the algorithm handoff for exact
evidence, limitations, reproduction and restore roots.

Per-command import tracking now supports the shared-context HDR workers,
duplicate dma-buf imports, subbuffers and buffer-backed images. The stock
HDR transaction returns a full 4096×3072 NV21 image and cleanly releases
all 199 imports plus ODNN/CDSP resources. Four replay images are byte-identical;
an initial dark corner did not recur, but its cause remains unproven. The
final diagnostic waits on all 744 actual MSM submission fences successfully.
It still exits 1 for stock userspace timestamp warnings, including two
initialization waits before submission. Full-size direct-host arithmetic
and the existing APS6 mirror regression pass; concurrent arithmetic has
zero mismatches but retains a timestamp-warning failure. This is not stock
quality parity or production camera integration. See “Per-command external
imports and first complete HDR images” in the algorithm handoff. All images,
intermediate pixels and proprietary evidence remain ignored/private.
Private recovery increment: `aps-per-buffer-v1.tar`, checksum
`artifact-027`;
archive comparison passes. Lab/provider 1189/1412 and all three remoteprocs
remain healthy on the same probe21 RAM boot.

Submission-order correction: the stock completion worker could wait before
another thread installed its DRM timestamp mapping. The GSL adapter now
returns not-ready for pending checks and defers infinite waits until the
real issue call returns, then performs the original wait. Two full HDR
replays now pass the unchanged strict runner with zero timestamp errors,
all 744 actual fences completed, 199 imports destroyed, byte-identical
4096×3072 output and clean ODNN/CDSP teardown. Concurrent alias arithmetic
and the ordinary two-context regression pass too. Stock quality remains
unverified.

Rear-night decision/init also passes after routing stock GLES driver loads
into the existing APS namespace. This avoids a second unadapted GSL and
wrong Binder-bus lookup. Temporary genuine QSPM service experiments have
stopped; the final night-init test passes without them. The bright saved
scene still selects daytime HDR, so no actual low-light/night image pass
is claimed. Native capture-plan work, AI superzoom and UI integration
remain. See the latest submission-order section of the algorithm handoff.
Private recovery increment: `aps-submit-order-v1.tar`, checksum
`artifact-031`;
archive comparison passes, and the same lab/provider and remoteprocs remain
healthy. All pixel/proprietary artifacts stay ignored/private.

The next zoom checkpoint captures real 3×, 20× and 120× preview frames with
matching returned zoom metadata. The stock vendor range is 0.6–120 even
though the public range ends at 20. Stock SAT-context decisions add ordinary
upscale, but no AI super-resolution photo has been processed. Matching
telephoto RAW capture and capture-time AI-HD objects/settings remain.
Private `aps-zoom-v1.tar` checksum
`artifact-035`
preserves the new evidence; archive comparison and ignored local backup
hash match. See the zoom section of `docs/camera-algorithms.md`.


## October 16: interrupted-call leak and real AI-HD

Stock AI-HD now runs encoder, UNet, decoder and blending on a real 120×
seven-frame capture. See the latest `docs/camera-algorithms.md` checkpoint;
earlier initialization-only notes above are historical.

Patch `kernel/fastrpc/0006-release-interrupted-contexts.patch` fixes a
reference cycle between pending interrupted calls and their user. Last close
releases the caller references while preserving outstanding DSP references.
24 completed orphans had retained about 2 GiB of IOVA space, causing model
mapping ENOMEM. After narrowly guarded recovery, the encoder/decoder allocations
succeeded. The fixed driver passes three abrupt QNN termination tests with
zero orphan contexts, exact numerical addition, AI-HD and main HDR regression.

Reproduce the tested CDSP-only diagnostic driver (no installation implied):

```sh
bash devices/oneplus13/kernel/camera-stock/cdsp/build-release-fix.sh \
  devices/oneplus13/out/linux-op13-stockcam \
  devices/oneplus13/out/cdsp-probe/NEW_RELEASE_BUILD
```

Start from Linux v7.3-rc2 with all six patches in `kernel/fastrpc/` applied
in order. The builder checks the source and UAPI hashes, applies
`cdsp-only.patch` to **a separate copy**, and verifies the result against
the tested release source. It leaves the resident FastRPC driver in place.
The old three-argument invocation still accepts the original diagnostic
source. The installer also checks the compiled module hash. Toolchain or
kernel configuration differences can fail that check even when the source
matches. The verified build used GCC 16.1 and binutils 2.47 with the
matching probe21 tree. GCC 16.2 changed the binary. Investigate any
mismatch before deployment.

`cdsp-release-select` only accepts the old signal-driver compatibility while
CDSP is offline and its FastRPC child is unpopulated. The tested procedure
loads the new driver, stops CDSP, loads the selector, then starts CDSP. Do not
unbind a live channel or force-unload the diagnostic drivers. This remains a
RAM-boot diagnostic; production boot integration is not complete.

Boot integration (October 17): `boot_a` carries the `--cdsp` tree and
`scripts/camera-stock/cdsp-start.sh` (run by `aps-ready.sh`) brings the CDSP up
once a boot with `cdsp-fastrpc-dt.ko context=2 release_driver=1`, which
selects `omarchy,fastrpc-cdsp-release` directly while the CDSP is offline.

`build-snapshots.sh BUILT_PROBE21_KERNEL EXACT_DRIVER_SOURCE NEW_OUT` builds
read-only IOVA and context inventory modules. It accepts only the recorded
signal/release source hashes. Read their root-only `sample` parameters under
`/sys/module/aps_iova_snapshot/parameters/` and
`/sys/module/aps_fastrpc_snapshot/parameters/`. IOVA reservations include caches
and reserved ranges, not just live mapped model bytes. The private cookie
prefix is checked against the matching kernel source before building.

The separately built `aps-fastrpc-reap` is **diagnostic recovery only for the
old signal driver**, not a background cleanup service. Without `apply=1` it
only checks the requested exact context count. Recovery rejects open clients,
incomplete calls, non-interrupted calls, unexpected references or counts;
it pins contexts, finishes their work callbacks, removes abandoned pending
entries and uses their existing release callbacks. It was used once for the
24 verified orphans and unloaded. The permanent close fix removes the need
for this workaround. Never use it against a different layout or driver.
