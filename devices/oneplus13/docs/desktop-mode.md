# Desktop mode: dock, monitor, keyboard and mouse (plan, October 15)

The owner's goal: plug the OnePlus 13 into a USB-C dock (or a monitor and a
hub) and get a full Omarchy desktop on the big screen, with the usual
programs and keybindings. Stage 1 is built and RAM-tested (below); the rest is a plan. The
Pixel 7 Pro cannot do this (its USB-C carries no video), so desktop mode is
a OnePlus 13 feature.

## What the hardware path needs

```
USB-C connector
  ├─ D+/D-  ──────────────── USB 2 PHY ──┐
  ├─ SS lanes ── QMP USB3/DP combo PHY ──┼─ DWC3 (host or device by role)
  │                (phy@88e8000)         └─ DisplayPort controller
  │                                          (mdss_dp0 @ af54000, DPU)
  └─ SBU (DP AUX) ── WCD939x USB-SS switch (I2C 0x0e on qupv3_se3, a8c000)
Type-C policy (orientation, roles, DP alt mode, HPD): the ADSP's battery
manager, through pmic-glink (UCSI + altmode clients)
```

Stock does the same: `qcom,ucsi-glink`, `qcom,altmode-glink`,
`qcom,dp-display` with `qcom,altmode-dev`, and the WCD939x's USB-SS block
(`qcom,wcd939x-i2c` at 0x0e) as the SBU and orientation switch. Mainline has
every piece for SM8750, wired on the MTP board (`sm8750-mtp.dts`): the combo
PHY with DP tables, `qcom,sm8750-dp`, pmic-glink with UCSI and altmode, and
`qcom,wcd9390-usbss` for SBU switching (used on SM8650 boards). Our kernel
configuration already builds them all (`CONFIG_DRM_MSM_DP`,
`CONFIG_TYPEC_UCSI`, `CONFIG_UCSI_PMIC_GLINK`, `CONFIG_PHY_QCOM_QMP_COMBO`,
`CONFIG_TYPEC_MUX_WCD939X_USBSS`).

## Where we are

- USB runs on the USB 2 PHY only, as a device (USB networking for
  development). The DWC3 node already has `usb-role-switch`.
- The pmic-glink node exists for the battery manager
  (`oneplus,cph2655-pmic-glink`) but has no USB-C connector graph.
- The combo PHY and the DisplayPort controller are disabled.
- The display stack is mainline (DPU), which DisplayPort shares.

## Stage 1 (October 15): the port's parts, RAM-booted

- **UCSI works on this firmware.** Even on image 86, loading `ucsi_glink`
  makes Type-C port 0: data role device, power role sink, PD 3.0, the
  laptop as partner.
- `scripts/usbc-dtb.py` gives an image's own embedded tree the drafted
  changes (the trees have no symbol table, so no overlay): the connector
  under pmic-glink with its three ports, I2C3 with the WCD9395 USB-SS switch
  at 0x0e, the combo PHY (L2D, L3G), DisplayPort 0 with its link rates, and
  the controller dual-role. Stage 1 keeps the controller's USB 2 PHY setup,
  so the development link does not depend on the new parts; USB 3 is
  stage 2.
- `scripts/start-ram-desktop.sh` loads `typec`, `aux-bridge`,
  `aux-hpd-bridge`, `phy-qcom-qmp-combo`, `pmic_glink_altmode`, `ucsi_glink`
  and `wcd939x-usbss` before the panel when the tree has the connector:
  DisplayPort joins the display, which waits for its chain.
- Test image `out/native-test91-usbc` (image 86's tree and modules plus
  that DTB; RAM boot, `54ef7a54...`): the desktop came up with a DisplayPort
  connector (`card2-DP-1`, disconnected) beside the panel; USB networking
  stayed up with the role switch at `device`; the altmode client, UCSI, the
  WCD9395 switch and both bridges bound, nothing USB-C related left
  deferred; charging unchanged. Not tested without hardware: host role (a
  USB-C hub or OTG adapter), a monitor over DP alt mode, orientation.

## Steps

1. **Device tree (one image):** drafted as `kernel/sm8750-oneplus13-usbc.dts`
   (not in any image; supplies confirmed against the stock DT, the same as
   the MTP's):
   - a `usb-c-connector` under pmic-glink with three ports: HS to the
     DWC3, SS to the combo PHY, SBU to the WCD939x USB-SS;
   - the USB-SS node on `qupv3_se3` I2C (`mode-switch`,
     `orientation-switch`; check that the I2C bus does not clash with audio's
     use of the WCD939x);
   - the combo PHY enabled with its supplies from the stock DT;
   - the DWC3 with both PHYs and `maximum-speed = "super-speed"`;
   - `mdss_dp0` enabled with its link to the PHY.
2. **Modules at boot:** `typec`, `ucsi_glink`, `pmic_glink_altmode`,
   `wcd939x-usbss`, `phy-qcom-qmp-combo`. Check that the ADSP firmware
   publishes the UCSI and altmode services (it does on stock).
3. **Roles:** device role towards a computer (keeps USB networking for
   development), host role for docks and hubs, chosen by the cable through
   UCSI. Charging through the dock (USB PD) stays with the battery manager.
4. **First tests (need the owner and a dock):** USB 3 mass storage and a
   keyboard through a hub, then a monitor over DP alt mode (orientation both
   ways, hot-plug), then a dock with power pass-through.
5. **Session:** when an external monitor appears, Hyprland gets a second
   output. The full desktop wants the real Omarchy package set and its
   keybindings on that output. Our phone image is minimal Arch with the
   mobile shell. [Omamobile](omamobile.md) runs Omarchy on the phone and is a
   useful reference for the desktop session.
   Open choices:
   - the phone screen while docked: off, a trackpad, or the mobile shell;
   - switching Hyprland's layout and keybindings per output;
   - waybar/the Omarchy shell on the big screen only.

## Session plan (October 23)

The owner's worry: Omarchy on the desktop updates fast, and a desktop
session of our own would always lag behind it. So the plan is not to build
one, and to run upstream Omarchy itself when docked:

- **Omarchy ships aarch64 builds.** `pkgs.omarchy.org/stable/aarch64` held
  `omarchy` 4.0.6, `hyprland` 0.56.2 and 178 packages in all on October 23.
  Updates then come through `omarchy update`, as on the laptop; staying in
  sync means installing their releases, not porting their changes.
- **Omarchy 4's shell is Quickshell** (`~/.local/share/omarchy/shell`), the
  same toolkit as our mobile shell.
- **One compositor.** The panel and DisplayPort hang off the same display
  controller, so a second session cannot take the monitor: it is one
  Hyprland with two outputs. Docked, Omarchy's shell and keybindings run
  on the monitor. Our mobile shell stays on the panel, or the panel goes
  dark or becomes a trackpad.
- **Our layer stays thin:** a dock hook that switches between the two
  profiles; the few patches we need, applied by a pacman hook (Derek
  Ross's project carries 13 Omarchy patches this way); and a smoke test
  after each Omarchy update (start the desktop profile, check
  `hyprctl configerrors` and the shell) before the next dock.
- **What will cost upkeep:** our Hyprland carries five touch patches, and
  they must follow the version Omarchy ships. Upstreaming them, or
  building Omarchy's PKGBUILD with them into a repo of ours, keeps that
  small. Our own builds (QtWebEngine 6.11.2 in /opt, Mesa, libcamera)
  must not clash with Omarchy's dependencies (Qt 6.12 on the mirror). And
  today we install with `install.sh` copies, not packages: packaging
  comes first, so pacman can resolve everything.
- **Order:** dock hardware (host role, DP alt mode, then USB 3); our
  overlay as packages; the `omarchy` package beside the mobile shell; then
  the dock switch. See the [Omamobile porting notes](omamobile.md)
  for hardware differences to check before sharing a package.

## Known obstacles

- ~~GPU lockups with several GL clients~~: not a GPU fault (October 15;
  `docs/hardware-support.md`). Eight paced GL clients beside the desktop run
  clean (`scripts/thermal/gpu-clients.sh`); a desktop session is fine. msm
  still ends any single A830 submit after about a second, which normal
  programs never reach.
- Power: DP and USB 3 keep CX and the PHY rails up; the dock usually
  charges the phone, so this matters less.
