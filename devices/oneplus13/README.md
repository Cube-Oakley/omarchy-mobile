# OnePlus 13 (dodge)

[Camera pipeline](docs/camera.md) · [Omamobile patches](omamobile/README.md) ·
[Hardware test results](docs/hardware-support.md) · [Source licenses](../../LICENSE.md)

This is the source from an experimental Arch Linux ARM phone build. It ran
Hyprland and Quickshell on the Adreno 830, made two-way calls and took photos
with all four cameras. The camera work includes a Linux CAMSS/libcamera
implementation and a second implementation that runs the OnePlus camera
and image processing stack under Linux.

**Target tested in October 2026** — North American CPH2655, Snapdragon 8
Elite (SM8750, `sun`), OxygenOS `CPH2655_16.0.10.501(EX01)`, Android 16.
The native Linux work started at 7.3-rc2. The test phone returned to
OxygenOS on October 25. Dated descriptions of installed software refer to
the experiment being discussed.

> **Source for developers.** There is no complete installer or flashable
> image. This port used Linux in `boot_a` with an ext4 root on `userdata`.
> The boot and recovery scripts can overwrite Android and erase data.
> Omamobile reserves slot A for Android. Do not run these boot, partition,
> installation or recovery scripts on an Omamobile handset. Device trees,
> partition geometry and reserved memory also require firmware-specific
> review. See the [recovery log](docs/recovery.md) for historical context.

## Start on a computer

From the repository root, run the Python tests with Python 3.11 or newer.
They use temporary files and mock hardware.

```sh
python3 -B -m unittest discover -s devices/oneplus13/tests
python3 -B devices/oneplus13/scripts/audio/test-voice-bundle.py
```

For the Qt camera module, use the [host build and smoke test](docs/camera.md#build-on-a-computer).
The [kernel object check](docs/camera.md#check-the-linux-drivers) can run
independently. Neither needs a phone. Neither installs system packages.

## What ran on the handset

| Area | Observed behavior and limits |
| --- | --- |
| [Display](docs/display-mainline.md) and [session](docs/user-session.md) | Touch, rotation, a 120 Hz desktop and accelerated rendering worked. The later desktop ran under an unprivileged account. Privileged hardware helpers remain part of the design. |
| [Cameras](docs/camera.md) and [video](docs/video.md) | Four lenses, tap focus, flash, recording and stock multi-frame processing. The 120× path is digital and AI-assisted. Full parity with the Android app is unverified. |
| [Telephony](docs/modem.md), [voice](docs/voice-calls.md) and [audio](docs/audio.md) | A physical SIM registered, mobile data and SMS worked, and calls carried audio both ways. Further work includes carrier coverage, call quality, second SIM and eSIM. |
| [Wireless](docs/wireless.md) and [Bluetooth](docs/bluetooth.md) | Wi-Fi, hotspot, retained Bluetooth links and media controls were exercised. Firmware and resume failures were observed. |
| [Sensors](docs/hardware-support.md), [GNSS](docs/gnss.md) and [controls](docs/controls.md) | Motion and light readings, location fixes, haptics and IR transmission worked in specific tests. NFC reached controller initialization and discovery. Tag interoperability needs work. |
| [Fingerprint](docs/fingerprint-plan.md) | The Goodix service enrolled and matched through the secure environment. Further testing is needed for PIN recovery, lockout and suspend. |
| [Power](docs/power.md) and [RTC](docs/rtc.md) | Regular screen-off suspend and wake worked with a conservative memory power setting. Experimental deeper DDR sleep caused resets and modem crashes. Keep it disabled while bringing up other subsystems. |
| [Waydroid](docs/waydroid.md) and [webcam bridge](adapter/webcam/README.md) | Android and browser camera clients use adapters to share the Linux services. Application compatibility varies. |

[Hardware support](docs/hardware-support.md) lists the tests behind each
claim. The [development log](docs/status.md) describes earlier boot images.
The October 19 camera and October 23 power entries cover later changes.

## Reusing the source

- [`kernel/`](kernel/) contains configurations, patch series, modules and
  board descriptions. The [early boot notes](kernel/README.md) identify
  the Linux commit and the constraints on stock memory reservations.
- [`adapter/`](adapter/) contains board-specific programs and package
  recipes. [`audio/`](audio/) holds audio topology and related definitions.
  [`session/`](session/) and [`scripts/`](scripts/) connect those pieces.
  The shared shell and camera engine live in [`overlay/mobile/`](../../overlay/mobile/).
- [Omamobile patches](omamobile/README.md) cover the libcamera package,
  kernel drivers and a disabled front camera. The [porting notes](docs/omamobile.md)
  explain what still needs hardware testing on `dodge`.

## Local inputs and privacy

Stock binaries, firmware, calibration, credentials, build trees, original
captures and backups are intentionally absent. Only use matching inputs
from a device you control. Keep them in the ignored `devices/oneplus13/out/`
directory. Never transfer calibration, secure storage or modem state from
another handset. The stock capture helper can copy the entire camera roll
and diagnostic data. Review any collection script before using it.

Boot helpers use `PHONE_SERIAL` or `out/device.serial`. The USB link
configuration lives in `out/native-probe17/arch-session/session.json`
alongside a local SSH helper. The host can override its NetworkManager
UUID and interface with `OP13_NM_PROFILE` and `OP13_HOST_IFACE`.
The session account defaults to `mobile` and can be selected with
`OP13_USER`. Wi-Fi test helpers that require a saved connection take
`HOME_CON`. No network profile or account credentials ship with this port.

## Hardware references

- [OnePlus 13 SM8750 manifest](https://github.com/OnePlusOSS/kernel_manifest/blob/oneplus/sm8750/oneplus_13_b.xml)
  for the Android 16 kernel, modules and device trees.
- [Early OnePlus 13 Linux board work](https://github.com/sm8750-mainline/linux/tree/1f2047e8663eda76c8b172fd3e040e3b3fa17950)
  for framebuffer and platform support.
- [Additional SM8750 bring-up](https://github.com/skb8/linux-sm8750/tree/oneplus-13-sm8750-bringup-v2)
  on the PJZ110 variant. Confirm every board-specific assumption on CPH2655.
- [LineageOS device metadata](https://github.com/LineageOS/lineage_wiki/blob/main/_data/devices/dodge.yml)
  for model identification.
