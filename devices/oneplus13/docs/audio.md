# Audio — October 12, 2026

Speakers and the main microphone work through the stock ADSP firmware's
AudioReach framework, the mainline SM8750 audio drivers and PipeWire. The
current installed image and recovery checkpoints are recorded in
[status](status.md).

## October 14: opt-in Awinic speaker and VI processing

The installed private audio package now loads the stock Awinic preprocessing,
speaker-protection and VI-feedback modules as a combined BE18 graph. This is
an experimental processing path: DSP setup and stream lifecycle work, but
live feedback convergence, limiting effectiveness and acoustic quality have
not been established. The stock NLC dynamic module now runs in the newer full-chain trial below.
The private native DSP file service and explicit context routing are
documented in [FastRPC](../adapter/userspace/fastrpc/README.md).
Amplifier gain remains at the existing conservative setting.

`kernel/audio/0007-opt-in-speaker-protection.patch` integrates
`q6apm-speaker.[ch]` and the updated `q6apm-voice.[ch]`; copy those four source
files into `sound/soc/qcom/qdsp6` after the preceding audio patches, then build
all modules. The graph structure changes also require rebuilding/deploying
`q6apm-dai`, `q6apm-lpass-dais`, `q6prm` and `snd-soc-sc8280xp` together with
`snd-q6apm`. Stock receiver mode bypasses this graph, matching the handset's
ACDB topology. BE19 raw capture is refused while this opt-in path owns VI.

`scripts/audio/speaker-bundle.py RX_DUMP VI_DUMP FACTORY_PARAMETERS OUTPUT`
combines private stock ACDB dumps and `speaker-calibration.py` output. It
retains the native DAPM/voice endpoint IDs, both stock containers and the
speaker-to-VI control link. The installed 25,480-byte bundle has SHA256
`a147b52fb0669017b2d8616d51d7e64ac38dc42d37e4596fee35cf5cb20f9697`.
The clean generator reproduces it byte-for-byte. No factory calibration
files or NV storage are modified; no calibration/noise procedure is run.

The initial 24 KiB in-band SET_CFG exceeded GLINK's available transport
buffer. Setup now uses mapped coherent DMA in the native front-end context,
checks per-parameter DSP errors, closes both subgraphs before unmapping and
retains uncertain allocations until reboot. Failed graph commands prevent
further protected opens. Root-only `speaker_status` serializes stock status
queries against configuration and graph teardown.

Normal image-76 boot `run-005` passed an eight-second
silent stream and 100 concurrent status reads spanning shutdown (88 active,
12 idle), while a duplicate VI capture was correctly refused. Handset →
speaker → handset switching, mute/unmute and subsequent microphone capture
passed (153,600 frames, RMS 413.86). The preceding telemetry build also
passed a quiet eight-second 997 Hz tone with both amplifier SYSST registers
at `0x0311`. DSP status returned the loaded Q12 calibration and unchanged
25-degree defaults; these are not evidence of measured temperature or
feedback convergence. Private logs are in `out/audio-survey/speaker-protection`.

Startup requires `/opt/oneplus13-audio/speaker-protection-enabled` containing
`cph2655-speaker-v1`, plus the manifest-verified private firmware. Removing
that marker and rebooting disables this experiment. Exact previous modules,
manifest and startup script are in `/root/op13-dev/speaker-protection/before`;
a full rollback must restore all five modules listed above and run depmod.

## October 14: full speaker chain with dynamic NLC

Audio patch `0008` handles AMDB registration responses. The updated speaker
loader accepts flag bit 0 in its bundle header, registering the stock generic
CAPIv3 NLC module `0x11000000` before graph construction. `speaker-bundle.py
--nlc` inserts instance `0x4308` between speaker protection and the native
I2S sink, including its original four ACDB parameter records. Its 26,488-byte
output reproduces the tested bundle exactly, SHA256
`884e09076155cc887242141502a42f970c09dd2d35e9eef79d62f75d0932e499`.
The default generator still reproduces the baseline bundle byte-for-byte.

The `cph2655-speaker-nlc-v1` marker makes audio startup require the read-only
native audio DSP file service before loading the sound card. It reports
readiness after listener registration, runs once per boot and uses a separate
FastRPC memory context from sensors. This requires image 77's DT and matching
FastRPC module. Recovery to image 76 must restore the baseline speaker
marker and firmware; exact files are backed up under
`/root/op13-dev/fastrpc-native/before`.

The isolated loader test served `nlc_bgth_v1_5.so` through
`apps_std_fopen_with_env_fd`, including successful shared-buffer map and
close/unmap. AMDB registration and graph lifecycle returned success.
RAM boot `run-006` then passed automatic service
startup, 100 status reads across playback shutdown, duplicate-VI refusal,
handset/speaker voice transitions and ordinary microphone restoration
(153,600 frames, RMS 431.14). Front and ultrawide captures each returned
30 frames. Acoustic acceptance, actual echo suppression, live thermal
convergence and effective limiting remain unverified.

Normal installed image-77 boot
`run-003` reproduced readiness and NLC library
loads, voice profile switching, fingerprint enrollment state, microphone
capture (151,200 frames, RMS 436.33) and front/ultrawide captures. The full
boot image readback and both GPT success markers passed. The production
module hashes are `ae1e00646b5475e0ae25506e093622178908cd4b5ca621a76a22cc8249523130`
(`snd-q6apm`) and `10536d40c42daaf0c448976d5777fe78827ae1dde36cc21a2f2b4a90df5d350a`
(`fastrpc`).

## October 14: raw amplifier feedback

Image `native-persistent75-feedback` adds the missing secondary MI2S capture
link, with its shared bit clock. Audio patch `0006` allows full-width S32_LE
capture through the AudioReach front end. The optional
`OnePlus-13-voice-feedback.m4` topology adds MultiMedia7 at 48 kHz, two
32-bit channels, leaving the existing voice and multimedia graphs intact.
The backend uses SD0: the stock ACDB tagged endpoint configuration confirms
interface index 1, SD-line value 1 and internal word-select. `acdb-dump tag`
now exposes these read-only tagged parameters.

A three-second capture during a very quiet 997 Hz multimedia tone produced
144,000 frames per channel. Both channels contain the tone, with over 99.5%
of AC power within 3 Hz in the analyzed segment, and both amplifiers reported
SYSST `0x0311`. A separate silent check confirmed closing feedback capture
leaves playback clocks running (`0x0211`). Silence-gated/muted captures
returned zeros, so those alone are not signal evidence. The raw feedback
format still needs its exact voltage/current ordering and scale confirmed.
No protection algorithm or calibration-write procedure is enabled by this
capture topology.

The exact previous module/topology/manifest are backed up on-device under
`/root/op13-dev/speaker-feedback/before`; private samples and analysis are in
`out/audio-survey/speaker-feedback-validation`. Restoring image 74 should
also restore those audio files and run depmod. Its camera module stays at
CAMSS `0047`. The receive-processing package described in
[voice](voice-calls.md) remains installed.

## October 14: original speaker-calibration encoding recovered

The captured stock persist archive contains both original twenty-byte
`media/aw_cali.bin` and `media/aw_cali_f0.bin` files. Their hashes match the
capture manifest. The matching [OnePlus v1.13.0 driver](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750/blob/d50b305f7da9e14715a25120a4ac7b1a4b8b97c3/vendor/oplus/kernel/audio/codecs/aw882xx_v1.13.0/aw882xx_calib.c)
reads ten decimal bytes per amplifier channel. Resistance is in milliohms;
resonance is in Hz. The native amplifier's EFRH2 low byte supplies a signed
voltage-sense offset, multiplied by two.

`scripts/audio/speaker-calibration.py` reads these originals and explicit
EFRH2 snapshots to produce private APM parameters for the stock speaker
module. It neither runs calibration nor sends DSP commands. The resistance/
resonance array uses parameter `0x10013d4d`, with six words per channel:
channel index, resistance Q12 ohms, resonance Q12 Hz and three reserved zeros.
Voltage offsets use `0x10013d37` with the vendor v1 message envelope,
command 31 and a byte-sum checksum. Output creation is exclusive and cannot
replace a factory input.

Host emulation of the captured `libar-pal.so` payload builders produced
byte-identical results for the original calibration, signed offset limits
and fractional resistance conversion. The stock library SHA256 is
`ce9e8808b4ae05569e2addfece44179323f20e44023e9a8bbf9289f3b88745c4`;
private evidence and generated parameters are in `out/audio-survey/awinic`.
No factory files or registers were written. These parameters are now used
by the opt-in RX/VI graph described above; encoding alone does not establish
protection effectiveness.

## Hardware

| Part | Connection | Notes |
| --- | --- | --- |
| WCD9395 codec | SoundWire RX (unique ID 4) and TX (ID 3), reset TLMM101 | Wired as on the SM8750 MTP: L15B, BOB1, L2I supplies; mic bias 2.7 V as stock |
| Microphones | WCD9395 AMIC1/5 share bias 1; AMIC3/4 use bias 4/3 | All four carry signal with AMIC5's missing bias dependency restored. AMIC2 is not an accepted internal mic; UCM uses AMIC1 |
| Amps | 2 × Awinic AW88461 (product 0x2308), I2C hub 4 at 0x34/0x35 | 0x34 channel 0 = top/earpiece, 0x35 channel 1 = bottom speaker (heard) |
| I2S | Secondary MI2S: TLMM121 BCLK, 123 WS, 122 data to amps, 124 amp feedback | 48 kHz, 32-bit slots, 64fs, as stock (`MI2S-LPAIF-RX-SECONDARY`) |

## Software pieces

October 14 follow-up: the captured stock tree explicitly connects AMIC5 to
MIC BIAS1, but the native tree omitted that route. With the corrected tree
in installed image 72, AMIC5 produces a live signal and the bias follows selection.
AMIC1 and AMIC5 also capture simultaneously through ADC1 and ADC2 at 48 kHz,
with independent left/right samples. The earlier "AMIC5 unpopulated" inference
was wrong. Physical microphone locations, channel order for stock ECNS and
acoustic calibration still need verification.

The standalone capture failure was separately traced to AudioReach's mixer
connection handling: switching an unused VA input off erased the selected
TX codec-DMA input. Re-selecting TX restored capture. Patch `audio/0005`
only clears the connection when the disabled control actually owns it.
This matters when restoring routes after a call as well as for diagnostics.
The patched module passed the original failing ALSA sequence without a
workaround, a ten-second local voice run and microphone capture afterward.

- Kernel tree `out/linux-op13`: reflink of the 7.3-rc2 tree with
  `kernel/audio.config` and `kernel/bluetooth.config` merged (modules only;
  the added built-in options are ALSA/Bluetooth feature flags) and three patches:
  - `kernel/audio/0001`: new `aw88461` codec driver (by a subagent, reviewed).
    It loads the stock `aw882xx_acf.bin` profile file, keeps the amp muted and
    powered down until a stream, never exceeds the profile's own volume, and
    starts the amp from a work item: on AudioReach the I2S clocks only run once
    the graph starts, after DAPM power-up.
  - `kernel/audio/0002`: an `oneplus,cph2655-sndcard` entry in the sc8280xp
    machine driver: LPASS provides BCLK (no MCLK pin), amps as clock consumers,
    MI2S back ends forced to S32_LE.
  - `kernel/audio/0003`: log non-zero DSP write-buffer status (diagnostic).
- Device tree: `kernel/sm8750-oneplus13-audio.dts` (WCD9395, SoundWire, mic
  dai-link) and `kernel/sm8750-oneplus13-speakers.dts` (I2C hub wrapper and
  bus, amps, I2S pins, the `dai@12` bit clock `LPASS_CLK_ID_SEC_MI2S_IBIT`,
  speaker dai-link). Bluetooth moved into the base tree in
  `kernel/sm8750-oneplus13-bluetooth.dts` because any DT change renumbers the
  phandles the old runtime overlay checked.
- Topology `audio/OnePlus-13.m4` (Linaro's audioreach-topology on the include
  path), installed as `qcom/sm8750/OnePlus-13-tplg.bin`.
- UCM `audio/ucm2/` (`conf.d/sm8750/OnePlus-13.conf`, `OnePlus/OnePlus-13/HiFi.conf`):
  Speaker on PCM 0, Mic on PCM 2 (stereo, both channels from AMIC1).
- Package `/opt/oneplus13-audio`: a private module tree loaded with
  `modprobe -d` (udev never autoloads it, so it cannot race the separately
  packaged Wi-Fi/Bluetooth builds), firmware links for the kernel loader, and a
  manifest. `scripts/start-native-audio.sh` loads it; the session then starts
  PipeWire, WirePlumber and pipewire-pulse as root.

## Three traps found on the way

1. **The data line is the DSP's SD1.** With `SD_LINE_IDX_I2S_SD0` the
   interface runs (BCLK and WS toggle, the amps' PLL locks) but TLMM122 stays
   low and the amps' voltage/current sense read zero. With `SD1` the amps
   switch and their sense registers follow the signal.
2. **The I2S device subgraph needs a format converter.** The kernel gives the
   stream graph the front end's format (16-bit). Linaro's codec-DMA device
   subgraph has an MFC; the I2S one does not, so a 32-bit endpoint was fed
   mismatched data and the stream ran at twice real time. Our
   `audio/audioreach/subgraph-device-i2s-mfc-playback.m4` adds the MFC.
3. **The bit clock is only enabled if the DT declares it** on a `dai@<id>`
   child of `q6apmbedai`; and the I2C hub's parent wrapper
   (`i2c_master_hub_0`) is disabled by default.

`scripts/start-native-audio.sh` also loads `i2c-qcom-geni` (a module here).

## Verified

- Microphone capture through PipeWire, both channels, live signal.
- Left/right test tones: left from the top earpiece, right from the bottom
  speaker; owner confirmed both, clean.
- Chime through PipeWire at 100 % sink volume: clearly audible, somewhat
  below stock maximum. Normal boot autostart, slot A marked successful.

## Loudness (October 13)

- The amps were 12 dB under the stock profile, not the intended 6: UCM's
  `BootSequence` (959 of 1023, 0.094 dB steps) never runs under PipeWire, so
  the driver's default stood. `start-native-audio.sh` now sets 959 itself.
- `audio/pipewire/filter-chain.conf.d/60-oneplus13-speaker-loudness.conf`, as
  on the Pixel: a smart filter in front of the speaker sink only, 150 Hz
  high-pass and a lookahead limiter with 6 dB more gain and a -1 dBFS ceiling
  (`swh-plugins`, installed from verified packages). Average loudness goes
  up; peaks, and so the amps' output, stay at the 6 dB-under level. The
  session starts `pipewire -c filter-chain.conf` after PipeWire.
- Owner: "much louder, clean".

## WirePlumber and the stock camera (October 15)

- With stock's camera modules loaded (`kernel/camera-stock`), the microphone
  recorded nothing through PipeWire: `pw-record` wrote a 44-byte WAV, while
  `arecord` on the PCM worked. WirePlumber had queued the new stream's
  node-added event and never handled it, after its V4L2 monitor probed the
  camera stack's `cam-req-mgr` and `cam_sync` video nodes. No new stream
  linked, playback included.
- `audio/wireplumber/wireplumber.conf.d/60-oneplus13-no-v4l2.conf`, installed
  to `/etc/wireplumber/wireplumber.conf.d/`, turns that monitor off. Nothing
  here takes cameras through PipeWire. After a WirePlumber restart the
  microphone records, and video recording has sound again.

## Limits and next steps

- October 14 review: the camera tree's unused CCI1 master 1 claimed GPIO164,
  which is the bottom amplifier reset. Its `-EINVAL` probe failure prevented
  the whole sound card from appearing. RAM image 68 releases GPIO111/164 and
  disables the unused bus. Both amplifiers, all four multimedia PCMs,
  PipeWire speakers/microphone and four cameras now coexist; microphone
  capture contains signal. This restores multimedia audio, not call audio.
- The experimental stock Awinic graph now runs with original per-phone
  calibration. Effective limiting and live feedback convergence remain
  unverified. Stock NLC loading now works in the full-chain profile. The amps stay
  6 dB under the stock profile.
- Native voice now has calibrated TX/RX profiles and a digital RX echo
  reference; see [voice](voice-calls.md). Raw amp feedback on TLMM124 works
  and is connected to the opt-in stock processing described above.
- USB-C headsets (WCD9395 USB-SS mux, MBHC), Bluetooth audio (needs pairing).
- Reloading the sound card without a reboot leaves the ADSP's buffer mappings
  broken; reboot to retry.
