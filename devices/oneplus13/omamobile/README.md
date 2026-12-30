# OnePlus 13 camera patches for Omamobile

These changes target **two repositories**. Start with the fixed-focus
front camera. The kernel needs no proprietary camera table for that lens.
The optional ultrawide is the only sensor in the series that needs one.

| Repository and tested base | Changes to review |
| --- | --- |
| [omamobile/omamobile at 076dd8c](https://github.com/omamobile/omamobile/tree/076dd8cf4b34422b65f761f1c19601bff4c16c7d) | [libcamera 0.7.2-4.24 package patch](0001-libcamera-OnePlus-13-sensors.patch). Four sensor profiles and offline package tests. |
| [mrlund/linux-omamobile at dodge-v4-20261220](https://github.com/mrlund/linux-omamobile/tree/dodge-v4-20261220) | [Driver mailboxes](../scripts/export-omamobile-camera.py) and a separate [disabled front-camera board patch](0001-arm64-dts-qcom-dodge-front-camera.patch). |
| Offline board test | [Five enable flags](dodge-front-camera.dtso), [build script](check-front.sh) and [graph checks](check-front.py). No installation or flashing steps. |

**Development work for review.** Nothing here was booted on Omamobile.
The [porting notes](../docs/omamobile.md) cover the different boot layout,
the first handset tests and remaining upstream work. Do not copy the
original port's images or partition scripts. Keep Android on slot A.

## Apply the userspace change

Run these commands from the root of this source release, starting in a
new shell with Git configured for local commits. Keep the two checkouts
separate. Commands below write only to the ignored `out/` directory.

```sh
set -e
dev="$PWD/devices/oneplus13"
mkdir -p "$dev/out"
work=$(mktemp -d "$dev/out/omamobile.XXXXXXXX")
oma="$work/omamobile"
git init -q "$oma"
git -C "$oma" fetch --depth 1 https://github.com/omamobile/omamobile.git \
  076dd8cf4b34422b65f761f1c19601bff4c16c7d
git -C "$oma" switch -c dodge-libcamera FETCH_HEAD
git -C "$oma" am --whitespace=nowarn "$dev/omamobile/0001-libcamera-OnePlus-13-sensors.patch"
(cd "$oma" && tools/pr-check HEAD^ && tests/packages libcamera)
```

The package adds patch 0058 after the existing 57 patches. It includes the
four gain helpers, pixel pitches, control delays and simple IPA tuning
profiles. Only the three rear profiles request autofocus. The initial
color matrices are identity matrices. All Pixel profiles stay unchanged.

The host verification used libcamera 0.7.2 with Omamobile's Meson options
and GPU processing enabled. It built the library, simple IPA, GStreamer
plugin, Python bindings, `cam` and `qcam` and staged the profiles. It also
checked the actual helper registry, gain round trips, sensor properties
and profiles with [check-camera-sensors.sh](../scripts/check-camera-sensors.sh).
To repeat that last check after a native host build, pass the libcamera
source directory, its Meson build directory and the staged `usr` directory.
The host test does not establish image quality or validate an ARM package
installation.

## Apply the kernel series

Continue in the same shell. The exporter needs Python 3.11+, Git and the
pinned kernel objects. It does not modify the source clone. It prints the
path to four mailboxes and a reference tree ID. Read the patches before
applying them. The original CAMSS series has one extra blank line at EOF
that `--whitespace=fix` removes.

```sh
linux="$work/linux"
git clone --depth 1 --branch dodge-v4-20261220 \
  https://github.com/mrlund/linux-omamobile.git "$linux"
git -C "$linux" switch -c dodge-camera
mail=$(python3 -B "$dev/scripts/export-omamobile-camera.py" "$linux")
git -C "$linux" am --whitespace=fix "$mail/01-camss.patch" "$mail/02-front.patch"
```

| Mailbox | Commits | Contents |
| --- | ---: | --- |
| `01-camss.patch` | 47 | Original 38 upstream patches with attribution, then nine local changes for PHY, CSID, buffers and interconnect QoS. |
| `02-front.patch` | 1 | IMX615 with its pixel array, timing, gain and clock fixes. |
| `03-main-tele.patch` | 3 | AK7316 support on the fork's AK7375 driver, LYT808 main camera and LYT600 telephoto. |
| `04-ultrawide.patch` | 2 | DW9800K I/O supply and S5KJN5. Keep `CONFIG_VIDEO_S5KJN5` disabled without the [private header](../docs/camera.md#check-the-linux-drivers). |

For the **front camera only**, make a separate worktree at this point.
Leave the original kernel checkout on `dodge-camera`. The board test needs
the [kernel build tools](../docs/camera.md#check-the-linux-drivers),
`dtc`, `fdtoverlay`, `dtschema` and Python `libfdt`. The schema generation
can take several minutes.

```sh
front="$work/front"
git -C "$linux" worktree add -b dodge-front "$front" HEAD
git -C "$front" am "$dev/omamobile/0001-arm64-dts-qcom-dodge-front-camera.patch"
"$dev/omamobile/check-front.sh" "$front"
```

The board patch adds the front graph with the regulator group, I²C bus,
sensor, PHY and ISP disabled. The overlay is applied **to a file on the
host**. The check requires exactly five status changes and validates
sensor and PHY supplies, MCLK4, reset, I²C address, SMMU stream ID, lanes
and reciprocal endpoints. The reference fork and the patched tree had
the same 17 `W=1` device-tree warnings. The disabled and enabled DTBs both
passed `dt-validate` against the available schemas. The fork lacks a
dedicated `sony,imx615` binding, so graph checks supplement those schemas.

For **all drivers**, return to the original checkout. Keep the board
patch off this branch for the tree comparison.

```sh
git -C "$linux" am --whitespace=fix "$mail/03-main-tele.patch" "$mail/04-ultrawide.patch"
test "$(git -C "$linux" rev-parse 'HEAD^{tree}')" = "$(cat "$mail/tree.txt")"
git -C "$linux" diff --check 367831f0d5484589f566b72df38df33667001bb0 HEAD
(cd "$oma" && tools/pr-check -C "$linux" 367831f0d5484589f566b72df38df33667001bb0)
```

The 53 commits reproduce the same 41 changed files as
[check-camss.sh --omamobile](../scripts/check-camss.sh). The expected final
Git tree is `b9e88a292f8c4ef79077bfe3abb1014bd34061d6`. The sensor commits
combine the bring-up patches per driver so maintainers can review the
current behavior of each lens. Original diffs, sources and test history
are in [the camera directory](../kernel/camera/).

## Check the full kernel without vendor inputs

From the same shell, after all four driver mailboxes, use a separate
build directory. These commands build an ARM64 kernel, DTB and modules.
They do not make a bootable phone image. The board patch remains on its
own branch.

```sh
(
  export ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
  obj="$work/obj"
  mkdir -p "$obj"
  cd "$linux"
  make O="$obj" defconfig
  scripts/kconfig/merge_config.sh -m -O "$obj" "$obj/.config" \
    arch/arm64/configs/sm8750.config "$dev/kernel/camss.config"
  scripts/config --file "$obj/.config" --disable VIDEO_S5KJN5
  make O="$obj" olddefconfig
  make O="$obj" -j6 W=1 Image modules qcom/sm8750-oneplus-dodge.dtb
)
```

The test build linked `Image` and 1,686 modules, including CAMSS, the
CSI-2 PHY, IMX615, LYT808, LYT600, AK7375 and DW9719. The full fork emits
warnings outside the camera changes. The S5KJN5 driver was also compiled
separately using a locally generated header with the
[object check](../docs/camera.md#check-the-linux-drivers). No generated
tables, objects, kernels or modules are distributed.

## Review before proposing changes

- Both the package and kernel changes passed Omamobile's `tools/pr-check`.
  The package also passed `tests/packages libcamera`. Linux
  `dt_binding_check` passed for the three affected schemas (SM8750 and
  Kaanapali CAMSS, X1E80100 CSI-2 PHY).
- Linux `scripts/checkpatch.pl --strict` still reports missing human
  sign-offs on the 15 local driver commits and the board commit. The
  review mailboxes use a generic project identity for local work. A human
  author must review provenance and licensing, prepare final attribution
  and supply only sign-offs they can personally certify. Retain upstream
  attribution and assistance credits.
- Review the style warnings and add the missing sensor and actuator
  bindings. Check existing Pixel behavior, especially shared drivers.
  Keep the ultrawide changes separate until the register-table dependency
  is resolved for the target.
- A maintainer with a matching handset should verify the power and clock
  assumptions, boot a gated test build with a recovery plan, measure real
  frames and run Omamobile's phone smoke test. Follow the
  [contribution guide](https://github.com/omamobile/omamobile/blob/main/CONTRIBUTING.md)
  for current targets and checks.

The [OnePlus stock processing stack](../docs/camera.md#stock-camera-stack)
is separate. These patches do not install CamX, APS, the Qt application,
firmware, calibration or proprietary camera algorithms.
