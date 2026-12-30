# TOF8801 laser ranging — October 14, 2026

The stock device tree describes alternatives at 0x41 (TOF8801) and 0x42
(TMF8806). This CPH2655 responds at **0x41**, chip ID **0x07**, revision **3**;
0x42 does not acknowledge. The stock input-device name `tof8801` was correct.

## Native bring-up

Installed image `out/native-persistent71-tof/boot-persistent.img`, SHA256
`31df9b0c3e0950ea85972644b07bb2bd398317b11ca5f2d4ccd4264cedf4746f`,
extends image 70 with I2C hub 2 (0x988000, GPIO68/69, 400 kHz) and
a diagnostic power device. Normal boot, complete partition readback and
off/sample/off checks passed. The power path is
L5M I/O (1.8 V), L16B analog (stock 3.1 V rounded to the supported 3.104 V
step), then PM8550VE-I/SID8 GPIO3 at VIN1. These are shared camera supplies;
no camera is streaming during the probe.

`kernel/tof/oneplus13-tof-power.c` defaults off. Its root-only `enabled`
attribute releases both supply votes and deasserts enable on explicit off,
module removal, or a 30-second deadline. The module loads automatically and defaults off. The board source is `kernel/sm8750-oneplus13-tof.dts`.

`scripts/tof-identify.py` finds the bus by its device-tree path, serializes
access, and always powers down in a `finally` block. Without arguments it
only reads identity/status at the two documented addresses. Optional RAM
loading accepts only the hash-pinned captured firmware and validates every
Intel HEX checksum/address before touching the sensor. Implemented bootloader
commands are limited to RAM address/write, upload initialization and RAM-remap
reset. There is no flash/OTP write or factory-calibration command.

The private stock `odm/firmware/tof8801_firmware.bin` SHA256 is
`b3763648d037f975186338df36f94894787c6632390f3fed25f6892c5f5fee58`.
Both existing independent file captures match. Uploading its 10,844 bytes
starts application 0xc0, major version 3. Power cycling returns to bootloader
0x80/version 16, as expected for a RAM patch.

## Factory calibration and ranging

An initial measurement without factory data returned status 0x27, documented
as missing factory calibration. The original 14-byte
`./camera/tof8801_fac_calib.bin` and separate clock-trim file were recovered
read-only from the already preserved `persist-files.tar`. Their source and
hashes are recorded privately under `out/tof-v1/private`. Original files and
partitions are untouched; no replacement calibration was generated.

The probe verifies the calibration's expected SHA256 and supplies those same
14 bytes to application RAM, using the stock extended-start command with the
factory-data-present flag. Timing is the stock 900,000 iterations and 66 ms
period. A bounded five-second run produced **81 reports**, confidence **63**,
and reported distances **354–358 mm**. The [manufacturer datasheet](https://look.ams-osram.com/m/277d0c5095367cb7/original/TMF8801-DS000648.pdf)
defines status zero as an uninterrupted measurement with the selected
`algImmediateInterrupt=0` mode; status three is for the alternative mode.
Result reads now begin at 0x1d and validate register-contents 0x55. Do not equate a transport result
with a calibrated physical measurement. The stored clock trim has not yet
been applied and a known-distance target has not been measured.

The installed adapter `/usr/local/lib/omarchy-mobile/oneplus13/range.py`
provides `status` (no power-up) and a bounded two-second `sample` command.
Its private `/opt/oneplus13-tof` package is mode 0700 with mode-0600 firmware,
original calibration, preserved clock trim and a provenance/hash manifest.
The native controls helper loads the power module on ToF-capable trees,
leaving the sensor off. Three repeated cold starts with coherent result reads
returned 32/32 high-confidence reports each, around 354–358 mm, and powered
down afterward. The adapter also passed status/sample/status, reporting off
before and after. All four cameras delivered 30-frame captures afterward;
fingerprint enrollment, six audio PCMs, NFC and Iris remained available.
The power driver now cancels its deadline and switches off on system suspend;
a live RTC-woken, USB-connected deep suspend passed on image 71. The sensor
was enabled before suspend and off afterward, with the same boot ID.

Eight host tests cover firmware corruption, missing EOF, overlap, out-of-RAM
addresses, loader errors/checksums, command allowlisting and stop-on-error.
After live probes both supply use counts return to zero. A separate test
left the powered sensor idle without userspace cleanup: after 32 seconds,
`enabled` read zero and both supply use counts were zero, verifying the
automatic deadline.

## Source and remaining work

Register/protocol and power-sequence references are the handset's stock tree
and [OnePlus's TOF8801 driver](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750/tree/d50b305f7da9e14715a25120a4ac7b1a4b8b97c3/vendor/oplus/kernel/camera/camera_extension/cam_sensor_module/cam_tof/cam_tof8801).
The private source manifest is `out/source-survey/official-tof/manifest.json`.

Remaining: validate physical distance and clock correction, verify repeated sessions, provide a persistent streaming/application interface,
integrate with autofocus where useful, and verify unplugged power management. Current
support is a bounded diagnostic, not stock camera feature parity.
