# Review and publication

The public repository is `Cube-Oakley/omarchy-mobile`, which began as
`Cube-Oakley/omarchy-oneplus7pro` and was renamed when the Pixel 7 Pro work
joined it. All devices use the same public history.

The published line starts from the September 18 review snapshot: a clean source
tree with no parent commits from the private bring-up history. It is carried by
the local `public` branch, which is GitHub `main`; the original review branch was
merged into `main` and deleted. This keeps old versions of removed files and
identifiers from accompanying a later public push.

The original development history is preserved privately in the development
checkout and an ignored recovery bundle under `out/private/`. It is not the
publication branch. Do not publish all branches/tags or mirror that repository.

Reviewed distribution content includes source, experiment notes, theme assets
and six real screenshots. The personal file-backup helper is excluded. Handset
serials are local configuration; personal Wi-Fi names, LAN addresses and host
paths have been removed. Screenshot review hides Wi-Fi identity and notification
contents before capture, and avoids browser sessions or personal files.

`out/`, `.work/`, firmware extracts, SSH material and device backups stay local,
in each device directory. For the Pixel 7 Pro that also covers the factory images
(`parachute/`), the mainline tree (`mainline/linux/`), the Android property dump
(`docs/getprop.txt`) and the ramdisk tools built from their `.c` sources.
Keep upstream source attribution. The audio notes distinguish electrical tests
from user-confirmed sound and list the remaining protection/persistence checks.

## Updating the public branch

Prepare changes in a clean checkout of the current public branch. A private
working tree may contain entire phone images, account configuration or
device logs. Copy in only the source, documentation and tests needed for
the change. The two trees can differ. Never merge private development
history, mirror a repository or force-push a publication branch.

1. Check the public branch's base commit against GitHub. Use a separate
   directory for builds, extracted files, diagnostics and test output.
2. Inspect the staged file list and diff. Review binary provenance, patch
   headers, commit metadata, example data and documentation by hand. Run
   the secret scanner on both the staged changes and the outgoing commits.
3. Build and test a clean export of the proposed tree. Verify that all
   referenced shared code, license notices and local links are included.
   Update the relevant entries in `plans/assets/data/` when support changes.
4. Check the commit author and committer, the remote URL and the exact
   list of outgoing commits. Push only the reviewed branch to GitHub
   `main` as a fast-forward. For a local branch named `public` and a
   remote named `github`, the explicit command is
   `git push --no-follow-tags github refs/heads/public:refs/heads/main`.
5. Compare the remote commit and tree IDs with the reviewed commit. Check
   the public README and the device page after GitHub Pages rebuilds.

## Publication log

- September 18: the reviewed snapshot became GitHub `main`.
- September 23: `public` synced to development `main` (Settings kit, audio and
  microphones, Bluetooth, camera, IPA, CPU scaling, 90 Hz, switcher smoothness)
  after the checks above found nothing private.
- September 23, later: synced again (Omarchy Camera's burst merge and photo
  renderer, libcamera-guacamole 0.7.2-7, the camera theme) after the same
  checks; the only address added is the USB link's 172.16.42.1.
- September 23, night: synced the brightness, vibration, flashlight and alert
  slider controls after the same checks; the only address added is the
  upstream author's, already public in the 7T Pro patches.
- September 24: synced kernel #192 (crash handling) after the same checks,
  which found nothing to remove.
- September 24, later: synced the sensor work (kernel #193, the SLPI
  modules, hexagonrpcd patches, the SEE client and checks) after the same
  checks, which found nothing to remove. No firmware, registry or persist
  data is included; those stay in `out/` and `.work/`.
- September 24, afternoon: synced the sensors' boot start, iio-sensor-proxy
  integration, automatic brightness and the rotate button after the same
  checks, which found nothing to remove.
- September 24, later: synced the proximity fix (a registry patch without
  per-device values) after the same checks, which found nothing to remove.
- September 24, evening: synced kernel #194 (the brightness flicker fix)
  and fading automatic brightness after the same checks, which found
  nothing to remove.
- September 24, night: synced the always-on display, the shell watchdog and
  the switcher and slider fixes after the same checks, which found nothing
  to remove.
- September 24, late: synced the telephoto camera, Omarchy Camera's lens
  switch and the steadier autofocus (libcamera-guacamole 0.7.2-10) after the
  same checks; the only address added is the upstream S5K3M5 driver author's,
  already public in linux-next. No camera frames or photos are included.
- September 25, evening: the repository was renamed from `omarchy-oneplus7pro`
  to `omarchy-mobile`, and `public` synced to development `main`: the device
  workspace layout, the imported Pixel 7 Pro bring-up and the multi-device plan
  pages, after the checks above. The only addresses added are the Pixel USB
  link's 10.77.7.1/10.77.7.2 and its locally administered gadget MACs; the only
  email is the maintainer line of the upstream GS101 ACPM binding, already
  public in mainline. Neither handset's serial and no home path is included.
  The old Pages paths redirect from the user site.

- September 25, later: publishing Pixel v19 CRT screen off/on, the PMIC power-key
  driver, and the in-progress persistent installation. UFS read hashes and an
  ext4 write/remount/readback check pass; root copying is still in progress and
  full suspend is explicitly unfinished. Source/privacy checks found no device
  identifiers, host paths or credentials. Only the documented Pixel USB link
  addresses are added. No firmware, boot images, root archives or raw logs are
  included.

- September 26: publishing the Pixel sparse-root installer, guarded boot_a
  installer, recovery-ADB result and first desktop from internal storage.
  Autonomous boot validation is still in progress at this checkpoint. Reviewed
  source contains no handset identifiers, home paths or credentials; only the
  documented USB link addresses remain. Root archives, font caches, images,
  screenshots and raw device logs stay local.

- September 26, follow-up: boot_a write and direct SHA256 readback passed.
  Published the subsequent restart stop honestly: console visible, USB absent,
  autonomous boot and cross-boot persistence still pending diagnosis. No new
  private data or binary artifacts are included.

- September 26, tracing checkpoint: full boot_a fetch matches G after reset;
  traced RAM boot succeeds and saved files persist. Published the guarded
  header-only tracing helper and this evidence. Traced normal boot still lacks
  USB, so autonomous boot remains unresolved. Device photos and logs stay local.

- September 26, command-line candidate: the new normal-boot photo has no tracing
  output. Published the candidate that embeds persistent-boot parameters before
  early parsing, explicitly marked not hardware-validated. No photo or image
  artifact is included.

- September 26, stopping checkpoint: H passes RAM validation and full boot_a
  write/readback. Its normal reboot is explicitly untested. The user sees the
  persistent-root terminal; cold Quickshell transparency remains unresolved.
  Published installer completion guard and forced-command-line tracing guard.
  No handset identifiers, home paths, credentials, photos or device artifacts
  are included.

- September 30: `public` synced to development `main` after four days of
  private-only work: the OnePlus cellular, SMS, VoLTE and phone apps, and the
  Pixel's native boot, smoothness, Wi-Fi, Bluetooth, AoC audio and sensors,
  modem, LTE data, texts and calls, guarded suspend and step charging, plus
  the updated plan pages. The checks above found only the documented Pixel USB
  link addresses and gadget MACs, example and test addresses, fictional
  555-01xx numbers and public carrier codes. The author address in the AoC and
  cpif patch headers was replaced with a no-reply one. No firmware, NV or
  partition backups, boot images, logs or handset identifiers are included.

- September 30, later: synced the Pixel's light and proximity fix (the USF
  DisplayInfo protocol, documented without the panel's serial) and the charge
  to 100 %, after the same checks, which found nothing to remove.

- September 30, evening: synced the Pixel GPS bring-up (the BCM4776 bridge
  driver, the Bionic runtime shim and the HAL-pipe client), the camera power
  and I2C modules with the first sensor ID, the deep-sleep stages 0-3 (CPU
  hotplug, MCT restart, the audit, the SYS_SLEEP sequence generated from
  Google's GPL flexpmu tables) and the PMIC opmode module, after the same
  checks. No vendor binaries, firmware, camera tables, logs or position data
  are included; the only address added is 127.0.0.1.

- September 30, night: synced the Pixel's real SYS_SLEEP work (storage, buses
  and the modem back after sleep: UFS VCC switching, the S2MPU and SMU
  restore, the USI and pin power-down restore, the display-domain test), the
  coulomb counter and charger-off current measurement, the display hook, and
  the camera capture path: the first raw frames from the ultrawide (with
  autofocus) and the front camera, plus the CSIS wiring and C-PHY status of
  the main and tele cameras. The checks above found nothing to remove. No
  camera tables, camera frames, vendor binaries or logs are included.

- October 1, night: synced the Pixel's camera stack (the V4L2 driver
  `pixel-camera`, the libcamera patches and build notes, the camera app's
  Pixel lens labels, camera domains powered on demand and the camera boot
  start), the touch controller's sleep at screen-off, the ODPM interval fix,
  the PMIC opmode test rails, the Waydroid plan and the updated plan pages,
  after the checks above. No camera tables, sensor firmware, camera frames,
  photos, vendor binaries or logs are included.

- October 1, later that night: synced the Pixel's libcamera tuning files
  (autofocus, colour matrices), the camera plan's status and the note on the
  USB sleep test, after the same checks, which found nothing to remove.


- October 1, afternoon: synced the Pixel's daily SYS_SLEEP:
  - kernel v26 with the GPU's S2MPU restore, pixel-sleep's MISC and CPUCL0
    S2MPU restore, and the touch SPI setup after sleep;
  - the suspend adapter's Wi-Fi- and Bluetooth-off-while-dark policy and its
    shorter wakes, with the shell's shorter background check;
  - the two unplugged standby measurements;
  - the main camera's full-resolution mode and 256 MB CMA;
  - the power and Bluetooth LE plan and roadmap sections.

  Run after the checks above: the only addresses added are the USB gadget's
  locally administered 02:70:07 addresses, and the only email address is an
  upstream maintainer's in the kernel patch. No camera tables, firmware,
  logs or vendor binaries are included.

- October 8: at the user's request, new screenshots only. The README's
  shared-shell section now shows eight captures from the Pixel 7 Pro
  (`devices/pixel7pro/docs/images/`: lock screen, home screen, app switcher,
  quick settings, Wisp, keyboard, Android apps and themes), and its status line
  and Pixel row are current. Only `README.md`, the eight images and this entry
  were synced; the development work since October 1 is not. Before capture the
  shade's screenshot privacy hid the network name and notification contents;
  the home screen used a stand-in layout (the user's own has a personal
  widget), and the Wisp chat was a demo. Each image was checked at full size:
  no phone number, name, account, network name, location or address. The
  images were resized and stripped of metadata.

- October 8, night: with the user's go-ahead ("you can push updates to this
  project to github"), `public` synced to development `main` after a week
  of private-only work: the Pixel's kernels v27-v43 (display, Wi-Fi idle
  power, fingerprint, brownout protection, the memory-corruption and fence
  fixes), the desktop as its own user, Hyprland's patches, Qt WebEngine's,
  Waydroid's Android apps as windows, Omarchy Link, video recording and
  decoding, MMS, the fingerprint lock, the keyboard's voice typing, the home
  screen and widgets, charging and time sync, the flight recorder and soak
  tools, louder speakers, and Wisp, the on-device assistant. Before the
  sync, the plan pages and browser notes stopped naming the user's own
  server, a sleep test's paired Bluetooth address became 00:11:22:33:44:55,
  and the soak test's lock PIN moved to a file on the phone. Checks: the
  only addresses are the documented USB link and gadget ones, NetworkManager's
  hotspot range, loopback and public resolvers; the long digit runs are
  hashes and fictional test values (a 555 number in an SMS test); the
  handset's serials, network and Bluetooth addresses, paired devices,
  network and VPN names, VPN server and account, and SIM numbers, checked
  on the phone without printing them, appear nowhere. No firmware, logs,
  photos, VPN profile or modem backups are included.

- October 12: `public` synced to development `main`: the Pixel's work since
  October 8 (kernels v44-v46 with the APM watchdog fix, Wi-Fi reset ordering,
  modem restart and sleep policy, on-time alarms and the RTC's flat-battery
  recovery, the battery and reboot soak tests) and the OnePlus 13 native port:
  Astra's persistent boot, desktop, touch, sensors, Wi-Fi and Bluetooth, plus
  panel brightness and sleep, vibration and audio (a new AW88461 amp driver,
  the AudioReach topology and UCM profile). Checks: the only addresses are
  loopback, the OnePlus 13 USB link's 10.77.13.1/10.77.13.2 and its locally
  administered 02:70:13 gadget address, and a public resolver; the only emails
  are the upstream Awinic driver authors' in the amp driver header. Both
  handsets' serials, the OnePlus 13's SoC and panel serials, network and
  Bluetooth addresses and Wi-Fi network names, checked without printing them,
  appear nowhere. One home path in the handoff notes was removed. No firmware,
  boot images, stock captures, photos or logs are included; they stay in `out/`.

## OnePlus 13 developer source

Publish the reviewed source tree on the public history only. The
OnePlus 13 camera implementation spans the device directory and the
shared Qt camera module. Its libcamera and Android build inputs also
use source from earlier ports. Keep the originals of private notes,
the development history, and all generated files under `out/` local.

Check the candidate tree and commit identity, including the QML fixtures,
camera job metadata, radio test data, accounts and network examples.
Generate the seven Qt shader bundles from their corresponding sources
and compare their bytes. Never include stock partitions, vendor libraries,
proprietary register tables, SDK archives, modem data, device-specific
calibration, credentials, keys, captures, recordings or raw test logs.
Check [camera build inputs](../devices/oneplus13/docs/camera.md#inputs-that-stay-local)
for material that must stay on the developer's machine.
