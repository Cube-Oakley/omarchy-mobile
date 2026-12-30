# OnePlus 13 CPH2655 hardware support

Development results from October 2026 on CPH2655. Each row records the
scope of a particular test. Later findings in the [camera guide](camera.md),
[power notes](power.md) and [voice tests](voice-calls.md) take precedence.
The [device overview](../README.md) covers dependencies and limitations.

The inventory was checked against [OnePlus's US specifications](https://www.oneplus.com/us/13/specs)
and this handset's captured device tree, stock inventories and live Linux
devices. Regional specifications matter: use CPH2655 firmware and calibration.

## Inventory and acceptance

“Verified” means the stated test passed; it does not imply every operating
mode works. Most evidence below predates this checklist and is linked from
the component documentation. Do not count an advertised feature as verified.

| Hardware / feature | Evidence and current limit | Remaining acceptance |
| --- | --- | --- |
| Snapdragon 8 Elite, Adreno 830, RAM, UFS | Native desktop boots; eight CPUs at full clocks when cool (skin guard), GPU up to 1.1 GHz since image 78, native filesystem operate. Image 76 fixes the observed UFS management/scaling deadlock; concurrent descriptor reads, frequency transitions and verified writes passed on RAM and installed boots | GPU/video concurrency and recovery; longer and GPU-heavy thermal runs (October 15: eight minutes of all-core CPU load ran without a reset: the skin guard stepped from level 0 to 5 between 40 and 46.5 C of skin and then held it at 45-46.5 C, junctions ~91 C at full clocks settling to 65-75 C at 1.4-1.8 GHz, battery 25 to 35 C; five minutes of a 4K GL shader with readback, `scripts/thermal/gpu-sustain.sh`, held the GPU at 1.1 GHz and 48-53 C, the guard capping it at 832 MHz at level 3 with 43 C of skin, and the desktop stayed up). **GPU lockups: solved October 15, not a GPU fault.** The "lockups under a second GL client" were msm's per-submit time limit. On the A830 `a8xx_progress()` is a stub that always reports progress (GX may be power-collapsed, so the CP registers cannot be read safely), so a submit whose fence does not advance within four hangcheck periods (4 x 250 ms) is killed. Unpaced `gltestsrc ! gldownload` piles tens of thousands of full-screen draws into one submit (about 1550 IB2 chunks), so those submits ran for seconds and were killed. Several clients made it worse: the first ran fine with gaps the readback left. With `hangcheck_period_ms` at 20 s nothing was killed and the work drained. Realistic load is clean at the default limit: 4 and 8 GL clients at 60 fps (1080p mandelbrot, one submit per frame) beside the desktop ran 3600 and 2700 frames each with no frame gap over 0.2 s and no hangcheck (`scripts/thermal/gpu-clients.sh`; the installed image too). A hang dump added to a test kernel (CP fetch position per pipe and the command words around it; `out/linux-op13-gputest`) showed BR mid-way through an ordinary draw run after BV had finished, which fits. The earlier suspects (IFPC, preemption, the page-table switch, perf counters, clocks, firmware: linux-firmware's SQE 0x77 instead of stock's 0x81 too, shader preambles, LRZ) all changed nothing, because nothing was hung. A GPU reset still aborts the compositor (Hyprland asks for lose-on-reset contexts and asserts), and the screen used to stay black until a reboot: `scripts/desktop-watchdog.sh` (started by the session) now starts the desktop and the shell again, the shell keeping its lock state; a test abort was back on the home screen in 8 s. After three restarts within five minutes it starts with CPU rendering. Android rendering on the GPU did hang it for real, through the vendor image's Mesa 26.0.8 (a placeholder A830 entry); with Mesa 26.2.3 built for Android it renders on the GPU cleanly ([Waydroid](waydroid.md)). Hardware H.264 decode of a 4K clip runs at 229 fps alone and 178 fps beside the GPU load |
| QHD+ LTPO display, 1–120 Hz, brightness, HDR/color | Owner confirmed normal display and touch; mainline display and screen power control installed; adaptive refresh (panel ADFR) drops an idle screen to 1 Hz and returns to 120 Hz on the next frame, and the always-on display refreshes at 1 Hz (stock's ultra-low-power AOD), measured on the panel's test TE | Owner flicker check, power saving unplugged, low brightness, HDR/10-bit/color calibration, remove DSI clock warnings |
| Touchscreen | Owner-tested coordinates, rotation and repeated fingerprint-area presses | Multitouch, gestures, wake and wet/glove modes where supported |
| Ultrasonic fingerprint | Enrolled and matched through Goodix. Rejected a different finger. Enrollment survived service and phone restarts. [First PIN enrollment](fingerprint-plan.md) was retested on October 19. | PIN after reboot, lockout and suspend |
| Power/volume keys, alert slider | Native input devices; slider currently reads Silent | All physical positions and key combinations; user test |
| Haptics | Native driver and shell startup installed | Strength/patterns and subjective confirmation |
| Accelerometer | Real SSC samples and owner-tested rotation | Resume and continuous operation |
| Gyroscope | Real SSC samples received | Axes, rates, camera stabilization integration |
| Compass | Real SSC samples received | Orientation/calibration and app integration |
| Proximity | TCS3720 `proximity` exposed through iio-sensor-proxy (reports FAR at rest) for the shell's in-call screen blanking | Owner cover test; in-call blanking/wake and false-positive behavior |
| Ambient light | Front TCS3720 `wise_rgb` lux (index 9) exposed through iio-sensor-proxy (libssc `0002`, `LIBSSC_LIGHT_DATA_TYPE`/`INDEX`); the shell's automatic brightness runs on it with the panel's own light measured and discounted (about 82 lux × share^1.45 at a 34 lux desk) | Owner check: covering/lighting the sensor moves brightness; content-dependent compensation (stock uses display colour data) |
| Color temperature / spectral sensing | Rear TCS3449 RGB, flicker and spectral SSC endpoints enumerated | Real RGB, flicker and spectral samples received; finish interpretation and camera/display use |
| Hall sensing | Alert-slider Hall device works at its present position; separate MXM1120 identity and repeated/concurrent raw IIO measurements passed on installed image 70 | Physical cover detection/events, calibrated units and all slider positions |
| Optical image stabilization | Stock sensor configuration identifies DSP-managed DW9828C main and AKM7322C tele controllers; SSC exposes ois_system and ois_system_gyro | Reconstruct channel protocol and original calibration handling before enabling; stabilization and motion tests remain unverified |
| Laser focus | TOF8801 ID 0x07/rev3 verified; stock RAM firmware and original factory calibration loaded; bounded ranging produced 81 high-confidence reports on installed image 71, with on-demand sampling, power deadline and plugged-in suspend cleanup verified | Known-distance/clock-trim verification, application/AF integration and unplugged power management |
| Barometer | Bosch BMP5 discovered through SSC; real pressure samples around 1018.8 hPa | Application exposure, calibration/rate/resume checks |
| Step counter | The sensor hub's pedometer (OPLUS, `pedometer` data type) counts by itself: `adapter/sensors/op13-pedometer.c` reads its running total with no-wakeup delivery (libssc `0003`), and `oneplus13-steps.py` offers the Pixel's `org.omarchy.Mobile.Steps` object under its own name, writing steps per minute to `steps.db` for Settings > Activity (`scripts/install-steps.sh`, October 15). Enabling, reading (0 at rest) and disabling tested; counting on foot is for the owner to check |
| Main LYT-808, tele LYT-600, ultrawide S5KJN5, front IMX615 | [Camera guide](camera.md) covers the two builds. Stock CamX HAL preview and capture worked across all four lenses. The APS path produced multi-frame photos, Night, gain maps and AI-assisted 120× results in specific tests. Camera clock votes fixed a suspend/display-off fault. | Quality at long zoom, seamless lens changes, sustained use and stock feature parity |
| Rear autofocus / OIS; 3× tele | Stock's HAL runs autofocus (continuous and tap to focus; it reports focused states in every session) and switches lenses with the zoom ratio itself; OIS is left to the HAL and the sensor hub | Focus accuracy across distances, OIS verification in motion with the owner |
| Camera flash / torch | The HAL drives the LED through camera.ko's flash triggers (pre-flash metering, auto/on/off for photos, torch for video), October 15 | Owner check of flash exposure |
| Camera video / stabilization | [Recording tests](camera.md) covered 1080p and 4K at 30/60 fps, 8K HEVC at 30 fps and short clips at 120, 240 and 480 fps. The early GPU and encoder issues did not recur in 90 high-speed and 20 dual-view repeats. | Handheld stabilization, HDR video, sustained recording and recovery after errors |
| Stereo speakers, earpiece, microphones | Owner confirmed both speaker channels; multimedia PCMs and PipeWire coexist with cameras. Image 72 fixes AMIC5 bias; AMIC1/3/4/5 carry signal and independent AMIC1/5 capture passed | Physical microphone locations, receiver acoustics, stock channel order and gain calibration |
| DSP voice, echo/noise suppression | Calibrated two-microphone TX and device RX profiles installed; three-minute local run, live mute/volume/profile switching and stable amplifier clocks passed; teardown releases calibration and restores microphone audio. Raw amplifier feedback captures the known tone on both channels; installed stock Awinic RX/VI plus dynamically loaded NLC accepts factory calibration and passes startup/playback/status/route lifecycle checks | Audible loopback, actual echo/noise quality, owner-approved real call, effective speaker limiting/live feedback convergence and long-call stability |
| Video acceleration / media formats | Iris starts automatically; H.264/HEVC encode passed, including thirty 8K HEVC frames; HEVC Main10 4K, Main 8K, and HEVC/VP9/AV1 720p decode match software output; Camera engine MP4/microphone recording passed on all four sensors | Sustained concurrency/realtime rates, 10-bit encoding, HDR output, additional profiles and playback applications |
| Cellular, dual SIM, eSIM, calls | Slot-1 USIM provisioning, LTE/5G registration, HTTPS over mobile data, outgoing SMS, incoming SMS and MMS (picture fetched over cellular, owner-tested October 15); VoLTE calls with two-way audio through the earpiece and microphone (owner-verified October 15, stock-shaped DSP graphs) | Speakerphone uplink, incoming calls end to end, incoming SMS/MMS, sustained data/IMS recovery, SIM switching/eSIM |
| Wi-Fi 7 radio, hotspot | 2.4/5/6 GHz scans; 5 GHz association, transfers and reboot reconnect passed; 2.4 GHz hotspot shares mobile data (WPA2/WPA3, DHCP, 48-70 Mbit/s to a laptop) | 5 GHz hotspot (firmware passes up no client frames), hotspot beside a Wi-Fi connection, USB tethering, wake on packet, MLO/widths and throughput |
| Bluetooth 5.4 | Controller and LE scanning; wake on an allowed advertiser verified October 19; wake-enabled LE connection retained through deep suspend during a proximity unlock test (UART wake IRQ 197); car audio October 21: auto-connect to a sleeping phone, the link kept through sleep, play state, progress, titles and album art on the car's screen (owner-verified) | HFP calls (the car sees no service), LE audio; retained-link loss outside radio range and long-term battery cost |
| GPS/Galileo positioning | Indoor fix, NMEA socket and GeoClue D-Bus fix passed; engine lock restored after use; locations not logged | Interactive app permission prompts, satellite reporting, assistance and resume |
| NFC | Native NCI initialization, repeated power cycles and discovery commands passed on installed image 69; neard and Settings adapter installed | Physical tag/NDEF read and write, RF calibration, notifications, emulation and other higher-level use |
| Infrared transmitter | Timed NEC transmission through LIRC passed; the Remote app (October 16) sends Samsung, LG/Vizio (NEC), Sony (SIRC) and Philips (RC5) TV codes, built as raw frames and sent through `ir-ctl` (all four accepted by the transmitter) | A TV that reacts (optical confirmation), more brands |
| USB-C, USB 3.2, earphones | USB2 recovery Ethernet/serial stable after profile correction | SuperSpeed, host/OTG, storage, USB audio, role switching and any stock-supported display output |
| Dual-cell battery, wired/wireless charging | Read-only telemetry and unplug/replug transitions passed. Charge limit (Settings > Battery, October 15): OPLUS's firmware stops charging through its own vote rather than Qualcomm's charge-limit message, so it is not sent; the USB guard (`adapter/thermal/oneplus13-usbtemp-guard.py`, owner of the input limit) drops the input to a 50 mA trickle at the limit (the firmware's smallest resumable step: below it reads 0, and an explicit 0 latches the input off until a replug) and restores it 2 % below; `battery.py` finds the guard's `charge_control_end_threshold` in `/run/omarchy-mobile/charge-limit/`. Tested: 95 % at 100 % held (500 to 50 mA), 100 % released | Full charge cycle, negotiated charging modes, wireless/reverse modes, current/thermal policy |
| RTC, watchdog, thermal sensors | RTC restoration and watchdog installed; RTC alarms wake the phone from suspend (minute ticks, timed checks) and are named as the wake (`pm8xxx_rtc_alarm`, test107); CPU junction limits are the CPU firmware's (SCMI; held ~90 C at ~2.4 GHz under all-core load, 1.1-1.4 A at 4.27 V); GPU devfreq trip at 105 C; `adapter/thermal/oneplus13-skin-guard.py` applies stock's OPLUS CPU/GPU level tables from 40 C of skin estimate (the PMIC skin thermistor `pm8550_skin_therm` since image 78) and lifts the boot-time 2.0 GHz CPU cap | Long sustained-load and charging runs; use the PMIH0108 connector/coil/MOSFET thermistors (readable since October 15, ADC5 Gen4 `kernel/thermal/0001`) in a charging thermal policy: `adapter/thermal/oneplus13-usbtemp-guard.py` (stock's usbtemp v2 bands: connector 57/69 C against the battery, or a fast 3 C rise; it stops the input until replug) runs from `start-native-thermal.sh` since October 15 (owner-approved). That script also swaps in the audio package's verified `qcom_battmgr` with the writable input limit (`kernel/power/0002`): the kernel's built-in initramfs loads an older build without it. A trip stops the input until replug; not triggered for real yet |
| Low-power operation | Screen-off suspend and wake worked with conservative DDR settings, including retained wireless links. | [Experimental deep sleep](power.md) caused resets and modem crashes. Keep the DDR floor while testing other changes. |

See [status](status.md), [fingerprint](fingerprint-plan.md),
[audio](audio.md), [voice](voice-calls.md), [cameras](camera-plan.md),
[video](video.md), [controls](controls.md), [wireless](wireless.md),
[Bluetooth](bluetooth.md), [GNSS](gnss.md), and [power](power.md).

## SSC sensor details from this firmware

Full SUID enumeration now returns 95 physical and virtual endpoints, including
the CHRE shim loaded by the persistent native FastRPC service (previously 94).
An enumerated CHRE endpoint does not establish nanoapp support. Actual
measurement streams passed for BMP5 pressure/temperature, TCS3720 `wise_rgb`,
and TCS3449 `ambient_light_rear`, `rgb_rear`, `flicker_rear`, `spectral_rear`.
These vendor streams use `sns_std_sensor.proto`; the 16-float front RGB
payload is not the standard single-lux event expected by libssc's light class.

Inspection of this handset's stock `sensors.qsh.so` shows
`oplus_ambient_light::handle_oplus_wise_rgb_event` takes raw lux from array
index 9 and CCT/R/G/B/clear from indices 0–4. It then applies display/color
compensation and filtering for the under-display sensor. Index 11 selects
that compensation path. Simply treating index 0 as lux would report color
temperature as ambient brightness. The later integration uses the raw lux channel described in the table.

The private libssc property-type fix and build instructions are in
`adapter/userspace/libssc`. Sensor-proxy loaded the corrected library after
reboot. Raw sample logs, inventory and stock binary analysis remain ignored
under `out/sensors-survey`. The installed native listener also supplies the
previously omitted registry version/index and preserves stock config timestamps.
Its accelerometer calibration event matches the original nonzero bias; the
earlier incomplete registry produced zeros. All 748 captured registry files
remain intact; firmware updates are confined to a disposable RAM copy.
See [FastRPC](../adapter/userspace/fastrpc/README.md) for the package and evidence.

## Further hardware checks

- Exercise PIN unlock after a restart and verify lockout behavior.
- Check call quality over multiple networks and audio routes. Use only
  consenting recipients and test lines.
- Move keys/slider/cover, provide a recognizable camera scene, cover proximity
  and light sensors, and check IR/flash/haptic output.
- Exercise Bluetooth accessories, NFC tags, USB accessories and wireless/fast
  charging equipment when available.

Factory calibration, modem NV and boot recovery artifacts must remain intact.
Passing a short probe is insufficient to mark stock-equivalent support.
