# Alert slider, IR LED, NFC power and torch — October 13, 2026

All four are in `kernel/sm8750-oneplus13-slider.dts` (the top of the board tree
since `native-persistent33-controls`) and loaded by
`scripts/start-native-controls.sh` from the session: their modules live in the
private module tree, which the kernel cannot autoload from.

## Alert slider

An AK09970 three-axis hall sensor (company 0x48, device 0xC1) at 0x10 on I2C
hub 9, 1.8 V from PM8550 L1B, reads the slider's magnet (stock
`oplus,dhall-ak09970`; the vendor driver is `oplus_ak09970.c` and
`oplus_tri_key.c` in the OnePlus kernel release).

`kernel/controls/oneplus13-alert-slider.c`:

- Single measurements (register 0x21 = 1, then 0x17: status, Z, Y, X,
  big-endian) from deferrable work every 200 ms: the sensor is powered down
  between them and an idle CPU is never woken for it.
- Positions by stock's calibration-free rule (`threeaxis_reboot_get_position`
  with the DT's `default_position_xtolen` 4000/5000): x, negated when y is
  negative, above 4000 is the top, below -5000 the bottom, the middle
  otherwise. A position must read the same twice before it is reported.
- Reported on the sound-profile axis (`ABS_SND_PROFILE`), as the OnePlus 7
  Pro's slider is: top Silent, middle Vibrate, bottom Ring. The shared shell's
  `omarchy-mobile-controls` finds it by that capability and reports
  `"slider": "silent"`.
- sysfs: `raw` (a fresh x y z) and `position`.

Verified: reads about ±10 counts of noise; the slider's current position reads
as the top (Silent). Not yet verified: the middle and bottom positions (needs
the owner to move it) and the stock factory calibration, which refines the
thresholds on stock.

## Magnetic accessory sensor — October 14

CPH2655 has a separate MXM1120 Hall sensor at 0x0f on I2C hub 9, powered
by L1B (1.8 V) and L2B (3.008–3.048 V). Its identity register reads 0x9c.
The wiring, sensitivity selection and signed 10-bit sample format come from
[OnePlus's published driver](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750/blob/d50b305f7da9e14715a25120a4ac7b1a4b8b97c3/vendor/oplus/kernel/device_info/magnetic_cover/magcvr_src/hardware/magcvr_mxm1120.c)
and the handset's stock device tree.

`kernel/controls/oneplus13-cover.c` exposes an IIO device named
`oneplus13-magnetic-cover` with `in_magn_raw`. It powers the sensor for each
read, uses polling with interrupts disabled, then releases both supply votes.
The shared L1B remains on for the slider; L2B returns to zero users. No
factory calibration is changed. Physical units, cover detection thresholds,
wake events and application behavior are deliberately not asserted from raw
readings alone.

Image 70 is installed on `boot_a`; normal boot, automatic loading and a raw
read passed, and the complete partition readback matches its artifact. Its
RAM test passed five initial reads and 40 concurrent reads from
four workers, with values -3 to -1 at the stationary phone. All four cameras
also delivered 30-frame captures; saved fingerprint enrollment, six audio
PCMs, NFC and Iris remained available. A magnetic accessory test is pending.
`sm8750-oneplus13-cover.dts` extends image 69 with only the new sensor and its
L2B supply. The native controls helper loads the module when that node exists.
Private source provenance, module and boot artifacts remain under
`out/source-survey/official-cover`, `out/cover-v1`, and
`out/native-persistent70-cover`.

## IR LED

On SPI 5 (QUP1 SE5, GPIOs 52-55), chip select 0, up to 5 MHz, powered by
PM8550 L9B (shared with the fingerprint sensor). Mainline `ir-spi` drives it
(`CONFIG_IR_SPI`, `CONFIG_LIRC`; `kernel/controls.config`) as `/dev/lirc0`, a
raw IR transmitter.

- `kernel/controls/0001-media-rc-ir-spi-use-the-documented-supply-name.patch`:
  the binding documents `power-supply`, the driver asked for
  `irda_regulator` and got a dummy, so the LED was never powered.
- L9B's range is stock's, 2.96-3.104 V. A fixed 3.06 V (the stock IR core's
  request) is off the LDO's 8 mV grid: the regulator failed to register and
  took the whole PM8550 regulator group with it, USB's supplies included, so
  the boot never came up (images 31 and 31b, bisected).

Verified: NEC frames at 38 kHz go out in their real length (69 ms) with L9B
switched for each transmission. Not yet verified: that the LED lights (a
phone camera shows it).

## NFC NCI transport — October 14

Installed image 69 adds `kernel/sm8750-oneplus13-nfc.dts`: SN220 at QUP1 SE0
(`a80000`, address 0x28), VEN GPIO34 and level-high interrupt GPIO75. The
wiring and pull-down match the captured CPH2655 stock tree. It replaces the
power-only node so two drivers cannot claim VEN. No firmware-download GPIO
is wired; GPIO35 is CLKREQ and GPIO174 is a VBAT monitor, not outputs.

The existing upstream `nxp-nci_i2c`, `nxp-nci`, `nci` and `nfc` modules expose
`nfc0`. CORE_RESET/INIT, three repeated on/off cycles and a five-second
RF discovery cycle passed. Actual tag detection/data exchange remains
pending an NFC tag. Firmware emits additional notifications `0x12a` and
`0xf36` that the generic driver does not interpret; successful discovery
commands alone do not prove RF performance or stock-equivalent support.

The private `/opt/oneplus13-nfc` package contains upstream
[neard](https://github.com/linux-nfc/neard/tree/1d4f601268c237c593d1f3d39ea43a2e7b709526)
with tag types 1–5 and P2P, built with embedded secure-element support off.
Its NDEF parse/build and SNEP tests all passed. Build with Meson:
`--prefix=/opt/oneplus13-nfc --sysconfdir=/opt/oneplus13-nfc/etc
-Dsystemd=disabled -Dese=false -Dtools=true`, then Ninja. The phone's existing
Meson is `/var/tmp/pydeps/meson-1.12.1/meson.py`; source/build are in
`/var/tmp/neard-op13`. Install the daemon/tool privately and the reviewed
D-Bus policy at `/etc/dbus-1/system.d/oneplus13-neard.conf`, then reload D-Bus.
The private config sets `DefaultPowered=false`, `ConstantPoll=true` and
`ResetOnError=true`; binaries/config have a SHA256 manifest.

`adapter/nfc.py` is linked at `~/.config/omarchy-mobile/nfc`; the shared
Settings helper supports that optional adapter while preserving other boards'
GPIO behavior. On starts neard's Initiator discovery. Off explicitly stops
polling before power-down (otherwise Linux returns EBUSY). Both the adapter
and shared Settings command completed on/status/off cycles. Startup loads the
NCI stack and honors the existing saved preference; NFC is currently off.
The adapter retains power-only behavior on the previous recovery image.
No firmware was flashed, no tag payload was written, and no secure-element
operation was issued. Payments and card emulation are not established.

`scripts/nfc-control.py` is a bounded netlink diagnostic, separate from the
Settings/daemon path. Do not use it to change state while neard owns a poll
loop. Backups and private probe logs are in `/root/op13-dev/nfc-v1`.

## Torch

PM8550's four-channel flash block (0xee00), channels 0 and 1 as stock's main
camera uses them (stock limits 1.5 A flash, 500 mA torch per channel), as one
white LED for mainline `leds-qcom-flash`: 500 mA torch range across both
channels, 1.5 A flash, 1.28 s flash timeout. The shell's controls find
`white:flash` and light it at half the torch range. Verified: lit at the
lowest level with no fault reported; the shell lists the torch as available.
Not yet verified: the light itself.
