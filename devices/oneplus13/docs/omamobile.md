# Using the OnePlus 13 work in Omamobile

Start with the Linux camera drivers. They can feed the libcamera API
Omamobile already uses, and you can compile them on the OnePlus 13
kernel fork without changing any phone or installing this project's shell.

**[Apply the Omamobile patches](../omamobile/README.md)** for the
libcamera package, the kernel driver series and an optional, disabled
IMX615 front-camera board description. The quick object check below
is independent of those Git worktrees.

This comparison uses [Omamobile revision 076dd8c](https://github.com/omamobile/omamobile/tree/076dd8cf4b34422b65f761f1c19601bff4c16c7d).
Check the current [device notes](https://github.com/omamobile/omamobile/blob/main/device/dodge/NOTES.md)
and [contribution guide](https://github.com/omamobile/omamobile/blob/main/CONTRIBUTING.md)
before sending a change. The notes identify a
[separate SM8750 kernel](https://github.com/mrlund/linux-omamobile/tree/dodge-v4-20261220).
Its [review history](https://github.com/omamobile/linux-omamobile/pull/115)
provides context for how that fork relates to the core project.

> **Keep Omamobile's boot layout.** Its [device descriptor](https://github.com/omamobile/omamobile/blob/main/device/dodge/device.conf)
> keeps Android on A and uses B for Linux. This repository's test setup
> replaced `boot_a` and used `userdata` for Linux. Never copy this port's
> boot image, memory reservations, slot helpers or partition operations
> into an Omamobile installation.

## Reproduce the kernel check

Run these commands from the root of this repository on a Linux host with
an ARM64 cross toolchain and kernel build dependencies. Allow a few GiB
for the checkout and the separate build. The local clone needs the
exact commit named below.

```sh
mkdir -p devices/oneplus13/out
git clone --depth 1 --branch dodge-v4-20261220 \
  https://github.com/mrlund/linux-omamobile.git devices/oneplus13/out/dodge-linux
devices/oneplus13/scripts/check-camss.sh --omamobile devices/oneplus13/out/dodge-linux
```

The [check script](../scripts/check-camss.sh) creates a new detached
checkout at `367831f0d5484589f566b72df38df33667001bb0`, using the source
clone's object database. Keep the clone while inspecting the check tree.
The path is printed at the start and end. From that output directory use
`git diff --cached --stat` and `git diff --cached` to inspect only the
driver and binding changes. Keep the local Git configuration and
generated files private.

- The 47 [CAMSS patches](../kernel/camera/camss/) apply in sequence.
  They include upstream work with attribution, the SM8750 PHY sequences,
  C-PHY handling, buffer requirements and a CSID reset fix.
- The fork already carries other camera drivers. The [Kbuild adaptation](../kernel/camera/omamobile/dodge-sensor-kbuild.patch)
  replaces only the conflicting Makefile hunks of sensor patches
  0001–0004. It preserves the existing sensor and actuator entries.
- The fork retries activation of the lens and can defer it until focus
  is first requested. The [AK7316 adaptation](../kernel/camera/omamobile/dodge-ak7316.patch)
  replaces sensor patch 0005. It performs the standby initialization
  before either activation path. The other [sensor changes](../kernel/camera/sensors/)
  apply in order.
- The script merges the SM8750 fragment and [camera options](../kernel/camss.config)
  for the object check. The S5KJN5 driver needs a locally generated file,
  so it is disabled unless you pass the [S variant input](camera.md#check-the-linux-drivers)
  as the last argument. Keep `CONFIG_VIDEO_S5KJN5` disabled on any build
  missing that header.

Both variants compiled the affected ARM64 objects. The
[full kernel build](../omamobile/README.md#check-the-full-kernel-without-vendor-inputs)
also linked the ARM64 image and modules with the ultrawide disabled. The
[separate board test](../omamobile/check-front.sh) compiled the front
camera description and checked the enabled graph offline. Boot, autofocus
and live frames on Omamobile remain unverified.

## First hardware milestone

1. Compare the clocks, supply mapping, power domains, interconnect paths
   and SMMU stream IDs in [the hardware description](../kernel/sm8750-oneplus13-camera.dts)
   with the [proposed front graph](../omamobile/0001-arm64-dts-qcom-dodge-front-camera.patch)
   and the exact handset. The source device trees form an
   include chain with unrelated display, battery and boot assumptions.
2. Bring up a single path. The [front IMX615](../kernel/sm8750-oneplus13-camss.dts)
   is on QUP I²C9 at `0x10`, with CSIPHY4, four D-PHY lanes and a
   19.2 MHz master clock. It avoids a separate rear lens actuator and
   the proprietary ultrawide table. A failed linked sensor can keep
   the entire media graph from registering. The driver and DT agree
   on a nominal 709.25 MHz link frequency from the 24 MHz mode table.
   With the 19.2 MHz crystal the lanes actually run at 567.4 MHz.
   Check that assumption on hardware before changing either value.
3. Inspect `media-ctl -p`, use the CAMSS test pattern to check the path
   through CSID and VFE RDI, then validate RAW frames from one real
   sensor. Check stride, damaged rows, color order and the first frame
   after close and reopen. Include storage and display activity in the
   test. Stop on an interconnect timeout.
4. Start with the [libcamera package patch](../omamobile/0001-libcamera-OnePlus-13-sensors.patch).
   It carries the four sensors and IMX615 gain correction from
   [patches 0026–0027 and tuning](../adapter/camera/libcamera/) on top
   of Omamobile's existing software ISP changes. Test with `cam -l`
   and a short capture before lens selection in
   [omacam](https://github.com/omamobile/omacam). Its [package](https://github.com/omamobile/omamobile/blob/main/packages/omacam/PKGBUILD)
   uses Rust and GTK with libcamera. The Qt app here can serve as a
   reference for orientation, zoom thresholds and focus behavior.
5. Add the [main](../kernel/sm8750-oneplus13-camss-main.dts) and
   [telephoto](../kernel/sm8750-oneplus13-camss-tele.dts) cameras one
   at a time. Exercise C-PHY, focus range, repeated lens switching,
   suspend and capture on wake. Preserve existing Pixel support when
   changing shared drivers.

The [stock HAL and APS implementation](camera.md#stock-camera-stack)
is a separate porting project. It needs a different camera device tree,
vendor-facing kernel modules, a controlled Android runtime, camera tuning,
the CDSP and working GPU imports. A libcamera sensor patch alone cannot
supply the stock algorithms. Compare the two paths on a fixed test chart
before deciding whether the vendor-specific complexity is worthwhile.

## Other useful pieces

| Area | Source and next test |
| --- | --- |
| GNSS | [QMI LOC client](../adapter/gnss/) and [GeoClue setup](gnss.md). Verify the existing modem owner, restore engine lock after each run and avoid collecting coordinates in logs. |
| Haptics and NFC | [Haptics driver](../kernel/haptics/), [NCI transport](../kernel/controls/oneplus13-nfc.c) and [bench results](controls.md). Check power transitions and tag discovery independently. |
| Fingerprint | [Kernel interface](../kernel/fingerprint/), [userspace bridge](../adapter/userspace/fingerprint/) and [secure storage notes](fingerprint-plan.md). Never transplant enrollment or Gatekeeper state. |
| Audio and cellular | [Audio topology](../audio/), [call graphs](voice-calls.md) and [IMS notes](modem.md). Compare against the existing Omamobile modem service before enabling another client. |
| Suspend | [Power measurements](power.md), [Bluetooth](bluetooth.md) and [Wi-Fi](wireless.md). Keep the established idle policy for initial tests. Deep DDR sleep still showed modem failures. |

Keep any proposed upstream changes small and independently tested.
Retain upstream credits and review the [license scope](../../../LICENSE.md).
Use fresh hardware evidence for the target kernel. Host checks here do
not establish a working phone port.
