# OnePlus 13 development log through October 18, 2026

For later work see the [device overview](../README.md), [camera guide](camera.md)
and [power notes](power.md). Installed images and machine state in this log
describe the test handset at the time of each experiment.

## Latest checkpoint

### October 18 morning: camera switches 1.5 s, image test108

- **`out/native-test108-qrtr` is in `boot_a`** (marked successful): the
  CDSP image (#164) with `kernel/qrtr-expedited-port-remove.patch` in the
  initramfs's `qrtr.ko`. Closing a QRTR socket waited a full RCU grace
  period, and the camera provider's QMI clients close a dozen per camera
  open and close: about a second each. Now 0.1-0.3 s. Everything came up
  (modem and data, Wi-Fi, sensors, audio, CDSP, stock processing at 57 s).
- **Camera switches** (front/back, Photo/Night): the new camera's picture
  at about 0.75 s, stock processing ready at about 1.1 s in the installed
  app, against 3.3-3.9 s
  ([camera algorithms](camera-algorithms.md)). Installed: bridge,
  collector, `aps-photo-lab.sh`, app plugin.
- **50 MP photos** (Photo at 1x on the back camera, the "50 MP" chip): the
  collector reads the main sensor out at full resolution (stock's feature
  73 plan), APS makes its 12 MP photo, and the app adds the readout's fine
  detail to it at 8192x6144 (saved about 4 s after the shutter; 12 MP in
  dim light). Installed.

### October 16 overnight: the camera on stock's stack, video formats

- **`out/native-test107-pmdebug` is in `boot_a`** (October 16, 07:10,
  marked successful): image 88 (`out/native-test105-stockcam`, the stock
  camera stack, installed after the owner's supervised sleep test) with
  `kernel/sleep-debug.config`, so wakes are named (`pm_wakeup_irq`: the RTC
  alarm reads `pm8xxx_rtc_alarm`). Same release (probe21), modules
  unchanged; RAM-tested first (desktop, camera, sensors, Wi-Fi, 5G, a
  function-soak round, sleeps). The tree's experimental rpmhpd MXC floor
  (test106, `kernel/power/experimental/0002`) is not in it.
- **Photos after sleep:** the IPE failures "after sleep" were the IPE
  under-volted with the display off (MMCX at LOW_SVS; the display's vote had
  hidden it), not sleep. The camera and EVA clock controllers now vote
  MMCX/MXC per clock rate from stock's tables (`kernel/power/0010`,
  `kernel/camera-stock/eva/0003`, modules installed): LOW_SVS in preview, up
  to NOM for captures. 8 of 8 photos clean after sleep with the display off.
- **Video:** 1080p30, 1080p60, 4K30 and 4K60 H.264 with stabilisation (on by
  default), every size to the Iris encoder without a copy; measured 29.6,
  60.0, 27.9 (dark room) and 60.0 fps at 19, 40, 75 and 101 Mbit/s; HEVC
  as an option (about 60% of the size; 4K60 at 63 Mbit/s).
- **Slow motion on October 16** (later [restored at full rate](camera.md#what-changed-after-the-first-video-failures)) — the HAL's 240 fps mode streams on the
  main lens, but CamX serves 30 to 40 of the sensor's 60 batches a second
  (light processing on), and those sessions twice hung the GPU's GMU
  (Hyprland aborted; the watchdog restarted it). CamX's cap on requests in
  flight is the limit: at 24 one session got all 60, but above 16 the HAL
  crashes. A stock logcat of a slow-motion recording should show what
  differs ([camera-stock README](../kernel/camera-stock/README.md), Step 17).
- **The camera service restarts itself** when its HAL dies (CamX's health
  monitor aborts it on a stalled pipeline): cameras back 17 s later.
- **Soak:** 20 full-size photos a minute apart through the HAL, 15 of them
  with the display off (the case that failed before the voltage votes):
  all saved, no IPE failures, SMMU faults or GPU timeouts, the camera rails
  off between them.
- **Three lenses at once:** the logical back camera fills a stream from each
  of main, ultrawide and tele in the same requests, 30 fps each
  (`cam-client lenses`): pictures from every lens together are possible.
- **Remote app** for the infrared transmitter: Samsung, LG/Vizio, Sony and
  Philips TV codes; the transmitter takes all four kinds of frame.

- **Idle desktop, fewer wake-ups:** the Link daemon re-read the texts twice
  a second for good (SQLite, run as root, chowns its log on every open and
  the watch took that for a change: c01a10f), and every open app ran `cat`
  six times a second for the back gesture (now a file watch: f44cd75).
  Processes started on the idle desktop: 69 to 48 in 10 s; an open app adds
  none.

- **Apps open a second sooner:** an app's first frame could wait a second
  on the GPU (its fence signalled late unless another process was waiting
  on one); the launcher now runs a small GPU pulse beside each app it
  starts (c157fee). The camera: window shown at 0.2 s instead of 1.2 s,
  a live picture at 1.5 s instead of 2.6 s.

- **Function soak** (`scripts/ui-tests/function-soak.py`, the Pixel's on the
  root desktop): 20 rounds of screen off/on, always-on display, seven apps
  opened and closed and a camera photo, no failures, memory flat. It found
  a brightness write racing the screen turning off (a DSI timeout and a
  stuck pixel clock); `kernel/display/0008` keeps brightness to the enabled
  panel: 40 more rounds clean after a reboot.

- **The phone sleeps under the always-on clock** (`ambientSleep` on, as on
  the Pixel): the panel keeps the clock through suspend
  (`kernel/display/0009`), the phone wakes 0.25 s a minute to draw the new
  minute, and the clock's pocket check lets its sensors go meanwhile (their
  samples woke every suspend at once). The shell's own loop slept 233 s of
  four minutes under the clock; before, the always-on display kept the
  phone awake (about 108 mA). Unplugged current still to measure
  ([power](power.md)).

Open tests as of October 16 included a look at the always-on clock while the phone
sleeps on battery (the minute should keep changing); the unplugged
always-on current (`scripts/ambient-sleep-test.sh 600` with the cable out);
a TV for the Remote app; a stock logcat of a slow-motion recording (for
the HAL settings stock uses); stabilisation and HEVC files checked by
eye.

### October 15 afternoon: image 87 (tele upright) installed; automatic sleep on

`out/native-persistent87-tele/boot-persistent.img` (`465576fb...`) is in
`boot_a`, marked successful: image 86's tree with one change, the telephoto's
DT `rotation` 270 to 90 (`kernel/sm8750-oneplus13-camss-tele.dts`; the
periscope's prism and the sensor's mirror made a half turn). Owner-checked:
preview and photo upright, not mirrored. The suspend adapter is installed
after the owner's wake test (power key, text and call all wake it); it does
not sleep under the always-on display yet ([power](power.md)).

### October 15 midday: the GPU is sound; Android on the GPU

- **The "A830 two-client hang" was not a GPU fault.** msm kills an A830
  submit after 4 x 250 ms (its progress check is a stub), and the
  GStreamer test packed thousands of draws into one submit. Paced load is
  clean: 4 and 8 GL clients at 60 fps beside the desktop, no hitch, no
  recovery (`scripts/thermal/gpu-clients.sh`). The upstream draft is
  withdrawn ([hardware support](hardware-support.md)).
- **Android renders on the GPU** with Mesa 26.2.3 built for Android (the
  vendor image's Mesa 26.0.8 really hung the GPU): scrolling takes 9% of
  the CPU instead of 93%, with 0.13% janky frames instead of 92%
  ([Waydroid](waydroid.md)).
- **The desktop comes back after a GPU reset** (Hyprland aborts on a lost
  context): `scripts/desktop-watchdog.sh`, back on the home screen in 8 s.
- **Pixel parity, afternoon:** step counting on the sensor hub's pedometer
  without wake-ups (Settings > Activity); incoming texts and picture
  messages (owner-tested; MMS fetched over cellular); the charge limit
  (Settings > Battery, a 50 mA trickle at the limit); network time with the
  RTC anchor kept; Omarchy Link built and paired with the laptop as
  "OnePlus 13". Desktop mode stage 1 (USB-C connector, UCSI, DisplayPort,
  dual role) RAM-tested ([desktop mode](desktop-mode.md)).

### October 15 morning: image 86 (probe21) installed, Android apps

`out/native-persistent86-android/boot-persistent.img` (`894728d2...`) is in
`boot_a`, marked successful (owner's go-ahead): kernel release probe21 with
`kernel/android-container.config`, every module tree rebuilt beside probe20's
(image 83 and its modules stay usable). Checked on it: display, touch,
Wi-Fi, Bluetooth, mobile data with IMS, a 40 s call to the echo line, audio,
all four cameras and a photo, sensors, fingerprint, NFC, haptics, video
decode, thermal guards, the RTC. Android apps run in Waydroid (on the GPU
since midday): Signal, WhatsApp and microG installed,
accounts to set up by the owner ([Waydroid](waydroid.md)).

### October 15 overnight

For the owner in the morning:

1. Replug the USB cable: the charger input was stopped for the power
   measurements and stays off until a replug.
2. Photos from all four cameras (orientation of the tele and front, and the
   lens shading, colour and sharpening of stills).
3. The home screen's framed style: tap the bar to search, type a sentence
   to ask Wisp, the recent apps and the system widget; Settings >
   Appearance > Home screen goes back to Classic.
4. Wisp and the keyboard's voice typing (they work on this phone now).
   The phone was reset once at 06:28 (a GPU wedge from the Waydroid test)
   and came back cleanly.
5. Wake tests before the suspend adapter goes on: with the screen dark,
   the power key, a text and a call from an approved number.
6. Still waiting on the owner: the speakerphone call test, a dock for
   desktop mode, the talk with Derek Ross. (The GPU report is withdrawn:
   there was no GPU fault.)

- **Cameras:** upright (image 82: DT `rotation` 270 back, 90 front), the tele
  unmirrored (`sensors/0014`), ultrawide autofocus (image 83: DW9800K lens,
  `sensors/0015`), stock colour matrices on the phone only
  (`scripts/camera/install-stock-ccm.sh`). Image 83 is in `boot_a`, marked
  successful.
- **Suspend:** the fingerprint sensor's own interrupt woke the phone about
  once a minute; waking on it is now opt-in (`oneplus13-fp wake_on_irq`).
  Production suspend then sleeps the full alarm (six of six 300 s sleeps,
  `scripts/suspend-wake-survey.sh`). The DDR-sleep hang is narrowed to DDR's
  own low-power transition ([power](power.md)).
- **Stills:** stock's lens shading tables, applied by the stills merge
  (private, `scripts/camera/install-stock-shading.sh`): main-camera corners
  were 2.3 stops dark; a still of the same scene went from 82-178 to
  143-209 (of 255) in the corners, centre unchanged ([cameras](camera-plan.md)).
- **Home screen:** the shell's new framed style (after omalauncher) is on
  here, with accent icons; Settings > Appearance switches back. As in
  omalauncher, the home bar is one bar for apps and the assistant: a tap
  opens the drawer typing (search row with terminal and settings, a denser
  grid in linux and android sections); a sentence, or "ask wisp", starts a
  Wisp chat with it (Wisp has no model server on this phone yet). The Yaru
  icon theme was missing on this phone (only `hicolor`): installed from the
  laptop's cached `yaru-icon-theme` (`any` package) with `pacman -U -dd`,
  because `gtk-update-icon-cache` is not installed (Qt does not need it).
- **Wisp and voice typing** now work here as on the Pixel: an i8mm build of
  `llama-server` and both Qwen3-VL models (copied from the laptop's cache,
  SHA-256 checked); the 2B writes 41 tokens a second (the Pixel 12.5), the
  4B 18. Moonshine small for the keyboard's voice typing and Kokoro for
  spoken replies were installed on the phone by their own installers (pip);
  Kokoro makes speech at 0.21 s per second, and Moonshine transcribed a
  Kokoro sentence word for word (tested to files, nothing played aloud).
- **Waydroid (Android apps):** installed with 64-bit-only images (the Oryon
  cores have no AArch32), a patched vendor Mesa and hwcomposer, and netd's
  netfilter modules; Android boots to lmkd and stops there. It needs a kernel
  image with PSI, policy routing and two netfilter core options, with every
  module tree rebuilt ([Waydroid](waydroid.md)). Android on the GPU wedged the
  GPU through the vendor's Mesa 26.0.8 (a placeholder A830 entry); with
  Mesa 26.2.3 built for Android it renders on the GPU (October 15:
  a tenth of the CPU of llvmpipe, smooth scrolling).
  Nothing starts it on its own.
- **Time zone.** The root image lacked `/etc/localtime`. Configuring the
  local time zone and restarting the shell and its helpers fixed the clock.
- See [desktop mode](desktop-mode.md) and [Omamobile porting notes](omamobile.md).

### October 15 — additional tests

- Board thermistors: the PMIH0108 channels (USB connector, battery
  connector, SUPERVOOC MOSFET, wireless coil) read now (27-31 C at the
  desk). They are ADC5 Gen4 channels (stock marks them `qcom,adc5-gen4`):
  ratiometric codes span 0xffff, not Gen3's 0x4000, so mainline's
  thermistor table rejected every code. `kernel/thermal/0001` (installed in
  `/opt/oneplus13-thermal`, `gen4_sids=0x80` from `start-native-thermal.sh`;
  the thermal tree marks the channels for future images).
- Front camera exposure (66 ms instead of 16 ms), autofocus back on the main
  and tele cameras, adaptive refresh measured at about 0.4 W saved, the
  5 GHz hotspot ruled out in legacy mode too, and stock-shaped speakerphone
  graphs staged (loudspeaker output to be checked by ear).

### October 15: two-way calls

Calls now carry audio both ways (earpiece and microphone, owner-verified on
the normal phone path). The fix came from a capture of stock's own call
start on rooted stock Android: two RX media formats that stock's PAL sets
(MFCs 0x465B/0x41DD at 48 kHz/24-bit, I2S at 24 bits) start the TX voice
timeline. The handset bundles are now stock-shaped and `call-audio` runs the
two back ends graph-less during calls. The native root was backed up,
replaced by stock for the capture and restored (procedure in
[recovery](recovery.md)). Also: the Wi-Fi regulatory waits are gone
(`kernel/peach-ath12k-regulatory.patch`). Details in
[voice calls](voice-calls.md).

### October 14 (late night): Wi-Fi hotspot

Still image 78. The phone shares mobile data over a 2.4 GHz hotspot from
Settings > Network (the shared helper): AP mode in the Peach Wi-Fi profile
(`kernel/peach-ath12k-hotspot.patch`, `/opt/oneplus13-wifi`), legacy-iptables
NAT modules built from `kernel/hotspot.config` into the private module tree
and loaded only while the hotspot is up (`adapter/hotspot-dispatcher.sh`),
NetworkManager's firewall off, and `dnsmasq`. A laptop client got WPA2/WPA3,
DHCP and 48-70 Mbit/s through mobile data. A 5 GHz hotspot beacons but the
firmware passes up no client frames; one Wi-Fi firmware hang (SMMU fault)
was seen once and not again. See [wireless](wireless.md).

### October 14 (late night): adaptive refresh; DDR sleep narrowed

Still image 78 in `boot_a`. The panel module in `/opt/oneplus13-audio`
(package manifest updated, previous files in `/root/op13-dev/before-adfr`)
adds stock's ADFR minimum refresh (`min_fps`), and `start-ram-desktop.sh`
sets 1 Hz: an idle screen refreshes at 1 Hz, the next frame shows at 120 Hz,
and brightness changes refresh at 120 Hz for a second, measured on the
panel's test TE ([display](display-mainline.md)).
Deep sleep: the reset when DDR may enter low power is the first wake out of
it hanging, about 50 s before the reset, whatever wakes it; production
suspend keeps DDR up through pcie-qcom's vote and stays safe
([power](power.md)).

### October 14 (night): image 78 — full GPU clocks, board thermistors, skin guard

Current `boot_a` is image 78,
`out/native-persistent78-gpu-thermistors/boot-persistent.img`, SHA256
`d3d726891fadb904cb1610c52459a15b20acd556f5a50f34592a38e890a1bb9d` (slot A
marked successful after a full readback). It is image 77's tree with two
device-tree changes, made on image 77's decompiled DTB (saved beside the
image as `embedded.dts`) and mirrored in `kernel/sm8750-oneplus13-gpu.dts`
and `kernel/sm8750-oneplus13-thermal.dts`: mainline's full GPU OPP table (the
speed bin keeps 160 MHz-1.1 GHz; a load reached 1.1 GHz without GPU faults),
and twelve PMK8550 thermistor channels. `/opt/oneplus13-thermal` carries
`qcom-vadc-common` and `qcom-spmi-adc5-gen3`; `start-native-thermal.sh`
loads them and runs the skin guard, which now reads `pm8550_skin_therm`
(32.7 C at the desk) instead of the battery. PA2 reads open and the PMIH0108
(SID 7) channels return no value. Earlier the same night: automatic
brightness and proximity through sensor-proxy (front TCS3720 `wise_rgb`,
libssc `0002`), and the call uplink localized to Smart Sync
([voice calls](voice-calls.md)).


### October 14: persistent native sensor loader and factory calibration fixed

Image 77 now starts independent native audio and sensor FastRPC listeners.
The sensor listener loads the extended-protocol DSP libraries without the
old HexagonRPC exit, exposing 95 endpoints including CHRE. The original
sensor package omitted registry version/index files and changed config
timestamps; the complete captured metadata is now supplied with a disposable
RAM registry. The DSP reports the captured accelerometer bias instead of
zeros, and all 748 registry files match the originals after initialization.

Installed boot `run-004` passed automatic
startup, saved fingerprint state, muted local voice routes, microphone
restoration and 30 frames from each camera. The boot image is unchanged.
See [FastRPC](../adapter/userspace/fastrpc/README.md) for package provenance,
calibration evidence, limitations and rollback. Actual sensor axes, full
CHRE functionality, OIS and physical acceptance remain pending.

### October 14: full speaker DSP chain and independent FastRPC contexts installed

Current `boot_a` is image 77,
`out/native-persistent77-static-contexts/boot-persistent.img`, SHA256
`66de8a29b2a0c1dca5612fb0966fd213ae8b8953801a349c06730d02c426cb05`.
It retains the image-76 UFS fix and adds explicitly selected root, sensor
and audio FastRPC contexts. The native read-only audio file service starts
before the sound card and loads the stock NLC library alongside the Awinic
speaker/VI graph and original per-phone calibration.

RAM tests passed automatic startup, eight-second silent and quiet-tone
playback, 100 status reads across stream stop, duplicate-VI exclusion,
handset/speaker voice switching and microphone restoration. Installed boot
`run-003` passed service readiness, the saved
fingerprint enrollment, voice routes, ordinary microphone capture (151,200
frames, RMS 436.33), front/ultrawide captures and live accelerometer data.
Root attach/reuse and pre-initialization guards passed while the audio
listener remained active. Full boot readback and both GPT success markers
passed. [Audio](audio.md) and [FastRPC](../adapter/userspace/fastrpc/README.md)
record the source, private package and recovery procedure.

This verifies DSP library loading, graph operation and integration. Acoustic
quality, real-call echo/noise suppression, effective speaker limiting and
live thermal convergence still need acceptance. The later sensor update above
replaces HexagonRPC and fixes its extended-file-operation/calibration gaps.

### October 14: experimental calibrated speaker processing installed

The private module package now connects stock Awinic speaker processing and
VI feedback, retaining the original per-phone calibration. Clean image-76
reboot, playback, concurrent status reads, duplicate-capture exclusion,
handset/speaker switching and post-voice microphone capture passed. The DSP
reports the loaded calibration, but live feedback convergence, effective
limiting and audible quality remain unverified. The later image-77 update
above adds stock NLC loading. The opt-in marker and complete rollback are documented
in [audio](audio.md). Boot image 76 is unchanged by this module update.

### October 14: UFS deadlock fix and amplifier feedback installed

The preceding image-76 checkpoint was
`out/native-persistent76-ufs-lock/boot-persistent.img`, SHA256
`32480c54e0aeac06dabd123b7066ac82f02dcac12f0bdba75b42fd7e9a4ae69e`.
It fixes a startup deadlock between UFS management commands and clock
scaling. RAM and normal installed boots passed concurrent descriptor reads,
frequency changes and verified file I/O, followed by persistent fingerprint
state and voice-profile checks. Complete partition readback and both GPT
success markers passed. See [power](power.md) for the captured failure and
validation limits.

This also retains image 75's stereo amplifier-feedback DAI and full-width
capture support. Both feedback channels captured a known 997 Hz tone with
matching spectral peaks, and closing feedback capture preserved playback
clocks. The packed feedback format still needs independent decoding. The newer
opt-in stock processing is described above; raw feedback alone is not protection. The voice adapter
now waits for normal audio restoration before its stop command returns.
See [audio](audio.md) and [voice](voice-calls.md).

### October 14: calibrated voice receive processing installed

The handset/speaker voice package now adds each device's stock RX processing
and calibration before the native output formatter. Nine generator tests
pass and the previous default bundles reproduce byte-for-byte. A three-minute
muted local test passed profile switching, volume controls, running RX/TX
PCMs and amplifier clock checks; calibration cleanup and subsequent normal
microphone capture passed. The private package and manifest are installed,
with the previous files backed up. Audible acceptance and real calls remain pending; the subsequent speaker
processing experiment is described above. See [voice](voice-calls.md).

### October 14: camera priorities and retained receiver reset fixed

Image `out/native-persistent74-secure-qos/boot-persistent.img` is installed
on `boot_a`, SHA256
`134e9233e4c540ad72817d0207a949d0cc0aa826ba8272220fdd4a17a448cf7a`.
CAMSS `0046` asks secure firmware to apply its static camera priority table,
as the stock driver does. All five RT4 priority registers now read back the
stock values. Sixty consecutive 300-frame front captures passed, and all
four cameras produced ten-second 1080p H.264/Opus recordings with clean
independent decoding and strictly increasing video timestamps.

The separate `0047` module fix fully resets retained CSID state and
restores capture interrupt masks. With normal sensor power timing, sixty
rapid front/ultrawide captures, every directed camera transition twice,
and a 1000-frame front stream passed. Longer stability, image quality,
autofocus and OIS still need acceptance. Normal installed boot,
180-frame capture, fingerprint enrollment state, local voice-profile
switching and full boot-partition readback passed. Both GPT copies mark
slot A successful. Recovery to image 72 requires its backed-up CAMSS module
too, because `0046` uses a new SCM export. See [cameras](camera-plan.md).

### October 14: credential failure handling and larger media checks

The shared fingerprint client now fails closed on malformed/unreadable
credential files, rather than reporting an unprotected state. Seven host
credential-file tests pass. The installed client restarts normally with the
existing enrollment, exposes a 0600 socket and survives a normal image-72
boot; no personal PIN or enrollment data was changed. The shared phone
watcher also retries failed call-audio startup/shutdown; fourteen phone tests
pass and its updated idle watcher is running. See [fingerprint](fingerprint-plan.md)
and [voice](voice-calls.md).

4K Main10 and 8K Main HEVC hardware decoding match independent software
output across sixty and thirty frames respectively. An 8K30 Main level-6
hardware encode also yields thirty valid frames with matching independent
decodes. These are synthetic codec checks, separate from camera modes or
HDR display acceptance. See [video](video.md).

Two ten-second RTC sleeps passed on a RAM-only diagnostic kernel, followed
by fingerprint-state and voice-profile checks. Installed image 72 resumes
cleanly too, but early wakes remain intermittent. Automatic suspend stays
disabled; [power](power.md) records the exact limits and measurements.

### October 14: second handset microphone and audio routing corrected

Image `out/native-persistent72-micbias/boot-persistent.img` is installed on
`boot_a`, SHA256
`d752e58b321a9dbab2da5655d94e124aa54dfad62df95799821ffecb03ad89ae`.
It adds the missing stock AMIC5-to-MIC-BIAS1 dependency to image 71.
Two RAM boots, normal installed boot and complete partition readback passed;
both GPT copies mark slot A successful. Fingerprint and desktop autostart
remain available. Image 71 remains available for recovery.

AMIC5 now produces signal, and AMIC1/5 simultaneous capture passed through
two independent ADCs. The separately installed AudioReach patch `audio/0005`
fixes an unused mixer control disconnecting the selected source. The exact
previously failing capture sequence now passes without a route-order workaround.
A ten-second local voice run also passed startup and calibration teardown,
followed by ordinary microphone capture. The subsequent opt-in ECNS package has
separate calibrated handset/speaker profiles and a matching shared adapter.
A three-minute handset run, bounded speaker run and four live profile switches
passed, preserving mute/volume and restoring microphone audio afterward.
The installed package also passed handset/speaker switching after a normal reboot.
Audible loopback, actual suppression quality and real calls remain unverified.
See [audio](audio.md) and [voice](voice-calls.md).

### October 14: media codecs and recording dependencies verified

On installed image 71, HEVC Main/Main10, VP9 and AV1 hardware decoding
matches software decoding byte-for-byte across sixty 720p frames each.
HEVC hardware encoding also produces sixty valid frames with an explicit
level 3.1. Missing MP4/Matroska, Opus and microphone-source plugins are now
installed from matching, checksum-pinned GStreamer 1.28.7 sources;
`scripts/phone-gst-media.sh` reproduces the build without replacing system
libraries. A five-second synthetic video plus native microphone recording
contains 150 H.264 frames and a five-second Opus track. See [video](video.md)
for the acceptance limits. The actual Omarchy Camera engine also recorded
1080p H.264 plus Opus from all four cameras. Physical sensor size now selects
the main rear lens first; H.264 level 4.2 accommodates the front sensor's
roughly 63 fps output. Audiovisual synchronization and perceptual quality
still need owner testing.

CAMSS `0045` now requires the two initial buffers before starting hardware.
Tracing verified the corrected startup ordering, but front and ultrawide
stalls still reproduce. The temporary buffer tracing has been removed;
this is not recorded as a complete stability fix.

### October 14: front-camera gain corrected

The native IMX615 driver and libcamera 0.7.2-2 now match the captured
CPH2655 front-camera exposure library: 1024/(1024-code), codes 0–1008
(1–64x). The previous 12-bit formula wrapped the actual 10-bit register.
Grouped control writes and the mode's VT pixel-rate metadata are also
corrected. Clean reboot, register readback, a 150-frame RGB capture and
20 repeated 300-frame captures passed. Low-light image quality and the
previous intermittent capture stalls remain separate open issues. See
[cameras](camera-plan.md).

### October 14: native laser-ranging diagnostic installed

Image `out/native-persistent71-tof/boot-persistent.img` is installed on
`boot_a`, SHA256
`31df9b0c3e0950ea85972644b07bb2bd398317b11ca5f2d4ccd4264cedf4746f`.
Normal boot and complete partition readback passed. It extends image 70 with
I2C hub 2 and off-by-default ToF power control. The TOF8801 responds with its
expected ID; its stock RAM firmware and original factory calibration produce
repeated high-confidence distance reports. The installed `range.py` command
powers up only for a bounded sample, then releases the supplies. A 30-second
kernel deadline also passed. RTC-woken, USB-connected deep suspend preserved
the boot and powered the enabled sensor down correctly. Known-distance
accuracy, clock trim and application integration remain pending. Image 70 remains available for
recovery. See [laser ranging](tof.md).

### October 14: magnetic accessory sensor installed

Image `out/native-persistent70-cover/boot-persistent.img` is now installed on
`boot_a`, SHA256
`3c9899509eca9012be3e7dee2c18c28a0252c4f910f365184d489a7633c4fca8`.
It adds the MXM1120 sensor and L2B supply to image 69. RAM testing passed
identity and repeated/concurrent raw IIO reads, with L2B off between reads.
Normal boot, automatic module loading, raw measurement and complete boot
partition readback passed. Image 69 remains available for recovery.
Accessory detection and screen behavior await a physical accessory test.
See [controls](controls.md).

### October 14 overnight: native NFC transport installed

Image `out/native-persistent69-nci/boot-persistent.img` is now installed on
`boot_a`, SHA256
`acfb3b5b5220fb10a1885f6bc949c481cb9040b9410960a76149de129c9a002d`.
It extends image 68 with the stock-wired SN220 NFC node. Normal boot, complete
partition readback and guarded slot-success update passed. neard and the NCI
controller start automatically, with the saved Settings preference off.
Repeated power/discovery cycles pass; a physical NFC tag and data exchange
remain untested. Six audio PCMs, Hyprland and the fingerprint service with
its saved enrollment also started automatically. Image 68 remains a recovery
artifact. See [controls](controls.md) and [hardware checklist](hardware-support.md).

Camera stress testing remains open: repeated GPU-processed captures can
stall with RDI0 overflow even though raw front captures pass. Higher camera bandwidth and additional
libcamera buffers did not prevent the stalls. The original camera bandwidth
configuration was restored and loaded on a normal reboot. See [camera plan](camera-plan.md).

### October 14: native GNSS application integration

GeoClue and its authorization agent are installed. The GNSS bridge now
handles the modem's fresh-boot engine lock, permits local positioning only
while needed, and restores the previous setting when the session ends.
A GeoClue D-Bus probe obtained a fix before and after a normal phone reboot.
The first post-reboot attempt timed out at 90 seconds indoors; a second
attempt obtained a fix in 44 seconds. Interactive app permission prompts and
resume still need testing. No coordinates were logged. See [GNSS](gnss.md).

### October 14 review: camera/audio coexistence and fingerprint lab

Installed image `out/native-persistent68-audio-camera/boot-persistent.img`
(`f3cabadbf4286421c0abc41d546bb12503806468eb9c0b777d9cb12e5cc2d255`)
is image 67 with the unused CCI1 master 1 disabled and its pins released.
CCI1 had claimed GPIO164, the bottom amplifier's reset, so that amplifier
failed to probe and the entire sound card was missing. The corrected image
exposes all four multimedia PCMs, PipeWire speakers and microphone, and four
cameras together. A five-second microphone recording contained signal;
the tele delivered ten libcamera frames at about 25 fps. The amp controls
remain at 959 (6 dB below the stock profile).

A second RAM boot passed automatic audio, four-camera and Iris startup;
H.264 hardware decoding completed without manual rebinding. Ten-frame
libcamera runs also passed on main, front and ultrawide (approximately
32, 63 and 30 fps in these short runs). These are frame-delivery checks,
not image-quality, sustained-rate or stock-zoom equivalence measurements.
Existing DSI PLL/clock disable warnings still occur at boot (also present
in the image-67 log); the kernel is not warning-free.

Image 68 was flashed to **boot_a** on October 14 after two RAM tests.
Partition readback matches the SHA256 above; both GPT copies mark slot A
successful. The owner confirmed normal display/touch after the installed boot.
The kernel image is unchanged by the later module-only voice work. The private
audio package now has opt-in hostless RX/TX voice graphs, stock calibration,
verified DSP loopback startup and live volume/mute controls. A 30-second run
held both hardware back ends RUNNING with amplifier clocks locked; teardown
cleanly deregistered calibration. The installed call-audio adapter restores
ordinary PipeWire audio after the local test. Audible loopback, real calls,
echo/noise suppression and speaker protection remain unverified or incomplete;
no call was placed. See [voice](voice-calls.md).

Sony camera modules now report native pixel-array/crop metadata. A longer
main-camera capture produced a recognizable scene after automatic exposure
reached 64x analogue and 4x digital gain in the dark room. Early 20–30-frame
samples were underexposed before AGC settled. Color, daylight quality, all-lens
visual acceptance and stock feature parity remain pending.

SSC enumeration found 94 sensor endpoints, including the Bosch BMP5 barometer,
front TCS3720 `wise_rgb` and rear TCS3449 light, RGB, flicker and spectral
interfaces. The standard `ambient_light` name is absent. Real pressure samples
around 1018.8 hPa passed. A private libssc build fixes incorrectly declared
GObject property types; full enumeration and sample logs remain private.

The video startup helper now waits for videocc as well as SMEM. The session
loads videocc after 45 seconds, later than Iris's deferred-probe timeout;
waiting only for SMEM left the codec unbound on a fresh boot. The helper and
fingerprint lab fixes are installed in the native root with backups under
`/root/op13-dev/`. See [video](video.md) and
[fingerprint](fingerprint-plan.md). Review evidence stays private under
`out/review-20261014/`.

Fingerprint enrollment and matching now pass: the owner enrolled one finger,
it was accepted with a signed secure-OS token, a different finger was rejected,
and matching passed again after restarting all services. Native board touch
events and a confined legacy GPFS listener fixed interrupted captures and
the final template save. Persistent state is on native ext4; normal reboot
verified automatic startup and reloaded the saved enrollment. The service is
installed for the shell's existing Security and lock-screen interface.
See the [later PIN test](fingerprint-plan.md) for credential enrollment.
Credential mode makes authenticated RPMB writes. Factory persist stays
read-only.
See [fingerprint](fingerprint-plan.md) and the new
[complete hardware acceptance checklist](hardware-support.md).

### Earlier installed checkpoint and bring-up history

The installed native kernel now boots directly from `boot_a` into the ext4 Arch
root, Adreno desktop and shared mobile shell. Repeated normal boots and clean
return to fastboot passed. Full boot partition readback matches the tested
image; seven other active boot-related partitions match the original baseline.
The native boot-success helper updated only `boot_a`'s success bit in both GPT
copies and their dependent CRCs. Fastboot independently reports slot A
successful, bootable, with six retries remaining after installing Bluetooth.
Clean power-off followed by physical Power-button boot also passed with Wi-Fi
enabled: the owner confirmed the desktop and idle/wake response, and automatic
reconnect plus HTTPS passed in the new boot.
Optical display checks and full hardware parity remain pending.

Normal boot initially failed because the USB2-only profile did not select
UTMI as the controller's PIPE clock. Fastboot's retained clock state masked
that omission during RAM tests. Early persistent logs proved the kernel had
started, mounted the native root and initialized touch/display/ADSP, then
failed the session's USB-network prerequisite after a DWC3 reset timeout.
`qcom,select-utmi-as-pipe-clk` fixes USB startup; USB SSH now starts independently
of the local desktop. No AVB verification-policy change was needed. A proposed
VBMeta flag test was abandoned after the USB diagnosis. It was never flashed.

Startup also waits for all six UFS LUNs before setting disks and partitions
read-only, then opens only the native userdata root for writes. It mounts the
verified root before display startup and saves early kernel/startup logs.
Actual protection flags and saved logs were checked on-device. The earlier installed
image was `out/native-persistent39-watchdog/boot-persistent.img`, SHA256
`16a953af5620200cfa33de29bba13b975890d134ced34699f2adbd412a589584`
(installed October 13 and slot A marked successful after the owner's check:
rail votes with the rails synced at boot, lockup detectors; before it
`native-persistent37-camera`: camera power and IDs, torch, always-on display, NFC power switch, alert slider and IR LED, deep CPU idle and interconnect votes, modem with IPA, interrupt-driven
touch, audio, panel control, Bluetooth in the base tree); see [recovery](recovery.md) for the earlier images.
The earlier 120 Hz image remains a verified rollback artifact (see recovery).
The diagnostic and USB revisions retain the probe 20 module ABI.

Do not format data in Android recovery: userdata contains the installed native
root. No physical reset is currently required. See [recovery](recovery.md) for
stock restoration artifacts and the current boot procedure.

Additional verified progress:

- Cameras in the everyday image (October 14, RAM image
  `native-persistent64-cams`, 6223105f...): image 59 plus all four cameras
  in the DT (rotation from stock); libcamera with the software ISP and
  autofocus works on the tele, the camera app's engine is built; the main
  camera stalls after one frame (CSID path frame drop). See
  [camera plan](camera-plan.md).
- Cameras deliver frames (October 14, RAM image `native-persistent47b-cams4`):
  main, tele and front cameras stream clean RAW10 frames through mainline
  CAMSS (the main one needs its exposure set: at the driver's defaults its
  frames break), the ultrawide still nothing. See [camera plan](camera-plan.md).

- Suspend to RAM (October 13-14, RAM-tested image
  `native-persistent57-pcieret`, 26403875...): PSCI system suspend works
  with USB unbound (as unplugged), woken by the RTC; s2idle resets the SoC
  and is not used. The unplugged reset was PCIe 0's GDSCs being cut under
  a live L1 link (`kernel/power/0005`). Wi-Fi comes back connected or
  blocked, across several suspends (`kernel/peach-ath12k-suspend.patch`,
  `kernel/qrtr-mhi-new-endpoint-on-resume.patch`, modules in
  `/opt/oneplus13-wifi`), and an idle Bluetooth controller suspends too.
  Open: CX, AOSS and DDR never sleep in these (charging) suspends, the
  Bluetooth controller never sleeps on its own (Peri patch and NVM not
  loaded), and the shell's suspend adapter is not installed yet. Earlier
  power fixes on images 51-56: UFS lane clock leak, panel off when dark,
  display and GPU clock controllers idle (screen off unplugged, awake:
  86 to 70-78 mA). See [power](power.md).

- Test images waiting for the phone (October 13, night; RAM boot each with
  `scripts/op13-boot.py ram IMAGE SHA256`, install new modules first with
  `scripts/install-phone-modules.sh IMAGE/System.map MODULES`):
  - `native-persistent59-wakelow` (4c30a528...): the newest stable RAM
    test image, image 57's kernel (suspend to RAM, PCIe GDSC retention,
    mainline display) plus UART14's Bluetooth wake interrupt and sleep
    pins (image 58) and the Wi-Fi WAKE# line as active low. Images 60-63
    are PCIe/DDR sleep experiments that reset in suspend; do not use.
  - `native-persistent50-picture` (eba28291...): mainline display with a
    correct picture (SPR and DSC native 4:2:2, `kernel/display/0002`,
    `0003`, `0006`) and working screen off/on (`0004`, `0005`), both
    owner-checked from cold boot and across screen cycles ("looks like
    stock"); see [mainline display](display-mainline.md). Next on it: the
    panel powered down with the screen dark, the always-on display, and the
    unplugged measurement. The camera images below keep the bootloader
    scanout (their DT chain has no mainline display), so they are unaffected.
  - `native-persistent44-cams` (84980e5d...): ultrawide and front cameras,
    with the PHY module from image 47 (programmed in reset, released last;
    `cmn_ctrl35=0x0e` as a second try). Front camera: check the camera-top
    mux at 0x0ac041e0 (bits 0 and 8 clear) while streaming.
  - `native-persistent46b-main` (50bf8b49...): adds the main camera (C-PHY,
    LYT-808) and its AK7316 lens (load `ak7375` too, or the sensor never
    registers); `camcap.sh lyt808 5 3 /tmp/main.raw 2048x1536`.
  - `native-persistent47b-cams4` (1e32e8c8...): all four cameras (adds the
    LYT-600 tele on CSIPHY3 and its lens).
  One capture attempt per boot; reboot instead of unloading CAMSS.

- CAMSS (October 13, RAM-tested images `native-persistent40-camss` and
  `native-persistent41-ultrawide`, not installed): the SM8750 CAMSS series
  plus Qualcomm's S5KJN5 driver; test pattern frames captured end to end;
  the ultrawide streams but its CSI-2 link to CSIPHY1 delivers nothing yet.
  See [camera plan](camera-plan.md).

- Hang recovery (October 13, session and module tree updated on the phone;
  kernel `native-persistent39-watchdog` RAM-tested): Gunyah's watchdog
  started at probe and pinged by the watchdog core resets the phone after
  32 s without scheduling (bite tested: clean reset into `boot_a`), panics
  restart after 10 s, and a kernel-warning keeper writes to disk as it goes,
  since RAM keeps nothing across a reset here. Rail votes for CX and MMCX
  are in place; syncing rpmhpd saves 49 mA with the screen off (unplugged:
  126 to 77 mA).
  See [hang recovery](hang-recovery.md) and [power](power.md).

- Cameras powered and identified (October 13, image
  `native-persistent37-camera`, installed): all four sensors answer with
  their IDs over CCI and QUP I2C (main LYT-808, ultrawide S5KJN5, tele
  LYT-600, front IMX615). Streaming needs CAMSS, not yet in mainline for
  SM8750. See [camera plan](camera-plan.md).

- Torch and camera plan (October 13, image `native-persistent36-torch`,
  installed and slot A marked successful): the PM8550 flash block as
  `white:flash`, which the shell's flashlight uses. Cameras: SM8750 CAMSS
  is not in mainline yet and main/tele need C-PHY; see
  [camera plan](camera-plan.md).

- Always-on display and Wi-Fi power save (October 13, image
  `native-persistent35-aod`, installed and slot A marked successful): the
  panel's own AOD (idle) mode from stock's commands, switched by the display
  hook when the shell shows its clock; Wi-Fi power save on (no loss, ~5 ms).
  See [panel](panel.md).

- Alert slider and IR LED (October 13, image `native-persistent33-controls`,
  installed and slot A marked successful): a new AK09970 slider driver on
  the sound-profile axis (the shell reads it), positions by stock's rule;
  mainline ir-spi on SPI 5 with a supply-name fix. The middle and bottom
  slider positions and the LED's light still need the owner. NFC is a power
  switch as on the Pixel (off by default, Settings turns it on). See
  [controls](controls.md).

- GNSS (October 13): the modem's location engine works over QMI LOC once
  the client gives its revision and registers as a framework client; a fix
  indoors in about 45 s. `op13-gnss` serves NMEA on `/run/gnss-share.sock`
  and runs the engine only while a client reads. See [gnss](gnss.md).

- Speakers louder (October 13): the amps were 12 dB under stock instead of
  6 (UCM boot sequence never ran); fixed, plus the Pixel's limiter filter.
  Owner: much louder, clean. See [audio](audio.md).

- Power, first pass (October 13, image `native-persistent30-idle`, installed
  and slot A marked successful): DDR no longer pinned at 4224 MHz (the
  scanout votes its bandwidth and the interconnect providers sync; 1353 MHz
  with the screen on, down to 547 MHz off), cluster power-down and APSS
  collapse enabled, TE interrupts only while the compositor needs vblank.
  Ten screen off/on cycles with the modem up and the owner's check: no
  faults. Rails, clocks and panel power remain. See [power](power.md).

- Modem and its data path (October 12, image `native-persistent26-modem`,
  installed and slot A marked successful): the stock modem firmware starts
  with each boot, with the EFS/NV partitions served read-only, and IPA v5.5
  carries its data (`rmnet_ipa0`). Three IPA patches: SM8750 memory and
  endpoint data, the SMEM size and statistics TLVs the modem needs in its
  init request, and IPA power held until the modem is offline (an orderly
  stop no longer resets the SoC). ModemManager creates the modem over QRTR
  (LTE and 5G NR bands). No SIM yet: the tray is empty and the eSIM has no
  enabled profile. A modem restart after a stop still resets the SoC. See
  [modem](modem.md).

- Touch power (October 12): the S3910 reports on its attention interrupt
  instead of 8 ms polling; an inhibited (closed) touchscreen turns its
  interrupt off and puts the chip into deep sleep. The OnePlus display hook
  (`adapter/display-hook.sh`) inhibits touch while the screen is dark.

- Audio (October 12, image `native-persistent22-audio`, installed and slot A
  marked successful): AudioReach on the stock ADSP, WCD9395 microphones over
  SoundWire, two AW88461 smart amps (new driver) on secondary MI2S. PipeWire
  starts with the session and offers Speakers and Internal microphone through
  the board's UCM profile. Owner heard left (earpiece) and right (bottom) test
  tones and PipeWire playback; capture verified. No speaker protection yet, so
  the amps stay 6 dB under stock. See [audio](audio.md).

- Panel control over DSI0 command DMA (October 12, image
  `native-persistent21-panel`, installed and slot A marked successful):
  `/sys/class/backlight/oneplus13-panel` drives DCS brightness from the shell's
  slider, and screen off now puts the panel to sleep (display off + sleep in,
  TE stops), waking with the stock 120 Hz on sequence. DCS reads work (power
  mode, brightness). Thirteen off/on cycles, zero faults; owner confirmed the
  picture after wake. Rail power-down, AOD and HBM remain. See [panel](panel.md).

- Vibration motor (October 12): PMIH0108 HAP530_HV haptics as an FF_RUMBLE
  input device (`kernel/haptics/oneplus13-haptics.c`), loaded at session
  start from `/opt/oneplus13-haptics`. The bootloader leaves the block enabled
  and tuned (Vmax 2.4 V, LRA period, brake); the driver only uses Qualcomm's
  direct-play sequence (clear faults, ignore SoundWire, amplitude, play with
  brake, wait for brake completion) and stops any effect after 5 s. Registers
  showed a clean play (power interface active, no faults); the owner felt short,
  medium and long pulses at normal strength. FIFO/pattern effects, closed-loop
  calibration and boost tuning from the PMIC's SDAM are not used.

- Experimental Bluetooth now starts on normal boot using the exact stock
  Ganges patch/NVM, independent votes on shared Wi-Fi rails and a 3 Mbaud UART.
  LE discovery found 27 nearby advertisers; BlueZ/mobile-shell scanning and
  three off/on cycles passed with Wi-Fi HTTPS. The complete Bluetooth stack
  was rebuilt with LE/RFCOMM/BNEP enabled. Startup validates hashes and retains
  a failure marker if interrupted. Startup now also patches the UART-side
  peripheral core as stock does, which gives working in-band sleep (October
  14). Pairing, accessory data/audio, range and wake from suspend remain
  pending; a private test address is used until the factory retrieval path
  is implemented. See [Bluetooth bring-up](bluetooth.md).

- The installed PCIe profile powers the stock-matched six Peach rails
  and enumerates Wi-Fi `17cb:110e` on a Gen1 x2 link. DWC internal MSI routing
  resolves the GIC ITS firmware-handshake timeout. Stock firmware reaches MHI
  mission mode and QMI capabilities, accepts the exact US board data, regulatory
  data, PHY/AUX firmware and QDSS configuration, and signals firmware ready.
  Stock calibration completes in about 8.4 seconds; an MHI restart retaining
  its RAM buffers allows station initialization. Passive scanning sees 2.4,
  5 and 6 GHz access points. 5 GHz WPA2, DHCP, DNS, HTTPS, reconnect and
  screen-off/wake traffic passed. A 32 MiB transfer each way verified both
  hashes at approximately 93/82 Mbps on the test path. Normal boot now starts
  Wi-Fi and reconnects the owner's saved network automatically. Startup
  explicitly creates the system bus before asynchronous hardware helpers.
  A fresh boot has only the expected out-of-tree module taint, with no kernel
  WARN/OOPS. Regulatory update timeouts remain, with the stock US domain intact.
  The firmware-only removal path now skips uninitialized data-path cleanup and
  powers down MHI even before CE initialization. Two firmware-ready/unload cycles
  passed without stale devices or new faults. Connected station removal also
  passed. Native startup verifies module/firmware hashes and skips a previous
  interrupted initialization. Factory MAC retrieval, 2.4/6 GHz association,
  AP mode and sustained reliability remain unvalidated; suspend to RAM and
  power save now work (entries above).
  See [wireless bring-up](wireless.md).

- Owner verified responsive desktop and power-key wake while unplugged. The
  local log captured 113 seconds with USB offline, one continuous boot ID,
  approximately 5 V after reconnection, and then battery status Charging.
  USB SSH reconnects. This validates transitions, not a full charging cycle.

- The installed compositor presents at approximately 120.7 fps after a normal
  boot (median interval 8,276 µs). Early notification after TE/address latch
  overlaps rendering with the current DMA, while both framebuffers stay held
  through hardware completion. The owner confirms significantly smoother
  interaction and slight flicker on portrait/landscape changes. Four rotations
  and three screen-off/wake cycles passed with zero transfer faults. The
  earlier 60 fps image remains saved for rollback. See [display timing](display-timing.md).

- The owner confirmed both volume indicators and power-key screen-off/wake
  with the CRT animation. Alert slider and suspend wake remain unvalidated.

- The PMK8550 RTC counter advanced by 110 seconds across the physical power
  cycle, matching host elapsed time. `rtc-clock.py` restores wall time at
  session startup from a native-root anchor; another normal reboot confirmed
  the correct date before desktop startup. Hardware RTC time, alarms and
  calibration partitions are unchanged. See [RTC setup](rtc.md).

- Probe 16: all eight cores enter CPU retention, with zero rejected entries.
  The final 10-second sample had 58–99% per-core retention residency. Cluster
  and APSS power collapse remain disabled; this is not suspend support.
- Probe 17: screen-off DMA selects a dedicated black buffer instead of the old
  boot image; enable/disable/enable passed with zero transfer failures. True
  panel power-down and optical validation remain pending.
- The CPH2655 battery profile exposes only verified read-only telemetry.
  Unreliable optional power/time/full-capacity fields and charge setters are
  excluded. USB telemetry works; a charging cycle has not been validated.
- Stock-matched ADSP FastRPC context 5, its IOMMU streams, dedicated remote
  heap and read-only HexagonRPC file service work. Probe 18 sampled 130
  accelerometer values (mean approximately -0.183, 0.184, 9.821 m/s²), 68 gyro
  values, 16 compass values and NEAR/FAR proximity states. Ambient light
  discovery fails. Controlled portrait and landscape measurements now establish
  the sensor-proxy mount matrix (-X, -Y, +Z). The owner confirmed the shared
  rotate button turns the desktop upright and preserves touch alignment.
  The optional sensor service starts automatically after the desktop; another
  normal boot verified accelerometer readiness and D-Bus availability.
  Auto-brightness and suspend/resume remain unavailable.

Evidence is private under `out/native-probe16`, `out/native-probe17`,
`out/native-persistent18` and `out/native-persistent19`. Sensor details are in
[the userspace notes](../adapter/userspace/hexagonrpc/README.md).

Probe 20's size-oriented, Qualcomm-only build uses an uncompressed kernel,
with DSP firmware loaded from the installed root. Its approximately 29 MB
payload fits below the stock AVB boundary. The installed revision has a correct
unsigned AVB hash, packaged with `pack-persistent.py --metadata unsigned`.
The separate stock VBMeta partition remains intact. Embedded files, executable
modes and 23 matching modules were checked. Artifacts and the resumption record
are in ignored `out/native-persistent20-usb` and `out/NATIVE-CHECKPOINT.json`.

## Verified stock baseline

- ADB authorized; identity CPH2655 / OP5D55L1 / SM8750, platform `sun`.
- OxygenOS `CPH2655_16.0.10.501(EX01)`, Android 16, security patch 2026-08-01.
- Linux `6.6.118-android15-8-g2e6b9c3812c5-ab15114928-4k`.
- Initial state: slot `_a`, bootloader locked, verified boot green. After the
  owner's unlock confirmation and factory reset, ADB confirms unlocked/orange.
- Region marker `US`, hardware project `23893`; model and installed OxygenOS
  build are unchanged by the unlock/reset.
- Thirteen full-resolution camera originals (60,496,792 bytes), including the
  owner's completed zoom sequence, copied and independently SHA256-verified
  against the phone. Pictures/thumbnails are also saved.
- 1,921,766,070 bytes of readable camera tuning/models, camera libraries and
  stock camera APK copied locally. Local SHA256 inventory retained.
- Stock kernel config and camera, input, sensor, display, battery, thermal,
  service and partition-name inventories saved. Some kernel, audio, module and
  firmware probes are partial because production Android denies access.
- Matching stock boot/init_boot/vendor_boot/recovery/DTBO and three VBMeta
  images have been reconstructed from official OTAs, with stock-key signature
  verification and all 64 intermediate/final partition hashes passing. See
  [recovery preparation](recovery.md) for provenance and exact final hashes.
- Rooted capture now preserves the live device tree, memory map, persist files,
  and 130 hash-verified raw partitions (3,275,976,704 bytes), including persist,
  modem NV and both slots’ boot/recovery/firmware. All eight active boot-related
  readbacks match their expected stock/patched image (zero padding accounted
  for on VBMeta). Stock super (13,329,498,112 bytes) is independently verified;
  both GPT copies on six UFS logical units pass CRC checks. This is not an
  atomic whole-device backup.

All raw evidence is under ignored `out/stock-*`. The host snapshots have UTC
timestamps; the phone's camera clock reports January 2026, so photo dates are
not bring-up dates. Use the host snapshot manifest for provenance.

Stock input enumerates touchpanel, alert slider, magnetic cover, fingerprint,
TOF8801, Qualcomm haptics, power and volume keys. Sensors include Bosch BMI26x,
TCS3720 proximity and front light, and TCS3449 rear light. These are stock
observations, not working Linux drivers.

## Next milestones and acceptance evidence

1. **Unlock and recovery:** unlock and matching stock boot images are verified.
   Exact stock init_boot restoration and return to Android are now tested.
   Calibration/radio NV and the stock super partition are preserved. Avoid firmware downgrades
   and boot-chain replacement; rollback compatibility remains unverified.
2. **First Linux boot:** native mainline RAM boot, USB root shell and timed
   return to Android are verified. All eight CPUs and six UFS logical units
   enumerate; eight read-only boot partition hashes match the saved baseline.
   Installed root and automatic desktop passed under a RAM-loaded kernel;
   standalone persistent boot remains pending. Device-specific boot images
   must remain separate from the Pixel and OnePlus 7 Pro.
3. **Desktop:** storage reads, native display, touch, Adreno acceleration and
   the shared shell. Require visible correctness and measured 120 Hz frame
   delivery, including repeated screen-off/wake and cold boot.
4. **Daily hardware:** Wi-Fi, Bluetooth, audio with speaker protection, sensors,
   keys, haptics, battery, charging and thermals. Validate unplugged suspend,
   wake sources and measured drain. Keep charging limits tied to stock evidence.
5. **Communications:** SIM registration, data, SMS, incoming/outgoing calls,
   audio routing, IMS and wake from sleep; GNSS cold/warm fixes. The owner will
   need to provide a test SIM/carrier when this phase is reached.
6. **Cameras and remaining hardware:** all four cameras, autofocus/OIS, exposure,
   color, video, zoom quality, fingerprint, NFC, IR, USB host/display output,
   wired/wireless fast charging and Android apps. Track unsupported functions
   explicitly; do not equate driver probe success with usable hardware.

Native mainline Linux is now RAM-tested with a working root shell over USB
ACM, all eight CPUs online, 15,218,088 KiB RAM, and no block filesystems mounted.
Probe 3 reports Linux 7.3.0-rc2-omarchy-oneplus13-probe3. Its three-minute timer
returned to Android: USB disconnected at 182.3 s, Android USB appeared at
196.3 s and boot completion was verified at 199.3 s. Probe 1 also returned on
its timer; probe 2 had a non-executable init packaging error and returned early.

Probe 5 verifies all six UFS logical units and eight active boot partition
hashes against Android backups after setting the block devices read-only.
Probe 6 provides USB Ethernet plus a root serial console. Its first display
test had no framebuffer device because DRM was configured as a module; the
owner still saw the retained fastboot screen. This is not visible Linux output.

The shared Arch/mobile rootfs was transferred over USB in 45.5 seconds,
SHA256-verified and extracted into RAM. SSH confirms Arch Linux ARM, systemd
262 binaries, and a tmpfs root under the native kernel (BusyBox remains PID1).
Hyprland reports its version when supplied the required XDG runtime directory;
this proves userspace execution, not a working compositor or visible desktop.

Probe 7 builds DRM/simpledrm into the kernel. The owner confirmed color bars
and corner markers, then the shared Omarchy desktop. Hyprland 0.56.2 uses
llvmpipe software rendering at 1440 x 3168, scale 3; its 60 Hz mode is a
simpledrm software mode, not a measured panel refresh rate. The current
`overlay/mobile` source and OnePlus RAM adapter were installed. Touch was absent in probe 7. Probe 8 adds a bounded native S3910 TouchComm v1
driver: controller identity/build match Android, application geometry is
14399 x 31679 with ten slots, and temporary coordinate reporting works. The
owner confirmed touchscreen interaction, with a very laggy software-rendered
desktop. A saved input trace contains nine contact starts and nine releases.
This establishes basic touch only; multitouch, edge accuracy, latency and
suspend/wake remain pending. Persistent boot, native panel
initialization, radio, camera and power management remain unvalidated.
Full Pixel parity and stock-quality 120x zoom are goals, not established support.

## Bootloader unlock checkpoint

The test began after backup. `adb reboot bootloader` succeeded.
Fastboot reported product `sun`, slot `a`, `unlocked: no`, and
`get_unlock_ability: 1`. `fastboot flashing unlock` returned OKAY, and the owner
was instructed to select **Unlock the bootloader** with volume keys and confirm
with Power. The device then disappeared from fastboot during the factory reset.

The owner completed setup and re-authorized ADB. Post-reset readings confirm
`ro.boot.flash.locked=0`, `ro.boot.vbmeta.device_state=unlocked` and
`ro.boot.verifiedbootstate=orange`. Slot A, CPH2655/OP5D55L1, kernel and full
OxygenOS build identifiers match the pre-reset capture. Region marker is `US`
and boot project is `23893`, distinct from the PJZ110/23821 community survey.
Raw evidence is saved locally in `out/post-unlock-getprop.txt` and
`out/post-unlock-state.json`.

The owner observed brief Chinese text and a progress bar during the reset. Its
exact content is unknown. The successful return to the same stock build and
US identity supplies no evidence of a region conversion or failed unlock.
Magisk-patched `init_boot_a` was flashed
and Android booted successfully. Magisk 30.7 is running and the separately
authorized ADB Shell grant provides `uid=0`. The first native Linux RAM probe now reaches userspace and USB ACM;
the root shell, eight CPU cores and timed Android return are verified.
The stock kernel, vendor boot, recovery and VBMeta remain unchanged.


## Adreno 830 RAM desktop checkpoint

Probe 10 adds Qualcomm's A830 kernel patch series, GPU clocks/IOMMU nodes,
the exact stock ZAP reservation, and captured stock GPU firmware. Render-only
MSM DRM needs `msm.separate_gpu_kms=1` alongside simpledrm. Eight active raw
boot partitions still hash-match the Android readback baseline.

Mesa 26.2.3 initially rejected the speed-bin-bearing revision-1 chip ID. An
isolated build extends its existing A830v2 entry with the standard wildcard
speed-bin match. Two hardware-only GLES shader tests returned the expected
RGBA 64,128,191,255 and no GL error; renderer is `Adreno (TM) 830`.
Hyprland/Aquamarine selected renderD128, and compositor/shell processes loaded
the isolated libraries. A desktop screenshot was captured. The owner confirmed
it is a huge improvement, though still less smooth than Android.

GPU OPPs are temporarily capped at 342 MHz. Display output remains inherited
1440 x 3168 simpledrm with an advertised 60 Hz mode, not validated physical
refresh. Native DSI/panel control and 120 Hz remain work in progress. Vulkan,
conformance, sustained load and suspend have not been validated. Temperature
readings around the first GPU test were 37–43 C; cooling behavior is unproven.

Loading the matching upstream CPUCP mailbox module succeeded: SCMI v2.0 from
Qualcomm firmware 0x20000 reports two performance domains. CPU frequency
scaling is present in probe 11, with powersave initially selected. After capping
the little cluster at 1,996,800 kHz and big cluster at 1,958,400 kHz, schedutil
was enabled. Frequency readings changed; controlled load/idle validation is
still pending. CPU idle remains disabled. Maximum observed TSENS reading in
this session was 51.3 C; this is not a battery or case temperature measurement.

## Display timing and recovery checkpoint

Probe 10 successfully rebooted directly into fastboot using upstream PMIC
reboot-mode support. Fastboot reported unlocked, product sun and slot a; a
subsequent normal reboot completed Android startup. No persistent boot image
was changed by this test.

Probe 11 read the panel's GPIO86 TE signal without changing its pinmux and
measured 120.848 rising edges/s. This measures panel timing, not rendered frames.
Hyprland initially advertised 60 Hz. A temporary custom modeline was accepted
at 119.838 Hz, but a bounded Wayland presentation test reported sequence zero
and completion intervals faster than the physical panel. Simpledrm's synthetic
completion is therefore unsuitable as evidence of synchronized 120 Hz delivery.
The test was volatile and has not been installed as a default.

A direct, unpowered display-register read then interrupted the RAM session;
Android boot completion was verified again. No register output or pstore was
retained, so the precise failing access/reset cause is unknown. That method was
retired. Future access must acquire the display power/clock resources first.

The exact stock AA569 panel has DSC 1.2, 10 bpc, source-side SPR and native 4:2:2
compression. Its hash-verified SPR filter XML and power-managed stock register
reads are saved under ignored `out/panel-survey/`. Upstream DPU lacks the SPR
stage and the DSI host currently forces RGB/pre-SCR parameters. Native takeover
must account for both; a higher advertised refresh alone does not solve this.

Probe 12's managed clock/power diagnostic successfully reads the inherited
DPU and verifies the physical-address display DMA bypass. The two VIG pipes
and SPR stages match the expected split-panel layout. Nevertheless, external
TE and internal frame-done events stopped after clock takeover; this is a
failed retained-display handoff, not native scanout support. The session
remained accessible over USB. A fresh RAM test will check clock registration
without temporarily parking its active roots.

A three-second core-6 load test in Arch confirms big-cluster schedutil changes
from 1,017,600 kHz to the 1,958,400 kHz cap and returns to 1,017,600 kHz when the
load ends. The little cluster remained at its cap during this test; no idle
claim is made for it. A first BusyBox-only attempt lacked `taskset` and is not
counted as load validation. CPU idle, energy use and thermal throttling remain
unvalidated.

Probe 13 preserves the AHB/ESC0/MDP clock roots at registration. External TE
remains approximately 120.8 Hz before/after DISPCC and powered diagnostic
binding. Real display interrupts counted 243 TE events and 122 PP0 completions
in 2.012 seconds. Thus the inherited display transport currently delivers
approximately 61 frames/s, even though TE is approximately 121 Hz. Native DMA
buffer flipping and increasing the transport cadence remain separate steps.


Probe 13's first DMA flip timed out after issuing CTL_START while automatic
refresh was active. The uncertain buffer was pinned until reboot; Android
recovery and a 100% battery at 31.2 C were verified. OnePlus's published SDE
command driver explicitly omits CTL_START in automatic-refresh mode.

Probe 13b omits that command and passes two independent new-buffer/restore
cycles, each with 128 real PP0 completions and both flush bits cleared. The
upstream sequence to disconnect TE, drain/disable automatic refresh, and
reconnect TE also passes. In on-demand mode, 120 alternating DMA transfers
completed in 999,415 microseconds with zero reported failures; the original
buffer and automatic refresh were restored. This establishes approximately
120 transfers/s for the retained panel configuration, not yet compositor or
optically verified 120 fps. The new CPU provisioning helper also ran successfully.

The native controls profile maps Power to PMK8550 PON, Volume Up to RESIN,
and Volume Down to PM8550 GPIO6, matching the captured stock DT. The profile
compiles; physical key-event and wake validation remains pending.

Stock PCI enumeration identifies Wi-Fi as 17cb:110e, using the peach firmware
family. The current upstream ath12k PCI table supports WCN7850 at 17cb:1107,
so that driver cannot simply be enabled under a WCN7850 assumption. Battery
and gauge telemetry are provided through OnePlus's ADSP PMIC GLINK protocol;
native ADSP and protocol compatibility must precede meaningful battery support.


Probe 14 registers the three native physical-key input devices and explicitly
enables the touchscreen's volatile reporting. Its 128 MiB CMA pool supports
four full-resolution framebuffers. All eight raw boot partition hashes still
match the baseline. The experimental `oneplus13-scanout` DRM driver switches
from simpledrm to on-demand DMA, preserves panel/DSI/DSC/SPR state, and pins
potentially active buffers on failure. It is deliberately not unloadable.

A ten-second DRM test completed 1,209 page flips (120.841/s), restored the
original framebuffer, and released its allocations, with zero driver failures.
Adreno rendered red, green and blue into display-owned DMA buffers; every
pixel matched in all three CPU/readback checks. The existing isolated Mesa
build's generic KMSRO path works without another Mesa patch.

Hyprland and the shared mobile shell started on DSI-1 at 1440 x 3168 @ 120 Hz,
using Adreno. A screenshot confirms rendered desktop content, but does not
verify the physical panel. Wayland presentation feedback has real sequence
numbers and hardware flags, with median 16,551 us between frames (about
60 fps). Thus 120 Hz modesetting/direct DRM works, while the tested compositor
workload still ran at 60 fps. The next driver version separates TE/vblank from
PP0 transfer completion, matching upstream DPU command-mode IRQ semantics.
Android recovery again succeeded; battery was 100% at 31.9 C.

All 58 ADSP firmware components (40,840,848 bytes) from the local capture now
independently hash-match fresh Android reads. ELF relocation metadata requires
exactly the captured 0x5080000 ADSP reservation; the upstream default is too
small. The optional DT-preparation path verifies both ADSP reservations and
phandles, rejects wrong sizes/references, and leaves GPU-only output byte-identical.
The experimental battery profile uses common read properties and deliberately
omits the incompatible charging-control properties. ADSP/battery runtime tests
are still pending.


Probe 15 starts the stock ADSP through the mainline PAS driver, with both
firmware reservations and all 58 components verified. The remote processor
reports running, PMIC GLINK binds, and the shared mobile battery service reads
100%, 29.2–29.4 C, good health and an online USB SDP connection. The protocol's
optional power/time/capacity fields include inconsistent or placeholder values;
the next profile exports only the useful common read-only telemetry. Charge
limits, fast charging, unplug/replug and full charge-cycle validation remain
pending. No charging-control setters are exposed.

QRTR discovery finds the SSC sensor service (400) on the ADSP. That establishes
transport availability, not yet sensor measurements. The native Power and both
Volume input devices remain present; physical-event tests still need the owner.

Continuous TE vblank is now separate from PP0 transfer completion. No DMA
failures were reported, but feedback-driven and low-latency Wayland test modes
both still measure a median 16,553 us between presented frames. Holding the GPU
at its existing 342 MHz cap and switching the compositor's render scheduler did
not change that result. Kernel scanout throughput and compositor throughput
therefore remain distinct validation items. Probe 16 tests CPU retention with
cluster and APSS collapse states removed from its device tree.
