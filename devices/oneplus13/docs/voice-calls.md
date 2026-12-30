# Voice call audio

## October 15: two-way calls work

**Uplink works.** A call to the owner through the normal phone path
(`omarchy-mobile-phone dial`, `call-audio`) carried both directions, checked
by the owner with one phone at each ear, and stayed up until hung up (the
old no-uplink calls dropped about 20 s after answer). The missing piece was
two media formats stock's PAL sets on the RX graph.

### Ground truth from stock

The owner allowed a stock OxygenOS run on this project phone. RAM-booting
stock's `boot` no longer works with Linux in `boot_a` (the bootloader returns
to its menu, or boots `boot_a`), so the native root was backed up (8.8 GB,
see [recovery](recovery.md)), stock's exact `boot` flashed to `boot_a`, and
stock reformatted userdata on first boot (its recovery asked first).
`init_boot_a` still held the Magisk image from October 11, so stock came up
rooted. Captured over four calls (`scripts/audio/stock-capture`, private
output in `out/stock-call-capture-20261014`); then image 78 went back to
`boot_a` and the root was restored and verified (below). Stock's microphone
path works on this phone and network: the owner heard the echo line return
their voice.

The stock audio HAL sends (strace of `audiohalservice.qti` on
`/dev/aud_pasthru_adsp`, out-of-band payloads from its dma-bufs):

- Graph opens, calibration SET_CFGs and all six persistent tables for the
  handset GKVs are byte for byte our GSL replay's, except one: TX's third
  table, VCPM's configuration of subgraph 0xB1 (param 0x08001163), where
  stock has one calibration entry per sample rate (8/16/32/48 kHz at offsets
  0, 0x20, 0x40, 0x60) and the host GSL merges them into one.
- VCPM (port 4): VSID 0x11C05000 on RX only, `0x08001310` [VSID, 2] from TX,
  calibration keys with four keys (0x08001166 volume, 0x080011B6,
  0x08001167, 0x08001500), sent again after start with the volume.
- In-band before the RX prepare: **MFC output format on 0x465B and 0x41DD
  (48 kHz, 24-bit, FL FR)**, I2S media format at 24 bits and its interface
  configuration; before TX: codec DMA media format and interface.
- After both starts: vendor module 0x10001132 (0x43F6 RX, 0x431E TX) param
  0x1000109A = 1 (OPLUS audio detect), then the volume keys. Mic mute and
  unmute arrive as soft-volume 0x455E SET_CFGs when the call connects.
- No DSP events reach the HAL; nothing after start goes to VCPM.

### What fixed it

DSP vocoder loopback (`looptest.sh`), which had never carried microphone
audio in any configuration, decides each candidate in a minute:

| Variant (stock-shaped graphs) | Loopback |
|---|---|
| per-rate VCPM table, links in the TX open, stock's post-start parameters | silent |
| + MFC formats 0x465B/0x41DD and I2S at 24 bits | **microphone audio** |
| MFC formats only (I2S at 32) | **microphone audio** |
| I2S at 24 only | silent |

So the RX MFC output formats start the TX voice timeline (they set the RX
path's format, which the echo reference into TX module 0x4448 comes from;
without it VCPM never arms Smart Sync). In a call the I2S endpoint must match
them at 24 bits: with the MFCs at 24 and the endpoint at 32 the uplink worked
and the earpiece was silent.

`gsl-bundle.py` gained `--pal-rx` (the two MFC formats and the 24-bit
endpoint), `--table FILE` (a captured persistent table replacing the
replay's: stock's per-rate VCPM table) and `--links-in-tx-open` (RX↔TX edges
in the TX open, as stock, instead of a separate links open). The installed
handset bundles (`voice-v1/voice-rx.bin` `be966800…`, `voice-tx.bin`
`f804057c…`, built with all three; the old ones in
`/root/op13-dev/before-stock-shape-v2`) are stock-shaped, and the marker
`/opt/oneplus13-audio/voice-stock-shape` makes `call-audio` switch the two
back ends graph-less (`skip_graph_dai=18`, `skip_graph_dai2=120`) for
handset calls and loopback, native for the ECNS speaker bundles, and restore
them afterwards. Music playback after a call is unaffected. The post-start
parameters and the fourth calibration key are not needed (not sent).

Uplink tests without a listener: `scripts/audio/looptest.sh installed LABEL`
(vibration pulses near the microphone, DSP vocoder loopback, RX splitter
recording; pulses in the envelope mean TX runs) and `looptest-speaker.sh`
for speaker mode.

**Speakerphone (in progress):** stock's speaker keys are in its
`usecaseKvManager.xml`: RX device `A2000001`, TX `A3000001` (speaker mic),
device-PP the same as handset (`AC000005`, dual-mic `AD000009`);
`replay.c` takes them as arguments. The speaker graphs have their own
instances (I2S 0x4023, codec DMA 0x43AD, MFCs 0x448D and 0x41CB), which
`gsl-bundle.py` now finds by module type. Their hardware subgraph 0xB0000002
holds stock's Awinic protection (0x4417, 0x4418) and module 0x4308; the DSP
refuses the Awinic modules' ACDB parameters with AR_EBUSY (bisected; our own
speaker protection graph with the same modules is installed), and the failed
opens left LPASS wedged until a reboot. Without those parameters
(`--skip-setup 0x4417,0x4418`, staged as `/root/op13-dev/voice-bench/speaker-v2`,
`f4df2915…`/`8adf8e93…`) the speaker graphs open and speaker-mode loopback
carries the microphone. Whether the loudspeaker plays through the
unconfigured protection modules is not verified yet (the amplifiers stayed
mostly idle-locked during faint loopback pulses), so the installed speaker
bundles are unchanged: `call-audio` switches to stock-shaped speaker graphs
only with the marker `voice-stock-shape-speaker`, which is not set. The DSP DTMF generator (iid 0x4287) did not reach the far end
in the stock-shaped TX graph, so `echo-probe.sh` cannot test these graphs
(its feedback capture on `SECONDARY_MI2S_TX` cannot open while the I2S is in
the voice graph either); test with a listener.

## October 14 (late night): stock's own command stream; TX runs in stock-shaped graphs

`scripts/audio/gsl-replay` runs Qualcomm's open graph service (GSL) on the
host against stock's ACDB with a fake GPR that logs every packet and answers
as SPF would, replaying PAL's call start. Differences from our path:

- VCPM's parameters (VSID, TX channel information, calibration keys) go to
  VCPM's own GPR port 4, not through APM. `snd-q6apm` now does the same
  (`voice_vcpm_port`, default 4; 1 is the old route; `tx4`/`rx4`/`get4` in
  the debug hook). Alone, this did not change the loopback.
- The graphs own their hardware: RX is subgraphs 0x16A (mixer, splitter,
  logger, I2S 0x42F2), 0x45 (timed renderer, pop suppressor, DTMF branch),
  0x44, 0x41 and 0x40; TX (Fluence endfire, `AD000009`) is 0x3F, 0xB1 and
  0x39 (codec DMA 0x43AF). Persistent calibration goes in with
  `APM_CMD_REGISTER_CFG` per subgraph, as ours already did.

`gsl-bundle.py` turns a replay into bundles: GSL's own graph opens, setup and
persistent calibration, edges inside each graph kept, the RX↔TX edges (echo
reference, timer drift, mute/TTY/DTMF control) moved to the links opened
once both graphs exist, and edges to modules in neither graph dropped (with
those the RX open timed out and the ADSP went down). It adds what AGM would:
I2S interface (LPAIF, secondary, SD index 2, internal WS: `sd_line_idx` and
`ws_src` are 16-bit fields in one word) and 48 kHz 32-bit stereo to match our
64 fs bit clock; codec DMA TX3 (RXTX, index 4, both microphones). The ACDB
default `PARAM_ID_HW_INTF_CLK_CFG` (all zeros, filled in by AGM on stock) is
dropped: Linux enables the interface clocks through PRM. `q6apm-voice`
accepts RX bundles with no back-end join, and `q6apm-lpass-dais`
(`0010`) takes two graph-less back ends (`skip_graph_dai=18`,
`skip_graph_dai2=120`).

Result, corrected later the same night: in the applications-only loopback
(VSID 0x12006000) the RX stream splitter carried audio (RMS 641, peak 12707)
only while the I2S endpoint was misconfigured and not running; with the
endpoint running (amps locked) it is exact zeros again, with injected DTMF
or with vibration pulses at the microphone. That audio was the decoder's
own output with no I2S pacing, not looped-back TX. TX taps after Smart Sync
(0x4452, 0x4560) still deliver no buffers. Also tried without effect, each
with stock-shaped and installed bundles: both graphs' calibration, links
and all VCPM parameters before either prepare (stock's order, now the
default), one `REGISTER_CFG` per calibration table, Smart Sync's
`VOICE_PROC_INFO` set by hand on the loopback VSID, and
`VCPM_PARAM_ID_VOC_PKT_LOOPBACK_START_EXCHANGE` (0x08001317, rejected with
EBADPARAM on VCPM's port too). The AV timer the voice timer runs on is fine:
`snd-q6apm debug_capture_ts` (`0011`) logs capture timestamps advancing
exactly 40 ms per 40 ms buffer, tracking uptime. (Mainline's read-done v2
struct has an `offset` word SPF does not send; nothing reads it.) The earpiece amps lock (SYSST 0x0211) once the I2S interface word
is right. A real call to the echo line stayed up and the downlink carried
audio during the echo window, but the test signal was not identified; a
second call crashed the modem (`vs.c:243`) three seconds after the RX tap
opened a capture graph on the live voice graph. **Do not tap a running voice
graph**; the first call survived only because the I2S side was not running.
A call to the owner with the stock-shaped graphs (all commands accepted,
amps running) still carried no uplink: the owner heard nothing and the
network dropped the call 20 s after answer, the no-RTP signature.
Next: what the modem needs before it sends TX timing (when VCPM raises
`VCPM_EVENT_ID_GRAPH_OPEN` relative to call setup; our graphs open at
dialing), then the call path with these graphs. The phone is back on the
installed bundles and back ends; `voice_vcpm_port` 4 (stock's route) is the
installed default.

## October 14 (evening): first real calls — downlink works, uplink is dead

Real VoLTE calls (owner-approved numbers only) with the installed handset
ECNS profile: **downlink works** (the owner heard their own voice in the
earpiece; the phone's own voicemail prompt plays). **Uplink carries nothing**:
the far handset heard nothing and hung up ~20 s after answering (voicemail
servers do not enforce that RTP timeout and stay up). QMI end reason on the
own-voicemail call was REL_NORMAL (0x19) with SIP 200, no "rtcp timeout" text.

Automatic uplink test (no listener needed), all under `scripts/audio`:

- Boot without the speaker protection graph so MultiMedia7 (amplifier VI
  feedback) is free: park `/opt/oneplus13-audio/speaker-protection-enabled`
  and drop its line from the package `SHA256SUMS` (owner-approved bench edit;
  restore both afterwards).
- In earpiece mode the feedback is 1–3 LSB (useless), but setting only the
  top amp's `Top Profile Set` to `Music` during the call (an amp register
  change; it does not reopen the DSP graphs) makes the feedback follow the
  downlink (~-45 dB speech).
- `echo-probe.sh` requires an explicitly supplied test number. Use only a
  test line you have permission to call. This procedure assumes a menu
  with live echo on option 3 selected by **network** DTMF (`omarchy-mobile-phone dtmf`,
  independent of our audio path) after the menu (~17 s; the line first reads
  back the caller ID), injects in-band DTMF "1" into TX with the DSP's own
  generator (iid 0x4287, `PARAM_ID_DTMF_GEN_TONE_CFG` 0x08001121) and runs
  `tone-detect.py` (Goertzel at 697/1209 Hz) on the feedback capture. The line
  plays its own short beep at ~21.5 s after "start speaking now"; ignore it.
  It refuses calls (cause 0x168) after several in a row — space tests out.
- Downlink speech can be transcribed on the laptop with faster-whisper
  (tiny.en) to see what the far end said.
- `voice-bench.py` (VI capture + optional vibration pulses), `call-test.sh`
  (call duration), `vm-probe.sh` (own voicemail) are the earlier building blocks.

Development hooks in `snd-q6apm` (`q6apm-voice.c` + `0009`): write-only
`voice_debug_cfg` takes `tx|rx IID PID SIZE 0 WORDS...` (hex) for a raw
SET_CFG on the open voice graph, or `get ...` for a GET_CFG whose reply is
hex-dumped to the kernel log. `get 1 08001119 18 0 1 SRC 0 DST 0 0`
(APM_PARAM_ID_PATH_DELAY) proves connectivity: codec DMA 0x6090 → TX input
0x4448 → TX mailbox 0x41B0 is connected (27.6 ms), RX mailbox 0x41B1 → I2S
0x6062 10.75 ms, echo splitter 0x4614 → 0x4448 present.

Results (echo test unless noted):

| TX variant | Downlink | Uplink |
| --- | --- | --- |
| Installed handset ECNS (device PP 0xB1 + stream 0x3F) | works | dead |
| Same, TX prepared before RX (voice-hold order) | works | dead |
| Same without the RX→TX echo-reference link | works | dead |
| Stream only, mic into logger 0x47B8 (`--handset-bypass`) | **dead** | dead |
| Stock DUMMY_TX timer source, no mic (`--handset-dummy-tx`) | **dead** | dead |
| ECNS with the OEM Breeno module 0x41BE bypassed (`--skip-oem-ecns`) | inconclusive (line busy) | — |

So VCPM needs the TX device-PP subgraph with Smart Sync (TX_SMART_SYNC tag)
for the session to run at all; within that working shape the uplink still
produces no packets. The injected DTMF sits after Smart Sync/ECNS and also
never arrives, consistent with a stall at or before Smart Sync (it releases
data only on a VCPM proc tick with primary input present). Ruled out:
graph wiring, topology instance IDs (0x6062/0x6090), control-link records,
VSID on TX (PAL sends it in reconfiguration too), the echo reference,
prepare order, TX codec-DMA channels (the fixup follows the FE: 2).
`VOC_PKT_LOOPBACK_START_EXCHANGE` returns AR_EBADPARAM; the VCPM packet
loopback (0x12006000) never produced RX output in any variant, so it is not
a usable test. SPF/VCPM log strings are QShrink-hashed in the ADSP image and
the ADSP announces no DIAG channel, so DSP logs are not available.

**Never close/reopen the voice graphs during a call:** the speaker toggle
mid-call once crashed the modem (`vs.c:243: VS: Error[0x00000006],
vs_state=1`) and left the ADSP unresponsive until reboot. A separate modem
assert (`nr5g_rrc_llc.c:8138 DS early bearer update timer expired`) followed
a call attempted before IMS had registered after boot; wait for the IMS PDN
(`call up pdp ... ims` in `/run/oneplus13-cellular.log`) before calling.

### Localized: Smart Sync never gets a proc tick

`snd-q6apm voice_tap` (development, with `0009`) re-sources a capture front
end (MultiMedia3, graph 2) from any free module output during a call:
`echo "2 IID PORT" > /sys/module/snd_q6apm/parameters/voice_tap`, route
`MultiMedia3 Mixer TX_CODEC_DMA_TX_3`, record hw:0,2. Positive control: the
RX stream splitter 0x4561 port 3 records the voicemail prompt. TX stream
splitter 0x4452 port 3 delivers nothing. `voice-bundle.py --probe-splitters`
inserts splitters 0x4F00-0x4F04 on the TX device chain:

| Probe | Edge | Result |
| --- | --- | --- |
| 0x4F00 | 0x4448:3 (echo reference out) | data, all zero |
| 0x4F01 | 0x4448:1 (mic out) | microphone signal (vibration visible) |
| 0x4F02 | MFC 0x4446 out | microphone signal |
| 0x4F03 | Smart Sync 0x4449 out | **no data** |
| 0x4F04 | end of device chain | no data |

The same holds in DSP loopback (VSID 0x12006000), so it is not the modem.
Smart Sync (open source, `capi_smart_sync`) releases nothing until it has
subscribed to the voice timer (VCPM's `PARAM_ID_SMART_SYNC_VOICE_PROC_INFO`
0x08001027 plus the SC container's proc-start signals) and received the
first proc tick (state BEFORE_FIRST_PROC_TICK). VoLTE uses soft VFR: the
voice timer starts from VCPM timing that the modem's VS supplies.

Tried without effect: setting the proc info by hand (both VFR modes; the
module accepts it), injecting VCPM TIMING_INFO / TIMING_REFERENCES (VCPM
rejects host senders, AR_EBADPARAM), HW_DELAY on both endpoints between
prepare and start (`voice-hold-pause`), restarting TX mid-call (SIGUSR1
variant; the modem survives a stop/prepare/start), VSID on RX only
(`voice_tx_vsid=0`, as PAL's call start), TX control links opened with the
TX graph (`voice_tx_links_at_open=1`). VCPM's active cal keys show the modem
did configure both directions (EVS, 16 kHz).

Remaining structural differences from stock: our microphone endpoint is a
separate back-end graph from the mainline topology (legacy EP capability,
default heap) where stock opens HW SG 0xB0000039 (GC container 0xE0000045,
graph position 4, heap 2) in the same graph as the voice subgraphs; stock RX
also carries the per-stream-per-device SG 0xB0000045 (timed renderer, pop
suppressor).

Stock's single-graph shape does not change it either: `voice-bundle.py
--hw-in-graph` puts HW SG 0xB0000039 (codec DMA 0x43AF with its ACDB setup,
two channels, `CODEC_DMA_INTF_CFG` RXTX/TX3/0x3, stock 0x43AF control links)
into the TX voice graph, and `q6apm-lpass-dais skip_graph_dai=120` (`0010`)
keeps the native back end from opening its own TX3 graph while DAPM still
powers the microphones. Microphone data flows from the stock endpoint to
Smart Sync and stops there, in loopback and in a real call alike. The RX
timed renderer SG 0xB0000045 carries no VCPM voice config in stock, so VCPM
cannot depend on it. VCPM rejects every host-sent timing/loopback-exchange
parameter (AR_EBADPARAM): those belong to the modem's voice service.

Status: parked with the stall at Smart Sync's first proc tick, i.e. VCPM
never arms the TX voice timer. Next options: ground truth from stock's
user space (open-source GSL/AML with the stock ACDB over a GPR passthrough
char device, or the stock HAL in an Android chroot), or modem-side
visibility of the voice service. The phone is back on the verified package
(snd-q6apm ae1e0064, q6apm-lpass-dais 2fe9a13c, speaker protection on);
bench modules and bundles stay in /root/op13-dev/voice-bench.

The shared phone watcher now records an adapter startup failure as stopped,
so the next live-call poll can retry it. Failed shutdown also retains its
error/running state for another attempt, and a failed startup is cleaned up
when the call ends. Fourteen phone tests pass, including those three failure
paths. The updated watcher is installed and restarted with no calls active;
this software recovery check does not substitute for a real call.

The native adapter's `stop` now waits for the worker's teardown lock, including
when its control socket has already disappeared. Previously it acknowledged
stop before restoring audio servers; an immediate microphone check could get
`Connection refused`. The same stop-then-capture sequence now passes without
an added delay. Four isolated adapter tests cover profile rollback, both
shutdown timing cases and bounded failure when teardown remains locked.

## October 14: calibrated two-microphone voice profiles

The installed `handset-speaker-ecns-rxpp-v3` package also includes the stock
device RX processing for each profile. `--rx-postprocess DUMP` splices SG
`0xb0000044` (handset) or `0xb0000042` (speaker) between the vocoder and native
output formatter, preserving the independent calibration and removing the
old bypass. Each RX bundle now has 18 modules and 41,136 persistent
calibration bytes. The TX bundles are unchanged; generation without the
new option remains byte-for-byte compatible. Nine generator tests pass.

On image 74, a bounded switching trial and a three-minute muted local run
passed. Both PCMs stayed RUNNING, both amplifiers reported SYSST `0x0211`
at all 18 sample points, and mute/volume/profile controls succeeded. All
calibration deregistration calls returned success, and normal microphone
capture recovered with signal afterward. The original package is backed up
under `/root/op13-dev/voice-rxpp-v1/before`; private evidence is under
`out/audio-survey/voice-rxpp-validation`. The installed manifest verifies.
These are DSP/resource and clock checks, not acoustic acceptance. The
separate stock tone/pop-processing and amplifier-protection subgraphs are
not included. Speaker protection still needs the I2S feedback stream and
its calibrated DSP processing; real-call and owner listening tests remain.

The earlier TX-only milestone follows.

The optional handset ECNS profile passed a three-minute native local vocoder
run on image 72. Both front ends started, TX remained RUNNING at 48 kHz,
16-bit, two channels, and live mute/unmute and volume changes returned
success. Persistent calibration deregistered successfully on teardown and
the ADSP remained running. This proves graph/control operation, not audible
loopback, suppression quality or a real call.

`voice-bundle.py --handset-ecns` retains the stock handset TX processing
subgraph and its calibration, with 31 TX modules and 43,024 persistent
calibration bytes. RX retains its minimal vocoder/formatting path and adds
a splitter after the output MFC; its second output supplies the echo reference.
The generator retains timer-drift control intents, substituting the native
I2S and codec-DMA endpoints. Echo metadata is suppressed on the reference
output, as described by AudioReach's splitter API. RX post-processing and
stock speaker protection are not included by this change.

`OnePlus-13-voice-ecns.m4` selects two-channel capture; `voice-hold --stereo`
opens it. The stock handset microphone pair AMIC1/5 is live after image 72's
bias correction, with stock analogue/digital gain settings in the private
trial. Speakerphone uses its own processing/calibration and reversed
microphone order. Its bounded local test also passed startup and teardown.
The tested minimal profile is backed up under `/root/op13-dev/voice-ecns/before`.

The matching shared adapter and `voice-ecns-enabled` package marker are now
installed. Speaker toggles close both voice graphs, select the corresponding
private bundles and microphone order, and reopen both graphs. Four switches
passed in about 0.2 seconds each, preserving mute and volume. The kernel
rejects a profile change while either graph is open (`EBUSY`), which was
tested. The adapter restores the previous route if opening the new one fails;
isolated socket tests cover that recovery and a failed recovery releasing the
worker and saved parameters. Ordinary microphone signal was captured after
the switching test. No real call was placed.

Generate handset bundles with `--handset-ecns` from DUMMY_RX and the handset
TX dump, and speaker bundles with `--speaker-ecns` from DUMMY_RX and the
speaker's default two-microphone TX dump. The speaker pair is installed as
`voice-rx-speaker.bin` and `voice-tx-speaker.bin` beside the handset pair.
Version 2 of the private bundle format names the calibrated TX boundary;
version 1 and the minimal topology remain supported, and their generated
payloads reproduce byte-for-byte. Build `OnePlus-13-voice-ecns.m4` with the
same local and AudioReach m4 include paths as the normal topology. Persistent
calibration payloads remain private, checksum-verified package assets.

## October 14 native DSP bring-up

The minimal hostless vocoder loopback now opens, configures and starts both
voice graphs plus the real I2S/codec-DMA back ends on native Linux. This is
control-path and hardware-clock evidence; audible loopback and a real call
are still unverified. No outgoing call has been placed.

On boot `run-010`, a 30-second run of VSID
`0x12006000` held both PCMs RUNNING. Both amplifiers reported SYSST `0x0211`
(clock stable, PLL locked, boost ready, no listed fault bits), with the top
amp in Receiver mode at reduced volume and the bottom at minimum volume.
RX/TX GRAPH_OPEN, REGISTER_CFG, SET_CFG and DEREGISTER_CFG returned success.
The bottom amp remains powered by shared DAPM routing; minimum volume is
not independent amplifier power control. Physical audio quality is pending.

Implementation:

- `kernel/audio/0004-opt-in-hostless-voice.patch` plus `q6apm-voice.[ch]`, copied
  into `sound/soc/qcom/qdsp6/` before building. Enable with the module parameter
  `snd-q6apm voice_firmware=qcom/sm8750/voice-v1`; without it, ordinary
  multimedia behavior is retained.
- `scripts/audio/voice-bundle.py` converts private per-subgraph ACDB dumps to
  CRC-checked firmware. RX has 10 modules and 2016 calibration bytes; TX has
  19 modules and 4000 calibration bytes. Calibration stays in its own coherent
  DMA mapping until deregistration/unmap. An ambiguous lifetime retains the
  allocation and refuses further voice opens until reboot.
- RX owns shared RX/TX control links. Registering those links again from TX
  returned DSP `AR_EDUPLICATE` (24); the generator now assigns them once.
- `audio/OnePlus-13-voice.m4` includes the normal topology and adds MultiMedia5
  RX and MultiMedia6 TX. TX permits mono; the normal multimedia capture
  minimum is two channels. `voice-hold.c` opens both before preparing either,
  uses a sufficiently large mono period, and explicitly starts both PCMs.
  Its single dummy ALSA playback frame never reaches the DSP; START is
  necessary to run the DPCM back ends.
- The APM unmap callback now reports DSP errors, matches the correct response
  opcode and distinguishes position-buffer handles. Graph-open errors are
  propagated instead of ignored.

The private installed package has a `voice-enabled` marker; startup links its
private calibration firmware and loads the opt-in parameter. Original modules,
topology, manifest and startup script are backed up in
`/root/op13-dev/voice-v1/before`. Reboot after module changes; do not unload the
live audio stack. Firmware blobs and captures stay under ignored `out/`.

The native `adapter/call-audio.py` is installed through the shared phone
adapter path. Its local loopback start, live mute/volume, status and stop were
tested. It restores saved mixer values and the native PipeWire/WirePlumber/
Pulse compatibility/loudness-filter processes; a subsequent microphone capture
contained signal. It never creates or answers calls. During a call it temporarily
restarts audio servers, so unrelated audio clients may need to reconnect.
Live kernel mute targets the stock TX TAG_MUTE module; volume applies VCPM cal
keys. Out-of-range volume and VSID changes during an active graph are rejected.

Remaining: audible confirmation, speakerphone route/echo testing,
real VSID `0x11c05000` with an owner-approved call, echo/noise suppression and
speaker protection, long-call and suspend testing. The older plan follows.

## Original plan, October 13, 2026

Calls need audio between the modem and the microphones, earpiece and
speaker. On SM8750 the modem exchanges encoded vocoder packets with the ADSP;
there is no PCM port between them to loop into a codec. Every voice path
runs through ADSP graphs managed by VCPM (the voice call processing manager,
closed firmware; only its API stub is published in AudioReach's
audioreach-engine, `fwk/api/vcpm/vcpm_api.h`). Mainline Linux has no support
for it, and no public implementation was found (the postmarketOS q6voice
work covers older APR-based SoCs; the Fairphone 5's call audio uses APR
q6voice too).

## How stock does it

Read from stock's own audio database (`acdb_cal.acdb`) with a host-side dump
built from Qualcomm's open ACDB library, and from PAL's
`SessionAlsaVoice.cpp` (arpal-lx):

- Two hostless PCMs (`VOICEMMODE1p`/`VOICEMMODE1c`) only open, prepare and
  start the graphs; no audio data crosses the AP.
- Graph keys (`usecaseKvManager.xml`): RX stream `0xA1000010` with the VSID
  key `0xB3000000`, handset device `0xA2000004`, device and stream
  post-processing; TX stream `0xB1000007`, handset microphone `0xA3000004`.
- PAL sends parameters to the static VCPM instance (ID 4): the VSID
  (subscription 1 is `0x11C05000`), TX channel information, calibration keys
  (volume) and TTY mode. The AP sends nothing to the modem: VCPM pairs with
  the modem's voice service for that VSID.
- RX: mailbox from the modem, a placeholder decoder (VCPM swaps in AMR/EVS),
  resampling and TTY, post-processing, then the existing secondary MI2S
  output (the top amp is the earpiece). TX: codec DMA source, echo
  cancellation and noise suppression (echo reference from the RX splitter),
  sync modules, a placeholder encoder, mailbox to the modem.
- VCPM also needs, per voice subgraph, a `VOICE_CONFIG` parameter mapping its
  tags to module instances, a persistent calibration table (1-39 KB), and
  control links for timer drift, mute, DTMF and gain.
- VSID `0x12006000` is an applications-only vocoder loopback: the whole voice
  graph without a call, so it can be tested without dialing anyone.

## How it maps onto mainline q6apm

Mainline opens one APM graph per front end (`q6apm_graph_open` from the
topology's graph info, with shared memory for PCM data) and one per back end:
`q6apm-lpass-dais` opens the device graph (I2S or codec DMA endpoint) when
DPCM starts the back end, and the topology's cross-graph connections join
them. A call path fits as a new hostless front end:

- topology: a "Voice Call" FE whose graph holds the voice stream subgraphs
  (mailbox, placeholder codec, TTY, post-processing; module IDs and instance
  IDs from the ACDB dump), routed by DAPM to `SECONDARY_MI2S_RX` and
  `TX_CODEC_DMA_TX_3`. Starting it makes DPCM start those back ends and power
  the codec's DAPM paths (WCD microphones, amps), as for music;
- kernel: an FE DAI (`q6apm-voice`) whose PCM carries no data: open builds the
  graph, prepare sends VCPM's VOICE_CONFIG and VSID (instance 4) and the
  device parameters, start starts the graph; no shared memory, no
  `media_format_shmem`, the pointer stays at zero;
- userspace: the call daemon opens and holds that PCM for the call.

## Plan (mainline, our current audio stack)

1. Kernel: a hostless voice front end in q6apm (open, set VCPM parameters,
   prepare, start; no buffers), raw parameter blobs from the topology
   (including ones for instance 4), a VSID control; later the calibration
   tables, control links and volume.
2. Topology: the voice RX and TX graphs rebuilt from the ACDB dump, joined to
   our secondary MI2S and codec DMA TX device graphs.
3. Userspace: a UCM "Voice Call" verb and a small daemon that follows
   ModemManager's call state; the earpiece uses the top amp's "Receiver"
   profile.
4. Order: the loopback VSID first, then a real call, only to a number the
   owner approves.

Risks: VCPM's requirements are undocumented (it may refuse graphs without
the calibration table); an ADSP crash needs a reboot; without drift links,
slips on long calls; without echo cancellation, echo on speaker; and the
call has to connect first (VoLTE/IMS on this phone is unproven).

The alternative is Qualcomm's own stack (audioreach-kernel with PAL, AGM and
graph services, and stock's ACDB): stock behavior including calibration, but
it replaces the working audio stack. It stays a fallback and a reference for
the exact parameter sequences.
