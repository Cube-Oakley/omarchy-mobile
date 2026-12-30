# Native audio and sensor DSP file services

Source: [Qualcomm FastRPC](https://github.com/qualcomm/fastrpc/tree/a56e9d4de3614a8d8f4b0e15ff561350c4b686e3),
commit `a56e9d4de3614a8d8f4b0e15ff561350c4b686e3`, BSD licenses in the source.
Apply `0001-single-attempt-and-readiness.patch`. It reports readiness only
after default-listener registration and event-FD setup, logs to stderr and
returns after an error instead of retrying a partially initialized DSP.

Generate configure files with `autoreconf -fi` on the host, then build inside
the phone's native Arch root:

```sh
./configure --prefix=/opt/oneplus13-fastrpc
make -j4 -C src libadsprpc.la libadsp_default_listener.la adsprpcd
```

Native dependencies include GCC, pkg-config, libyaml, libbsd and libmd.
The tested additions were signed Arch Linux ARM `libbsd 0.12.2-2` and
`libmd 1.3.0-1`; their signatures were verified with the installed ARM keyring.
No Android libc or stock host executable is required.

The private package contains:

- `bin/adsprpcd` from `src/adsprpcd`.
- `lib/libadsprpc.so.1.0.0`, `lib/libadsp_default_listener.so.1.0.0`
  and their `.so.1` symlinks, from `src/.libs`.
- `files/dsp/`: this phone's captured `dsp_a` ADSP files, already used by
  the native sensor package.
- `files/vendor/nlc_bgth_v1_5.so`: this phone's captured ODM library.
- `files/vendor/chre_qsh_shim.so`: this phone's captured vendor library,
  used by the independent sensor listener.
- `SHA256SUMS`: hashes for all regular files above.

Keep these binaries and firmware private. `start-native-dsp-audio.sh` runs
`adsprpcd audiopd adsp` with read-only library mounts, private PID/network
namespaces, temporary storage and only the FastRPC/system-DMA-heap devices.
Factory/NV paths are absent. The supervisor requires its readiness line
before permitting NLC graph startup, and allows only one attempt per boot.

## Kernel prerequisite

`kernel/fastrpc/0001-static-process-context-selection.patch` adds the
explicit `qcom,static-pd-contexts` opt-in profile. It defers context allocation
until attach/create, refuses pre-initialization invokes and DMA allocations,
serializes initialization, and prevents repeated initialization on a file.
It supports root, audio and sensor services; dynamic user PD and OIS requests
are not yet implemented by this profile. Untagged legacy trees retain their
previous allocation behavior.

The captured stock DT and shipped `frpc-adsprpc.ko` establish:

| Service | DT process type | SID | Stream pairs |
| --- | --- | --- | --- |
| Root | 1 | 3 | `1003/80`, `1043/20` |
| Sensors | 3 | 4 | `1004/80`, `1044/20` |
| Audio | 2 | 5 | `1005/80`, `1045/20` |

These process types differ from wire PD identifiers. The earlier single-bank
sensor profile worked on SID 5, but labeling SID 5 as the stock sensor bank
was incorrect. The updated DT explicitly selects each service's own bank.
Sensor and audio startup share a module-loading lock.

## Evidence and rollback

RAM image 77 preserves image 76's UFS fix and adds only the static-context DT
configuration. On boot `run-001`, sensor startup
selected SID 4 and produced accelerometer samples. The isolated audio daemon
selected SID 5 and registered its listener. Five unopened descriptors refused
invokes without consuming banks; root attach selected SID 3, repeated attach
and duplicate ownership were refused, and root was reusable after close.
67 accelerometer samples followed the audio trial.

On RAM boot `run-002`, the audio daemon served
NLC through `fopen_with_env_fd` and released its shared-buffer mapping. AMDB
registration, graph open/configure/prepare/start and an eight-second silent
playback passed. This establishes library loading and graph operation, not
acoustic quality or effective limiting. Runtime logs and builds are private
under `out/audio-survey/fastrpc-native`.

The original sensor module/manifest and pre-NLC audio module, firmware,
manifest and startup scripts are saved under
`/root/op13-dev/fastrpc-native/before`. Restore the speaker marker to
`cph2655-speaker-v1` with the baseline firmware/manifest when returning to
image 76, because that image lacks explicit context routing. Restore modules
and startup scripts as a set and run depmod for the private audio tree.

Installed image 77 (SHA256
`66de8a29b2a0c1dca5612fb0966fd213ae8b8953801a349c06730d02c426cb05`)
boot `run-003` reproduced service readiness,
NLC loading, context guards, voice/microphone and camera checks, the saved
fingerprint enrollment and 65 accelerometer samples. Complete boot readback
and both GPT success markers passed. The subsequent sensor-service update
below replaces HexagonRPC without changing image 77.

Optional `oemconfig.so` and test-signature lookups return ENOENT in the loader
log; diagnostic traces identify those filenames. No test signature is supplied.
The original NLC file loads successfully afterward. The production library
uses normal logging; verbose private trial logs are retained as evidence.

## Persistent calibrated sensor service

`start-native-dsp-sensors.sh` runs `adsprpcd sensorspd adsp` on SID 4,
independently of audio on SID 5. It supports the extended file-descriptor
loading operation that terminated HexagonRPC, and loads captured
`sns_tppe.so` and `chre_qsh_shim.so`. After initialization settles, discovery
returns 95 endpoints; the additional endpoint is Google's CHRE shim. Some
virtual sensor identifiers change between boots, so compare names/types as
well as SUIDs. A CHRE endpoint does not establish working nanoapp support.

The existing `/opt/oneplus13-sensors/hexagon-files` supplies captured config,
ODM config, socinfo and the 748 registry files. Add these private inputs:

| Installed under `/opt/oneplus13-sensors/` | Captured source |
| --- | --- |
| `native-files/registry-meta/sns_reg_version` | `sensors/registry/sns_reg_version` in stock `persist-files.tar` |
| `native-files/registry-meta/parsed_file_list.csv` | `sensors/registry/parsed_file_list.csv` in the same archive |
| `native-files/camera/Rear_third_camera_info.bin` | `camera/Rear_third_camera_info.bin` in the same archive |
| `native-files/config-mtimes.json` | Original file paths, SHA256s and integer mtimes from `android-sensors.tar` and `android-odm-sensors.tar` |

Each timestamp JSON record contains `path`, relative to the sensor package
(for example `hexagon-files/sensors/config/pakala_ccd_base.json`), `sha256`
and `mtime`. Verify contents against the original archives before restoring
their timestamps; there are 165 config records. Include the four new files
and all 920 original sensor/config/socinfo inputs in `files.sha256`.
This is separate from `modules.sha256`; the DSP package manifest also includes
the added CHRE library. Install both sensor startup scripts executable.

**Keep the registry version/index and original configuration timestamps.**
The earlier helper exposed only the inner registry directory. Giving the
native service that incomplete directory caused firmware to replace factory
biases with defaults in the disposable copy. Restoring timestamps alone did
not fix it. Supplying the captured version and file index caused firmware to
read the saved calibration, with all 748 RAM registry files matching the
originals after startup and measurements. The accelerometer's calibration
event then reported its exact captured nonzero bias instead of zeros.

Startup verifies hashes and config timestamps, copies the complete registry
into `/run/oneplus13-sensor-persist`, and gives only that RAM copy writable
access. Copy ownership must be root: retaining Android's numeric owner makes
the capability-restricted listener unable to update its index. Sensor config,
libraries, socinfo and captured camera identity remain read-only. No live
factory partition or modem NV is exposed. Updates do not persist over reboot.
The service allows one attempt per boot; failure requires a clean reboot.
The supervisor additionally requires actual accelerometer samples before
starting sensor-proxy. Logs are `/run/oneplus13-dsp-sensors.log` and
`/run/oneplus13-sensors.log`.

Installed boot `run-004` passed automatic
sensor/audio listener startup, factory accelerometer bias comparison,
saved fingerprint enrollment, muted local voice profile switching,
microphone restoration (153,600 frames, RMS 494.17), and 30 frames from
each of the four cameras. Real accelerometer, gyro, magnetometer, pressure,
front RGB, rear RGB/flicker/spectral and proximity reports passed. All 748
registry files matched after startup; sampling proximity subsequently updated
only its `dynamic_cali_offset` in RAM (version incremented), preserving factory
fields and every original package hash. Private inventories, measurements and trial logs
are under `out/audio-survey/fastrpc-native`. Board revision
`/proc/oplusVersion/pcbVersion` remains absent; do not fabricate it.
An all-zero firmware mount-matrix warning remains a separate orientation
issue. Actual axes, call quality and physical motion tests still need acceptance.

For rollback on image 77, restore
`/root/op13-dev/fastrpc-native/sensors-trial/start-native-sensors.before`
to the startup directory and reboot. This returns to HexagonRPC and its known
calibration/extended-operation limitations; the audio listener remains intact.
`config-mtimes-before.json` records the old extraction timestamps for diagnosis,
not values to restore during ordinary deployment. Firmware, calibration and
raw evidence must remain private.
