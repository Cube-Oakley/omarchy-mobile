# OnePlus 13 source release

Copyright © 2026 Omarchy Mobile contributors

This grant covers the project's original work for the OnePlus 13 port,
including its contributions to shared components in this repository.

| Original work | License |
| --- | --- |
| Userspace programs, apps, shared camera and shell changes, build tools, tests and documentation | [MIT](LICENSES/MIT.txt) |
| Linux kernel changes, drivers, modules and device trees, including kernel patches under `devices/oneplus13/kernel/` | [GPL-2.0-only](LICENSES/GPL-2.0-only.txt) |

A file's explicit license or SPDX identifier takes precedence. Documentation
and standalone build tools in the kernel directory follow the userspace
grant. Changes derived from another project remain subject to the upstream
file's license, including dual-licensed device trees and changes to libcamera,
BlueZ, Mesa, Android and other dependencies.

Keep existing copyright and license notices with the code. Examples include
[quirc](overlay/mobile/camera/src/quirc/LICENSE), the
[omalauncher-derived OWL code](overlay/mobile/owl/LICENSE-omalauncher),
and the notices in imported patches and headers. See the
[libcamera package](devices/oneplus13/adapter/camera/libcamera/PKGBUILD)
for that upstream project's licensing.

This grant does not change the terms for unrelated ports, pre-existing work
by other authors, or external packages. No rights to the proprietary camera
HAL, APS or other vendor libraries, firmware, model weights, tuning data,
or device-specific calibration are granted here. Supply those separately
under their own terms when targeting the stock stack.
