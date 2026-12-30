# Fingerprint — plan, October 13, 2026

## October 19, evening: fingerprint on the always-on display

Settings → Security's always-on fingerprint now works from the sleep under
the clock. The path:
1. The display hook sets oneplus13-tcm's `aod_gestures` and closes the
   touchscreen.
2. The S3910 then senses in its wakeup gesture mode instead of deep sleep,
   with the fingerprint area's touch-and-hold on. These are stock's dynamic
   configs: 0xd4 bit 0, then 0xfe and 0x09.
3. A finger held there is gesture 0x80. It wakes the phone (attention GPIO
   162 is PDC wake 109), and the driver presses F24 on its "touch gestures"
   input device. Hyprland binds F24 to the shell's `fingerprint` shortcut,
   which sends the sensor's spot to the lock screen.
4. The lock screen sends the finger to the service at once: the status's
   `"light": false` says the ultrasonic sensor needs no lit panel.
5. Measured: woken by touch (pm_wakeup_irq 206), a GOOD read and a match
   about 1.4 s after the wake.

A double tap there is the wake key (XF86WakeUp, the shell lights the
screen). That has not been tried with a finger yet.

Two first tries failed and are kept for the record:
- Touch left fully on under the clock: the chip senses nothing while the
  phone sleeps with the display host off. Worse, a touch during suspend
  entry made the handler read SPI with the controller down ("Attempted to
  sync while suspend", -ESHUTDOWN x20). It gave up with its line held low,
  and that wake line ended every later sleep at once. The touchscreen died
  and the battery drained (100 to 87% in a few hours). Now the handler
  defers to resume and aborts the suspend instead. It never arms a line it
  gave up on, and the screen off and on brings touch back.
- Also fixed on the way: the lock screen and the service cancelled each
  other's authentication every 20-40 ms (32 000 times), so no finger was
  read at all. See commit 6da37c5.

Test: `scripts/fingerprint/aod-touch-sleep-test.sh SECONDS`, run detached
as root. It shows the clock, unbinds USB and sleeps as the shell does,
including after its unasked-for wakes. It logs the wake reason, the touch
interrupt and the driver lines. Set `wake_debug=Y` on oneplus13_tcm for the
suspend and resume lines. The updated driver is loaded from the root
(`modules/oneplus13-tcm.ko`, by session.sh) until a boot image carries it.

## October 19 — PIN enrollment

Setting the first PIN through the service initially failed with KeyMint
error -30. Gatekeeper rejected a placeholder handle created before the
service had persistent RPMB writes. Loss of that record on reboot is a
hypothesis. No existing credential was set.

The shared client can enroll a fresh credential in this specific case.
The new PIN must verify immediately or the client returns to the previous
empty state. Enrollment, rejection of an incorrect value and the shell's
credential status passed. A new secure user ID requires fresh fingerprint
enrollment for lockout reset. Test persistence across reboot separately,
with a recovery path available before relying on the lock screen.

## October 14: enrollment, authentication and automatic startup verified

On installed image 68, the owner completed a 20-sample enrollment. The stock
Goodix trusted app saved its encrypted template and reported zero samples
remaining. Authentication accepted the enrolled finger with a signed 32-byte
MAC token, rejected a different finger, and accepted the enrolled finger again
after all fingerprint services were restarted. A subsequent normal boot
(`run-009`) automatically started the service and
reloaded the same enrollment and authenticator ID. This is real secure-OS
enrollment/matching, not a fabricated success response.

The installed package is `/opt/oneplus13-fingerprint`. Persistent encrypted
templates, Gatekeeper handle and QTEE filesystem state are under root-only
`/var/lib/omarchy-fingerprint`; `FP_STATE_DIR` binds its `data` and `var/lib`
subtrees into the runtime. The persist partition remains read-only. A private
pre-migration state archive and logs are in `/root/op13-dev/credential-lab`.

`scripts/start-native-fingerprint.sh`, launched by the native session, serves
the existing shell's `/run/omarchy-fingerprint/fingerprint.sock` with mode
0600. The socket reports one finger, sensor `(720,2353,111)` and panel
`1440×3168`. At this checkpoint no credential was set. Recognition
after a service restart passed. See the later PIN enrollment notes above.

The shared client's credential loader now refuses unreadable, malformed,
oversized or symlinked credential files. Previously a truncated file could
fall through to the unprotected legacy/no-credential path. Only a genuinely
absent credential file permits legacy migration; a valid saved credential
keeps the same format. Failure exits before publishing a status, so the
shell retains its cached lock requirement while the service is unavailable.
Seven host tests compile and exercise the actual credential I/O code with
temporary files, including a maximum-size atomic save/reload. The Bionic
client builds cleanly; its original installed binary is preserved privately
under `/root/op13-dev/credential-safe`. Enrollment files were not edited.

New pieces and corrections:

- `fp-mink.c` and `mink-bridge.c` carry genuine Mink object invocations to
  native libqcomtee for stock Gatekeeper and KeyMint. The runtime builder's
  `--credentials` mode supplies their dependencies and captured OS/security
  properties; missing properties previously left KeyMint waiting.
- `mink-rpmb-guards.patch` enables only explicitly opted-in authenticated
  RPMB writes, validates frame/buffer bounds and device results, and refuses
  key programming. `RPMB_ALLOW_AUTH_WRITE=1` is enabled by the service:
  these are real persistent secure-storage writes, unlike the original
  RAM-only file experiment. Stock `keymaster64.elf` is in the private firmware
  package alongside the fingerprint trusted apps.
- `fp-touch.c` supplies the small stock OplusTouch surface used to control
  fingerprint touch mode. The shared client uses `TOUCH_EVENTS=board` on
  this phone. Sending framework pointer-down callbacks started a factory
  sensor test, changing the HAL out of enrollment mode. Native board
  touch events alone produced all successful captures. `BOARD_UI_READY`
  stays asserted across finger lifts and is cleared at operation end.
- `fp-gpfs-legacy.c` implements the legacy absolute-path GPFS commands 0–3
  missing from minkipc. Without this, enrollment reached its final sample
  but could not save. Access is confined to the lab's fingerprint directories,
  symlinks/traversal are rejected, and factory-calibration writes are denied.
  Requests larger than 500 KiB transfer one bounded chunk, matching stock;
  the caller advances by the returned byte count. Local tests cover chunking,
  backup, EOF, rename/remove, malformed requests and confinement.
- The property directory permits capability-free Android services to publish
  actual calibration results. No successful calibration property is forged.
- Lab startup refuses overlap; stopping kills the namespace init because
  default SIGTERM does not terminate namespace PID 1.

Build the legacy handler together with minkipc's normal GPFS sources and
apply `adapter/userspace/fingerprint/mink-gpfs-legacy.patch` to its dispatcher.
Set `FP_GPFS_ROOT` to the lab root (the lab launcher does this). Test with:

```sh
python3 devices/oneplus13/scripts/fingerprint/test-gpfs-legacy.py
```

The native service owns the single allowed HAL session. Do not run a second
`fp-client` beside it. For a stopped service/manual lab, the board-correct
launcher is `fp-client-oneplus13.sh LAB_DIR enroll|auth|list|props [ARGS...]`.
All proprietary firmware/runtime files and encrypted enrollment state stay
outside git.

The sections below record earlier milestones and superseded blockers.

The owner's requirement: the fingerprint reader must work, through the
secure OS, as on the Pixel (there, stock's own HAL ran in a chroot and
talked to the trusted app through Trusty's IPC; we never drove the sensor
ourselves).

## What stock runs (from the captured odm and vendor images)

- **Sensor:** ultrasonic, under the display
  (`odm/etc/permissions/oplus.fingerprint.ultrasonic_fp_support.xml`); the
  board node is `oplus,fp_spi` (interrupt TLMM 99, reset TLMM 78, power
  TLMM 83 and a 3.0 V LDO). Its SPI controller is not in Linux's device
  tree at all: TrustZone owns it, and only the trusted app talks to the
  sensor.
- **Trusted apps** (QTEE, split images in `odm/firmware`): `uff_gx` (Goodix,
  `.cali.gx_g3s`), `uff_spi`, and `uff_face` for face unlock.
- **HAL:** `odm/bin/hw/vendor.oplus.hardware.biometrics.fingerprint@2.1-service_uff`
  (OPLUS "UFF", unified fingerprint framework; AIDL fingerprint V3 plus
  OPLUS HIDL 2.1). It:
  - picks the trusted app by sensor type (`uff_gx`, `uff_jv*`, `uff_egis`,
    `uff_silead`, ...) and loads it from `/odm/firmware`;
  - opens `/dev/fingerprint_dev` (the board driver: power, reset, interrupt
    events);
  - reads factory calibration from `/mnt/vendor/persist/fingerprint/`
    (`fingerprint_cali.bin`, serial number, history);
  - uses `/proc/touchpanel/fp_enable` and touch events for finger-down, and
    the display's HBM nodes (`/sys/kernel/oplus_display/hbm`, `nit_brightness`);
  - looks up OPLUS services (osense, performance, touch, commondcs, stats)
    that a shim can answer as absent, as the Pixel's did for power and
    sensors.
- **Secure OS path:** the HAL links `libQSEEComAPI.so`, which on SM8750 is
  built on Qualcomm's object invocation (`libminkdescriptor.so`, `libqcbor`):
  everything goes through `/dev/smcinvoke` (Qualcomm's securemsm driver,
  not in mainline). `qseecomd` (vendor) serves QTEE's listeners (secure file
  system, RPMB) to the secure OS.

## What mainline has

- `drivers/tee/qcomtee` (`CONFIG_QCOMTEE=m`, built here): QTEE's object
  invocation protocol behind the TEE subsystem (`/dev/tee*`), with
  callback objects served from userspace (supplicant requests). It is the
  same protocol `/dev/smcinvoke` carries, with a different user interface.
- `qcom_scm` with shared-memory bridge (`QCOM_TZMEM_MODE_SHMBRIDGE`) and the
  QSEECOM driver for UEFI variables (not a general app interface).

## Findings (October 13, evening)

- Mainline reaches QTEE: `qcom_scm` registers the `qcomtee` device at boot
  (its probe invocation succeeded), and loading `qcomtee` reports
  `QTEE version 5.2.0` and creates `/dev/tee0`.
- The HAL's whole secure-OS surface is four `libQSEEComAPI` calls:
  `QSEECom_start_app`, `QSEECom_send_cmd`, `QSEECom_send_modified_cmd`,
  `QSEECom_shutdown_app`.
- Stock's `libQSEEComAPI.so` in turn needs only three symbols from
  `libminkdescriptor.so`: `TZCom_getClientEnvObject`, `TZCom_getFdObject`
  (a dma-buf as a memory object) and `TimedRetryForwarder_new`; everything
  else is Mink object invocations compiled into it (app loader, controller,
  legacy app commands), plus `libqcbor` and the dma-buf heap allocator.
- So the bridge is a replacement `libminkdescriptor.so` (option 2 below)
  whose objects forward Mink invokes (op, buffers in/out, objects in/out)
  to `TEE_IOC_OBJECT_INVOKE` on `/dev/tee0`, the same model; stock's HAL
  and `libQSEEComAPI` run unmodified in the chroot.
- Reference: Qualcomm's `quic-teec` (libqcomtee, BSD-3-Clause), the
  userspace the mainline driver documents. Its `tests/ta_load.c` loads a
  trusted app the way stock does (client environment → `IAppLoader`
  `loadFromBuffer`/`loadFromRegion` → `IAppController` `getAppObject`),
  and `mem_obj.c` makes memory objects. Callback objects (QTEE calling
  back into Linux, which the TA's secure storage listeners need) go
  through its supplicant path. Copy under `out/fp-survey/quic-teec`.

## Findings (October 13, night)

- The fingerprint app loads: `adapter/userspace/fingerprint/fp-ta-load.c`
  (libqcomtee) gets the QSEECom compatibility loader (UID 122);
  `lookupTA("uff_gx")` answers "not loaded", and `loadFromRegion` with the
  rebuilt 15 MiB ELF in a memory object returns success and an app object.
- `loadFromBuffer` refuses a buffer this large (EINVAL), and the memory
  object first failed to allocate: qcomtee's pool is limited to 4 MiB of
  contiguous pages. `kernel/tee/0001` takes larger buffers from CMA.

## The board side (October 13, night, image 65)

- `kernel/fingerprint/oneplus13-fp.c` gives stock's HAL its
  `/dev/fingerprint_dev`: stock's UFF interface (OnePlus's GPL
  `uff/driver/fp_driver.c`: ioctls on magic 'O', events read() as
  `struct fingerprint_message_t`; netlink refused so the HAL reads), power
  on TLMM 83, reset on TLMM 78, interrupt on TLMM 99 (rising), from
  `kernel/sm8750-oneplus13-fingerprint.dts` (stock's `oplus,fp_spi` node).
  Stock's touch firmware reports the finger over the sensor; here the
  shell writes `1 X Y` / `0` to the device's `touch` attribute, and
  `ui_ready` stands in for the panel's fingerprint UI notifications.
- Powered, the sensor answers every reset pulse with 19 interrupts within
  500 ms (`scripts/fingerprint/fp-board-test.py`); off again after the test
  (all three pins low).
- Image 65 (`native-persistent65-fp`, c0ea88bd..., RAM boot) is image 64
  plus that node and binder with binderfs (`CONFIG_ANDROID_BINDER_IPC`,
  `CONFIG_ANDROID_BINDERFS`; built in, they cannot be modules), which
  stock's HAL, its service managers and Waydroid need.

## Stock's HAL running (October 13, night, image 65)

`scripts/fingerprint/fp-hal-lab.sh` runs stock's fingerprint HAL with
servicemanager, hwservicemanager and vndservicemanager on binderfs in a
RAM-only chroot (runtime from `scripts/fingerprint/fp-runtime.py`: 231
files from the stock system, system_ext, vendor and odm images, Bionic
from the runtime APEX; stock code, kept under out/). Pieces:

- `adapter/userspace/fingerprint/qtee-bridge.c` (glibc, libqcomtee) serves
  the HAL's QSEECom calls on a Unix socket: load an app (lookupTA, else
  loadFromRegion from `NAME.elf` or stock's split `NAME.mdt`/`.bNN`),
  IQSEEComCompat sendRequest, release. A modified command's dma-bufs are
  copied into QTEE memory objects and back.
- `fp-qseecom.c` is the chroot's `libQSEEComAPI.so` (Bionic, no libc
  headers' ABI): the four calls the HAL makes, over that socket.
- `fp-shim.c` extends the Pixel lab's shim: OPLUS's services absent, the
  few system-only libbinder functions the system libbinder_ndk needs from
  the vendor libbinder, hwservicemanager's SELinux handle, properties set
  through libc going to the file store.
- `enter-android.c` enters the chroot without capabilities, with a
  per-program library path (system programs search /system first).
- binderfs gets its binder, hwbinder and vndbinder devices through
  binder-control (this kernel names no default devices); the qseecom heaps
  are the system dma-buf heap under their names.

Result: the HAL starts `uff_spi`, whose command identifies the sensor
(`G_DOLPHIN_GUM_uff`, ultrasonic), then `uff_gx`, reads some 25 config
values from it, sets stock's properties (sensor location 720::2353, icon
size 221) and runs the app's init: Goodix's matcher (V03.01.00.41) and
sensor code (V02.00.00.11) start, read the module's QR code from the
sensor and then stop on calibration: the app reads
`/mnt/vendor/persist/data/cali_data_0.so` and its cached parameters
through QTEE's file service, which calls back into Linux through a
listener stock's qseecomd registers (legacy QSEECom listeners: the invoke
returns "blocked on listener" and the kernel's qseecom driver serves it).
Mainline has no listeners, so every file operation fails inside the app.

**Listeners served (later that night):** Qualcomm's open-source minkipc
(github.com/quic/minkipc, BSD-3-Clause) has `qtee_supplicant`, an open
qseecomd: QTEE's file, GP file and time services as listener callback
objects over mainline's qcomtee. Built on the phone (its IDL headers made
on the laptop with quic/mink-idl-compiler v0.2.0 built from source;
PKCS#11, RPMB and TA autoload left out), it runs from `fp-hal-lab.sh` in a
mount namespace of its own where `/mnt/vendor/persist`, `/data/vendor` and
the secure file system's directories are the lab's RAM copies, so nothing
reaches the persist partition or RPMB. With it the app reads its factory
calibration (`cali_data_0.so`, 197114 bytes, version 7), and the HAL
finishes: "success to init UFF FP HAL!", `IFingerprint/default` registered,
the app reads the sensor's chip ID (0x20a) and runs its broken-sensor check
while the sensor's interrupts reach the HAL through oneplus13-fp. The
`/data/vendor/persist/data` caches (base images, finger info) are missing
on a first run, as on a fresh stock install.

**The client (October 14, later):** the Pixel's `fp-client` (shared source,
`devices/pixel7pro/fingerprint/fp-client.c`) now takes `SENSOR=X,Y,R`,
`TOUCH_SCALE` (this touchscreen reports tenths of a pixel), `BOARD_TOUCH`
(oneplus13-fp's `touch` attribute, written with every finger down and up)
and an empty `LHBM` (an ultrasonic sensor needs no light); built against the
OnePlus 13 runtime's Bionic and libbinder_ndk, run through
`scripts/fingerprint/fp-hal-exec.sh` (`enter-android` keeps the variables
`ENTER_KEEP` names). Against stock's HAL it reads the sensor's properties,
lists enrolments (none) and the authenticator ID.

Enrolment needs a genuine auth token: the HAL refuses enrol without a
valid gatekeeper token, as it should. Stock's gatekeeper and KeyMint HALs
(`android.hardware.gatekeeper-service-qti`, `libqtigatekeeper`;
`libqtikeymint`) reach QTEE through `libkeymasterdeviceutils` and
`libminkdescriptor` (`TZCom_getClientEnvObject`: Mink objects, not
QSEECom), so they need a `libminkdescriptor.so` for the chroot that carries
Mink object invocations to libqcomtee, as `fp-qseecom.c` does for QSEECom.
Enrolment also asks for OPLUS's touch service
(`vendor.oplus.hardware.touch.IOplusTouch`: initialize, isTouchNodeSupport,
touchReadNodeFile, touchWriteNodeFile), which stock uses to switch the
touch firmware's fingerprint mode.
At that checkpoint, next: the libminkdescriptor bridge for gatekeeper and KeyMint (the lock
PIN becomes a real gatekeeper credential), the touch service, then the
fingerprint service and lock screen as on the Pixel.

## October 14 lab review

The HAL and client were retested on RAM image 68: QTEE initialization,
sensor properties and enumeration of zero enrolled fingers pass. These
queries do not establish enrollment or authentication support.

- Use `fp-hal-exec.sh DIR /system/bin/fp-client ...` with its **default
  vendor library path**, as the HAL does. Forcing the system library path
  selects a different Binder service manager and cannot find this HAL.
- Restarting the lab recursively changed the existing mode-0600 client
  lock to UID1000. Capability-free root could no longer open it; the
  client's error incorrectly said another client was running. The lab now
  restores that lock to root ownership while preserving its inode/flock.
- A client using the system Binder path exposed an Android 16
  servicemanager abort when the kernel supplied no caller security context.
  [AOSP's Access.cpp change](https://android.googlesource.com/platform/frameworks/native/+/06e3c3fab8678d989512eb94879d4b8740c2e89a%5E2..06e3c3fab8678d989512eb94879d4b8740c2e89a/)
  requires a context for remote transactions. The OnePlus lab shim now
  preserves a real Binder SID if present, otherwise supplies the same
  synthetic `fingerprint_lab` context as its existing SELinux compatibility
  functions. This is confined to the private binderfs lab and is not an
  authorization implementation for a production Android system.

Factory calibration remained read-only; no Gatekeeper credential or
fingerprint was enrolled, and RPMB was not enabled. The missing
Gatekeeper/KeyMint bridge remains the next enrollment dependency.

## Bridge design: a libQSEEComAPI on libqcomtee

Simpler than emulating the Mink ABI: reimplement the four calls the HAL
uses, as Qualcomm's own kernel QSEECom-over-objects does
(securemsm-kernel `smcinvoke/si_core_xts/qseecom.c`, with
`IQSEEComCompat.h` and `IQSEEComCompatAppLoader.h`; copies under
`out/fp-survey/securemsm`):

- `QSEECom_start_app(handle, "/odm/firmware", "uff_gx", sb_size)`: client
  environment → `IClientEnv_open(CQSEEComCompatAppLoader_UID = 122)` →
  `lookupTA(name)`, else `loadFromBuffer(elf, name)` → an `IQSEEComCompat`
  app object. The apps are split images (`uff_gx.mdt` + `.b00`–`.b08`):
  rebuild the ELF by placing each segment file at its program header's
  offset. Allocate the shared buffer (`ion_sbuffer`) the HAL writes into.
- `QSEECom_send_cmd`: `IQSEEComCompat_sendRequest(req, rsp → req, rsp)`
  (op 0; four input buffers, two output buffers, four input objects),
  `is64` from the ELF class, no embedded offsets, no memory objects.
- `QSEECom_send_modified_cmd`: the same with the fd table's command-buffer
  offsets as the embedded offset array and each dma-buf fd as a memory
  object (up to four).
- `QSEECom_shutdown_app`: release the app object (`unload` when last).

Stock's HAL links `libQSEEComAPI.so` by name, so the replacement sits in
the chroot's `/vendor/lib64`. Open: wrapping the HAL's dma-buf fds as
QTEE memory objects through the TEE subsystem, and the TA's secure
storage callbacks (listeners), which stock serves from `qseecomd`.

## Plan

1. **Kernel:** load `qcomtee` and check it reaches QTEE (the root and client
   environment objects answer). Port OPLUS's `fp_spi`/UFF board driver
   (GPL, in OnePlus's kernel modules source) for `/dev/fingerprint_dev`.
2. **The bridge:** give stock's libraries `/dev/smcinvoke` semantics on top of
   `qcomtee`: either an LD_PRELOAD shim translating the smcinvoke ioctls
   (invoke, callback accept/server, local object acknowledgement) to TEE
   object-invoke and supplicant calls, or a drop-in `libminkdescriptor.so`
   with the same exports (`TZCom_getClientEnvObject`, `FdWrapper_*`,
   `MinkCBContext`...) built on `qcomtee`. Linaro's QCOM-TEE userspace
   library is a reference for the latter.
3. **Secure storage:** run stock's `qseecomd` (or serve its listeners) so the
   app can reach its storage; RPMB through the UFS RPMB LUN as on the Pixel.
   Writes to secure storage need the owner's approval first, as on the
   Pixel.
4. **The lab:** stock's HAL in a RAM-only chroot (binderfs, servicemanager,
   vndservicemanager, the shim answering OPLUS service lookups), then a
   client playing FingerprintService (enroll, authenticate), then the lock
   screen, as on the Pixel.

Risks: `qcomtee` on this firmware is untested here; the smcinvoke/qcomtee
semantics differ in details (object fds versus TEE object ids, memory
objects through dma-buf); the trusted app may check the device's state (an
unlocked bootloader) and refuse; the ultrasonic sensor may need the display
in a particular state during capture.

Stock files stay out of the repository (proprietary): they are extracted
under `out/fp-survey/` from the captured odm and vendor images.
