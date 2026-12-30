# Cameras — October 13, 2026

This log covers the early CAMSS work and the first HAL experiments.
Read the [camera guide](camera.md) for the later APS results and limitations.

## October 15: ultrawide autofocus and stock colour matrices (image 83)

The owner found picture quality poor. Two causes were fixable at once:

- **Ultrawide focus.** The module has a lens motor, stock's
  `dodgeultrawide_actuator`: 7-bit 0x0c on CCI0 master 0, ID 0xF2, a
  Dongwoon DW9800K (stock writes mode 0x06 = 0x40 and timing 0x07 = 0x63,
  exactly mainline `dw9719`'s DW9800K setup). Nothing drove it, so the lens
  sat out of focus: a sweep of the position register over I2C while
  streaming showed a blurred room at 0 and 1000 and a sharp one at 400.
  Image 83 (`native-persistent83-uw-focus`, 835d92d8..., boot_a, marked
  successful) adds the lens node with `lens-focus` from the sensor;
  `sensors/0015` gives `dw9719` an optional `vio` supply, because the bus
  pull-ups need the sensor's 1.8 V I/O rail (with only the 2.8 V motor rail
  the probe timed out, and an unbound lens keeps the whole camera graph from
  completing, so `start-native-camera.sh` loads `dw9719` with the others).
  With `Af:` in `s5kjn5.yaml`, the software ISP's contrast autofocus scans
  for about 100 frames and settles (AfState Focused, lens position 0.44, the
  same spot as the manual sweep); the frames are sharp.
- **Colour.** Our tuning files carry an identity colour matrix. Stock's
  `com.qti.tuned.<module>.bin` (Chromatix, same container as the sensor
  modules) holds real matrices in `cc13_ofe_v2` (its `cc13_bps_v2` is the
  identity): a tree of light-level and colour-temperature regions (about
  2550, 3000, 4000, 5000 and 6500 K), each leaf a 3x3 matrix with rows
  summing to 1 and zero offsets. `scripts/camera/chi-ccm.py` prints them;
  the LYT-600's tuning is `dodgetele2` (chip 0x8202; `dodgetele` is another
  sensor and holds only the identity). Stock data stays out of git, so
  `scripts/camera/install-stock-ccm.sh` builds
  `/etc/libcamera/ipa/simple/<sensor>.yaml` on the phone from the repository
  file plus stock's matrices (brightest region); libcamera reads `/etc`
  before the package's `/usr/share`. Colours are clearly more saturated;
  a warm cast in the evening room remains, which points at the grey-world
  white balance rather than the matrices.

Stills also gain a mild luma unsharp mask in `StillWriter` (sigma about
1 px, threshold 2 levels, boost capped at 28), 16 ms for 7 MP on the laptop.

## October 15, early morning: lens shading in stills

Every module darkens and tints its corners, and nothing corrected that: the
software ISP has no shading stage. Stock's tables (`lsc502_ofe_v2` in the
same tuning binaries) give the size of it. Each leaf is 1162 floats: red,
green on red rows, green on blue rows and blue gains, each a **13 x 17** grid
over the sensor (rows top first), then 278 values we do not use. In good
light the main camera's green corners need 4.8x (2.3 stops) and its red 9%
more than green; the ultrawide's corners up to 8x; the tele only 1.25x; the
front 4.3-4.6x, with the red share depending on the light. The darkest lux
regions shade less (the tele and the main not at all), as the gain lifts
noise with the corners. `scripts/camera/chi-lsc.py` prints the tables.

The stills merge now applies them (`overlay/mobile/camera/src/rawmerge.cpp`,
`Shading`): the colour part in full, the brightness part in full up to a
total gain of 8 and down to half (in stops) at 64; between tables for
different light it blends by the image processor's colour temperature.
Clipped highlights stay white, at the corrected level. Stock data stays out
of git: `scripts/camera/install-stock-shading.sh` writes
`/etc/omarchy-mobile/camera/shading/<model>.txt` on the phone, and the merge
reads it when present. The tables span the sensor as stock reads it out, so
the tele's is mirrored (sensors/0014 mirrors in the sensor) and the
ultrawide's mode 12 takes the central 77% of it. A main-camera still of the
same scene before and after: corners from 82-178 to 143-209 (of 255), the
centre unchanged; the tele and ultrawide stills show no seams or mirrored
shading. The preview (the software ISP's frames) gets the same correction in the
camera app: a 64 x 48 gain map per sensor
(`scripts/camera/shading-map.py`, installed beside the table as
`<model>.png`) applied by a shader layer on the viewfinder
(`apps/camera/preview-shading.frag`, compiled to `.qsb` on the laptop, as the
phone has no `qsb`), in frame coordinates, at 0.85 of the gain and through
the preview's gamma. A preview without a map is unchanged. No GPU hangs with
it.

Image 83 also left one boot without Wi-Fi: NFC's start loaded `rfkill`
between the Wi-Fi script's check and its `insmod`, which failed with
"File exists" and left the `wifi-starting` marker. The script now accepts a
module that appeared meanwhile.

## October 15: orientation (image 82)

The owner saw the main camera's preview upside down. The DT took stock's
`sensor-position-roll` (90 back, 270 front) as the `rotation` property, but
roll is Android's clockwise `SENSOR_ORIENTATION`, and the binding (as
libcamera's `Rotation`) counts anticlockwise: libcamera's own Android layer
converts with `360 - rotation`. So every camera was turned 180 degrees in
Omarchy Camera, which turns frames by `360 - Rotation` clockwise. Image 82
(`native-persistent82-camera-rotation`, 0a7795cf..., boot_a, marked
successful) has 270 for the three back cameras and 90 for the front, plus
the sensors' 19.2 MHz `assigned-clock-rates`. Owner-checked: main and
ultrawide upright. The tele is upright but mirrored left to right: its
periscope prism mirrors the image. Stock never writes the LYT-600's
`IMAGE_ORIENTATION` (0x0101) in its tables, so its HAL corrects the mirror
elsewhere; ours needs the sensor's horizontal mirror, which (raw frames, a
write while streaming) does not take effect mid-stream, so `sensors/0014`
sets it before streaming. Mirrored, the readout starts one column over (best
match to the old frame flipped at a one-column shift, the green pair on the
other diagonal), so the tele now reports GBRG; a frame through the software
ISP has neutral colour. Installed in the private module tree; owner check
of the tele and the front still to come. The ultrawide's stock stream-on
already sets 0x0101 = 0x03, and our driver copies it.

## October 15: the tele's lines came from the 24 MHz camera clock

Fixed by `sensors/0011`: the LYT-600 now runs from the 19.2 MHz crystal
clock, as stock clocks every sensor. At the same exposure and about 21x gain,
20 consecutive raw 4096x3072 frames show 0 clipped rows and 0 faint bands,
against about 46 and 230 a frame before. The processed preview is clean.

The 24 MHz MCLK comes from the BIST MCLK PLL (L = 50, divider 10, M/N 1/4:
24 MHz on paper; the PLL is locked). Every sensor on it runs about 5.3% fast
(the tele at 31.66 fps where its PLL gives 30.03, the front at 15.8 for 15).
The clock is really about 25.3 MHz. The frame rates at 19.2 MHz (24.0 against
31.66 fps) give the same ratio.

The LYT-600's line timing follows INCK with OPPO's PLL ratio: VT dividers of
3/343, 4/458 and 3/300 all left it unchanged. The patch therefore keeps
OPPO's PLL values, sets EXCK_FREQ to 19.2 MHz and reports 0.8x the pixel
rates (466.56 and 702.72 MHz). The 2048x1536 frame is shortened to 4638
lines, so the preview still runs at 25 fps; 4096x3072 runs at 24 fps. The
C-PHY trios then run at 1152 and 1603.2 Msps. The DT still lists the
24 MHz link frequencies, which the PHY accepts.

The main camera (LYT-808) showed a weaker form at 24 MHz and high gain:
about 28 single rows a frame some 6 levels dark, about 290 rows apart and
drifting. `sensors/0012` moves it to 19.2 MHz the same way, and the rows are
gone. At exposure lines scaled by 19.2/25.26 the frame mean matched (141.0
against 141.3), which confirms the old clock's real rate. The main runs at
24 fps; its preview works as before. The front IMX615 had it too: about 35
rows a frame some 5 levels bright, about 68 rows apart, at 8x gain.
`sensors/0013` gives 0 such rows, a matched mean and still 15 fps. The
ultrawide already ran at 19.2 MHz (stock tables), so all four cameras are
now on the crystal clock. The DT's `assigned-clock-rates` follow in the next
image; the drivers set the rate at probe anyway. Still open: the PLL itself
(offset 0x08 reads 1 and is not programmed by the driver). Nothing uses the
PLL any more.

## October 15: the tele's line artefacts are a timed disturbance, not pixels

Raw frames (`cam -s role=raw`) show what the software ISP turns into
coloured lines. In the 4096x3072 mode (OPPO's capture table), about 46
rows a frame are clipped to 1023 across the whole width. Each replaces a
scene row (the Bayer phase is kept), one every 49.95 lines, and the rows
move from frame to frame. In the 2048x1536 mode the same disturbance only
shifts whole rows by 4-5 levels, about 60 rows apart. Those are the faint
lines in the preview.

`scripts/camera/raw-bad-rows.py` fits the clipped rows of consecutive frames
in time. They follow a single stable frequency: 2472 Hz with the line time
from the frame period, 2449 Hz with the line time measured from two frame
lengths (3900 and 5000 lines), phase coherence 0.988 over 20 frames. That
is 19.2 MHz / 7840 or 24 MHz / 9800. A row clips only when the disturbance
falls in about 72% of its line. The beat with the 123 kHz line rate
therefore groups the rows in bursts at about 120 Hz, which is close to the
panel refresh only by chance.

Ruled out, each by an A/B on a running raw stream:

- **Module calibration.** The tele EEPROM (0x50 on CCI1 master 0, dumped
  read-only by `scripts/camera/eeprom-dump.py`, kept in `out/`) has OPPO's
  layout: QSC 3072 B at 0x2210 (valid flag at 0x2E10) and SPC 384 B at
  0x2E20 (flag at 0x2FA0). OPPO's driver loads them to sensor 0xC000
  (plus 0x3206 = 1) and 0xD200/0xD300. Loading them changed nothing.
- **Phase-detection output.** 0x3005/0x3006/0x3104/0x3148 = 0, as in OPPO's
  no-PD mode, applied across a stream restart.
- **Stock's init.** Soft reset (0x0103), then stock's 746 init writes plus
  our mode, then a restart.
- **Stock's extra mode registers.** 0x3c80-0x3c8f, 0x9bc8, 0x9c20-0x9c27
  and 0x9cd2/3.
- **The AF and OIS.** AK7316 in standby, and an RDI stream without the lens
  driver (AF/OIS rail off). The AK7316's PID parameters match stock's
  `pid_post_verify` list, all 62 registers.
- **The panel.** Brightness, backlight off and DPMS off (TE stopped).
- **BOB2 load.** 870 MB/s of UFS reads during the capture.
- **CSI-2 transport.** CSID `rx_debug` shows only SOT/EOT and the unmapped
  PD data type, with no CRC, ECC or underflow errors.

At low gain the main and front cameras showed no clipped rows. Before the
clock was found, the remaining candidates were the MCLK and stock's 2.9 V on
L3M; the clock settled it (above). Trap: changing HTS (0x0342) on a
running stream stalls CAMSS. The next stream works again.

## October 15 (evening): stock's camera stack binds, its ICP boots

In a RAM test image (test95) with stock's camera tree, stock's driver binds
every Spectra block on our kernel ("All components bound successfully": CPAS,
CDMs, IFEs, CSIDs, CSIPHYs, CCIs with the sensors, actuators, EEPROMs and
OISes, ICPs, IPE, OFE, JPEG), and both ICP cores boot their firmware from the
phone's firmware partition (`CICP.FW.8.0-00009`) and answer over HFI. The way
there, and what had to change, is in `kernel/camera-stock/README.md` (steps 2
and 3). Later the same evening stock's camera HAL itself ran on it
(`scripts/camera-stock/cam-hal-lab.sh`, step 4): CamX with OPLUS's layers
and algorithms (`com.oplus.stats.aec/awb/af`) probes all four sensors (main
0x9186, ultrawide 0x38e5, tele 0x8202, front 0x615), reads their factory
EEPROM data and registers `ICameraProvider` with five cameras. Next: a client
that opens a camera through it and reads frames.

## October 15: stock's camera stack, feasibility probe (step 1)

The owner wants stock's picture quality (and, if reachable, its zoom). That
lives in the Spectra ISP driven by Qualcomm's CamX HAL with OPLUS's tuning;
the HAL, the OPLUS algorithm libraries (`libAlgoProcess`, `libaps*`) and the
ICP firmware are on the phone, and the kernel driver is open source.
`kernel/camera-stock/` builds OnePlus's own `camera-kernel` for our kernel:
it compiles and links against probe21 (`camera.ko`, 5.3 MB) with the secure,
CESTA, synx and MMRM features off, a compat layer for 6.6-to-7.x changes and
an in-kernel heap from mainline's system heap. Next: the device tree
(stock's camera nodes on mainline's clocks, power domains and SMMU), the
SMMU domains, then loading it in a RAM test image and booting the ICP.

## October 15 (afternoon): the tele's focus, measured

The owner found the tele soft and slow to focus (and upside down: image 87
turns it). Measured on a scene 1-3 m away, raw frames at manual lens
positions scored by green-channel gradient energy on a centre crop:

- **The lens and the peak are fine.** Sharpness rises from about 79 out of
  focus to 177 at LensPosition 0.55-0.5625; the peak is narrow (about 0.2
  of the range at half height, as a telephoto's depth of field is).
  Continuous autofocus settled at 0.561, on the peak, and reported focused.
- **It is slow:** about 85 frames (3.5 s at 24 fps) from start to focused.
  The lens itself moves within a frame (one transition frame after each
  step, the next one sharp; alternating 0.40/0.555 every 6 frames), so the
  algorithm's four settle frames per step are twice what it needs. Next: a
  tuning value for them (libcamera patch), halving the scan.
- **Photos shot mid-scan were soft.** The shutter took its burst from the
  next preview frames whatever the lens was doing. The camera engine now
  waits for autofocus to stop scanning, at most 3 s
  (`overlay/mobile/camera/src/camerasession.cpp`).

## October 15: autofocus back on both rear cameras

The installed `libcamera-oneplus13` package predates the `Af:` sections in
`adapter/camera/libcamera/lyt600.yaml` and `lyt808.yaml`: the tuning files
on the phone still said "no autofocus", so neither rear camera focused (the
tele was visibly soft). With the repository's files copied over the
installed ones (originals in `/root/op13-dev/before-af-tuning/`; package
0.7.2-3, built and installed later that day, now owns them), `cam` reports `AfState`/`LensPosition` and both
the main and the tele frames are sharp. Remaining on the tele: faint
coloured horizontal lines, which turned out to be a timed disturbance rather
than phase-detection pixels (above).

## October 15: front camera exposure

The front camera's dark frames were an exposure cap, not the sensor:
libcamera's simple pipeline only exposes up to the current frame length,
and the IMX615 defaulted to its mode's 60 fps, so auto exposure sat at
16.4 ms with analogue gain pegged at 64x and digital gain at 4x (mean frame
level 0.05 indoors in the evening). The software ISP needs about 63 ms per
full-size frame, so the 60 fps sensor delivered only 15.8 fps anyway.
`sensors/0010` defaults the frame length to 15 fps (VBLANK 8110, exposure up
to 10526 lines, 66 ms): the same 15.8 fps delivered, auto exposure converges
at 66 ms with gain 39 instead of pegging. At 20 fps the ISP dropped every
other frame (10.5 fps). Applications can still shorten the frame through
VBLANK. Installed in the private module tree (previous module in
`/root/op13-dev/modules-before/`).

## October 14 follow-up

CAMSS patch `0046` adds the missing **secure firmware camera QoS setup**.
The stock DT sets `enable-secure-qos-update`; the native driver previously
left CAMNOC at reset priority values, and direct writes do not latch.
The new SCM helper requests the firmware's static table (camera service
0x18, command 0x0a, use case 0, no payload), with camera clocks and power held.
It propagates errors through VFE's existing power cleanup and is called only
on SM8750. No calibration or dynamic SmartQoS payload is supplied.

Image 74 and its initial CAMSS `0046` module successfully read back all five
RT4 settings: `65555544`, `66666666`, `1e40`, `ffffff00`, `f`, matching the
stock table. An initial 180-frame capture and sixty consecutive 300-frame
front captures passed (18,000 frames in the repeated test). Rapid ten-frame
front-to-ultrawide switching still stalled at the first ultrawide attempt,
reproduced three times. During the last failure the sensor frame count
advanced from 0x55 to 0x5b, VFE overflow remained zero and the stock RT4
priorities were present. Subsequent standalone ultrawide, tele, main and
ultrawide captures each completed sixty frames. Thus `0046` alone did not
resolve the switching failure.
A controlled front-sensor runtime-PM comparison narrows that switching
failure: the original 1000 ms autosuspend delay failed on the first
front-to-ultrawide switch; 0 ms passed twelve and then sixty switches;
restoring 1000 ms reproduced the first-switch failure; 10000 ms also failed
on the first switch. Every trial restored the original delay afterward.
CAMSS `0047` now resets that retained receiver state. It cuts off the old
input, requests the stock full-CSID software reset, then restores capture
interrupt masks. The initial software-reset experiment lost those masks:
DMA completed, but top mask 0x1 and buffer mask 0 prevented delivery. The
corrected module restores them and preserves the lite receiver's old reset.

With the original 1000 ms sensor delay, twelve and then sixty alternating
ten-frame front/ultrawide captures passed. A 25-capture matrix exercised all
twelve directed transitions between the four cameras twice, followed by a
1000-frame front stream; all passed. The final module is installed and was
tested after a normal reboot. This resolves the reproduced switching case;
longer stability, low-light/daylight quality, AF and OIS remain unaccepted.

All four Camera-engine recordings also passed ten-second 1080p H.264/Opus
capture and independent full decoding. Video packet PTS/DTS strictly
increase; the main/tele/front/ultrawide files contain 314/260/627/304 frames.
Normal installed image-74 boot, a 180-frame front capture, fingerprint
enrollment-state and local voice-profile checks passed. Full `boot_a`
readback matches SHA256
`134e9233e4c540ad72817d0207a949d0cc0aa826ba8272220fdd4a17a448cf7a`,
and both GPT copies mark slot A successful.

The module requires the new SCM export; restoring image 72 also requires
restoring the previous CAMSS module. The exact previous module is preserved
on the phone under `camera-quality/secure-qos/before/` (SHA256
`64bdeca4d03d828ff5bd81217fcadee6d7877ff8ca377c0e0a3b4224d0268e45`).
The original QoS-only image-74 module SHA256 is
`3aa1f135d43e89c6820221b6947825c3cd62201a31fd33edd2f0a987a850be49`,
also preserved on the phone in `secure-qos/before-swreset/`.
The final installed `0046` + `0047` CAMSS module SHA256 is
`0921bd2d3fe7f38b88541bca04533ae0e8bd24b5250b0db629df38d234161e72`.
Its private module manifest passes; image 74 itself is unchanged.
The implementation follows the public [OnePlus SCM helper](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8750/blob/6028f47faddaa27700f8dd3a1d83906ea8f27170/drivers/firmware/qcom_scm.c)
and [CPAS power-on path](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750/blob/d50b305f7da9e14715a25120a4ac7b1a4b8b97c3/vendor/qcom/opensource/camera-kernel/drivers/cam_cpas/cpas_top/cam_cpastop_hw.c).

Longer captures reach the software ISP's exposure/gain limits in the dark
room. Main, tele and ultrawide output contains a recognizable scene; front
output is too dark to assess. Color calibration, daylight quality and focus
accuracy remain unverified. The Sony modules and S5KJN5 now implement native
pixel-array/selection metadata (`sensors/0007`, `0008`); libcamera no longer
prints missing-crop warnings. S5KJN5's mode 12 uses an effective native crop
(976,736)/6272x4704 from the 8224x6176 array, including its binned digital
border; this is not a full-width 50 MP mode.

The front IMX615 gain model was wrong: the captured CPH2655
`com.qti.sensor.dodgefront.so` computes **1024 / (1024 - code)**, capped at
1008 (64x), rather than 4096 / (4096 - code). Live readback of the old
3840 maximum was 0x0300 (4x); the corrected maximum reads 0x03f0. Sensor
patch `0009` and libcamera patch `0027` fix the model and range, report the
mode table's 597.6 MHz VT pixel clock separately from CSI throughput, and
use the stock group-hold register for multi-byte control updates. Installed
libcamera package is 0.7.2-2. A clean boot, 150-frame RGB capture and twenty 300-frame captures passed;
the front scene remains too dark for quality acceptance. Original module
and package are preserved under the private `camera-quality/before-gain`.
The private eight-buffer/skip-control experiments have been removed from
the package build; installed code uses the original four buffers and writes
sensor controls normally.

Before this correction, ten 300-frame front runs passed with CSID0 IRQ on
CPU6 and ten with default affinity, followed by a 2000-frame run. Thus IRQ
affinity has not been established as a fix. After the gain correction,
an immediate front-to-ultrawide switch reproduced a zero-frame stall.
Changing PHY settle count (default 13, 8 and 45) passed twelve 60-frame
ultrawide-only trials each, without isolating a fix. Source-first stream
shutdown passed 44 alternating captures, then front stalled at six frames;
that diagnostic has been removed. Both gain and stability are
tracked separately; the earlier intermittent stalls remain open.

A bounded buffer trace found that STREAMON reached CSID with zero queued
buffers while CSID issued its two initial address updates. CAMSS patch
`0045` requires two queued buffers before hardware start on SM8750; the
trace now confirms both initial addresses are present. This is not a
complete stall fix: alternating captures still reproduced ultrawide
zero-frame stalls, and front-only trial 47 stalled after seven frames.
That front trace drained all four buffers while the software ISP was
starting, then resumed before overflowing. A raw diagnostic deliberately
drained all four buffers, waited 900 ms, and requeued them at 15 ms
intervals for 30 cycles without failure. Buffer starvation alone therefore
has not been established as the trigger. Repeating that raw test with
1,619 exposure/gain control pairs also passed with no control errors.
Returning all four buffers immediately also passed thirty cycles, both
alone and with 1,598 exposure/gain pairs (zero control errors). This does
not reproduce a failure from batching the returned buffers either; those
tests do not include the GPU ISP's concurrent memory traffic.
Also, RX status `0x000f00ff`
appears during successful raw capture, so its SOT-loss bits alone do not
distinguish the intermittent failure from normal initialization history.

The adjacent stock ultrawide PHY rate table changes the three AFE settings
from 0x75 to 0xf5. A bounded trial using that adjustment stalled on the first
front-to-ultrawide switch. The adjustment was removed, and the original PHY
module rebuilt, installed and loaded on a clean reboot.

Repeated immediate front/ultrawide switching exposed intermittent stalls,
also on image 68 before the metadata/NFC changes. Some produce no frames;
one front attempt produced six then stopped while the sensor's frame counter
continued advancing. A three-second minimum trial duration passed 12
switches, but immediate restarts reproduced failures. Receiver debug interrupts
also changed timing and passed eight trials; that is not a fix. Keep this
open rather than treating individual successful captures as stability proof.
Private logs and images are under `out/camera-quality` and the phone's
`/root/op13-dev/camera-quality`.

During a front stall, the sensor still streams and the GPU worker is idle;
VFE0 BUS overflow status reports RDI0 (bit 23), with downstream backpressure
in CSID. Holding sensors powered did not prevent it. Twenty repeated raw
front captures (30 frames each) passed without the GPU ISP. The SM8750
interconnect table requests only 471860 kB/s average, below the front mode's
roughly 640 MB/s RAW10 traffic; a 2 GiB/s bandwidth module passed 26 short
front runs but then stalled. A private eight-buffer libcamera build passed
30 short runs, then stalled after six frames of a longer capture. Neither
change fixes the problem. A 1000-frame raw capture without control changes
passed; another raw run with exposure/gain writes stalled at 443 frames.
Five 300-frame runs passed both with sensor writes suppressed and with them
restored, so that comparison did not isolate the trigger. Moving CSID0 IRQ
to CPU6 still reproduced an ultrawide zero-frame stall. Stock CAMNOC RT4
priority registers differ from live reset values; a temporary write/readback
test did not latch the stock priority LUT (read back zero) and restored the
original registers. Repeating it after the first completed frame still read
back zero, ruling out that experiment's suspected pre-stream timing race.
The stock DT specifies `enable-secure-qos-update`; its CPAS driver consequently
uses SCM camera service 0x18 / command 0x0a, static use case 0, instead of MMIO
writes. Native integration of that firmware-owned table is under investigation.
Do not treat these experiments as installed fixes.
Ultrawide zero-frame stalls may still be a separate failure.

From the stock device tree, the mainline tree we build (7.3-rc2) and the
public mailing lists. See [camera baseline](camera-baseline.md) for the stock
reference captures.

## Hardware (stock DT)

| | Main | Ultrawide | Tele 3x | Front |
|---|---|---|---|---|
| Sensor (ID register) | Sony LYT-808 (0x0016 = 0x9186) | Samsung S5KJN5 (0x0000 = 0x38E5) | Sony LYT-600 (0x0016 = 0x8202) | Sony IMX615 (0x0016 = 0x0615) |
| Address (7-bit) | 0x1a | 0x2d | 0x1a | 0x10 |
| PHY | C-PHY | C-PHY (this unit's S module) | C-PHY | D-PHY |
| Control | CCI0 master 1 | CCI0 master 0 | CCI1 master 0 | GENI i2c9, 0x20 (EEPROM 0x54) |
| CSIPHY | 5 | 1 | 3 | 4 |
| MCLK 19.2 MHz | MCLK1, gpio90 | MCLK0, gpio89 | MCLK3, gpio92 | MCLK4, gpio93 |
| Reset | PM8550VE sid 8 GPIO5 | gpio178 | PM8550VE sid 6 GPIO5 | gpio7 |
| Extras | AK7316 AF, OIS, EEPROM, TOF8801 ToF | AF, EEPROM | AK7316 AF, OIS, EEPROM | EEPROM |

Sensor supplies are mostly PM8010 ("m") LDOs (now in our tree, below);
CSIPHY supplies come from L3G (1.2 V), L1F and L3I. Stock's
`ftm_camera_settings` holds complete stream-on tables for all four sensors,
replay seeds as stock tables were on the Pixel.

## Powered and identified (October 13)

All four sensors power up and answer with their IDs, repeatedly
(`kernel/sm8750-oneplus13-camera.dts`, `kernel/camera/oneplus13-camera-probe.c`,
installed in `native-persistent37-camera`; the camera modules load by hand):

- PM8010 ("m") LDOs at stock's levels on the 8 mV grid (stock's 1.1 V for
  L1M/L2M is off-grid in mainline: 1.104 V), L1I 1.0 V, L14B, L16B, and the
  main camera's analog rail, a fixed 2.8 V switched by PM8550VE (SID 8)
  GPIO 7.
- CCI0 (0x0ac7b000, SPI 426) and CCI1 (0x0ac7c000, SPI 427) with mainline
  i2c-qcom-cci (`ahb` = CAM_TOP_AHB, `cci` 37.5 MHz); the front camera on
  QUP i2c9, whose firmware is GPI-only, so QUP2's GPI DMA is enabled.
- MCLKs from the BIST MCLK controller at 19.2 MHz. Every sensor needs camcc's
  TITAN_TOP GDSC as a power domain: CCI holds it only while active, and
  without it a second MCLK enable fails ("status stuck at 'off'").
- The PMIC reset lines (PM8550VE SID 8 and SID 6, GPIO 5) at VIN1 as stock
  sets them.
- IDs from stock's sensor module records (main 0x9186, tele 0x8202); the
  factory-test table's 0x8202/0x8206 are not what the parts read. The
  stock-module record layout: slave address (8-bit), address and data
  widths, ID register, ID, mask.
- Neighbours on the buses: autofocus at 0x0c (main) and 0x2d (tele),
  EEPROMs at 0x50/0x58.
- camcc and cambistmclkcc are two of the three clock controllers rpmhpd waits
  on; videocc must stay unloaded until every running consumer votes its rail.

## Streaming without a receiver (October 13)

Stock's factory-test node (`/soc/ftm_camera_settings`) is a library of
stream-on tables keyed by sensor ID; ours are `camera_0016_0615_0A1F_00B4`
(front, 240 writes), `camera_0016_9186` (main, 685), `camera_0016_8202`
(tele, 1528) and `camera_0000_38E5` (ultrawide, 3094, 16-bit data). Each
entry is register, value, delay, mask (16-bit addresses). Extract one with
`fdtget -t u <stock live.dtb> /soc/ftm_camera_settings/<node> setting`
(vendor data: kept out of the repository).

`scripts/camera/camstream.py BUS ADDR TABLE [16]` writes a table to a
powered sensor (`sensor_power` = 1), starts streaming and reads the Sony
frame counter (0x0005): all four sensors stream, the counters rising at about
40 (front), 24 (main), 15 (tele) and 12 (ultrawide) frames a second. Power,
MCLK, reset and register access are right on every camera; what remains for
pictures is the receive side (CSIPHY, CSID, RDI: CAMSS).
`scripts/camera/camreg.py` reads registers and scans a bus.

## CAMSS: test pattern frames, ultrawide link open (October 13)

RAM-tested in `native-persistent40-camss` and `native-persistent41-ultrawide`
(not installed; the modules are in the phone's module tree but load by hand):

- `kernel/camera/camss/0001-0038`: the SM8750 CAMSS series ported onto the
  CSI2 PHY driver and CAMSS PHY API already queued for 7.4 (see its README);
  a new Image because phy-core gains `devm_phy_get_by_of_node()`.
- `kernel/sm8750-oneplus13-camss.dts`: CAMSS (`isp@ad27000`), CSIPHY1
  (ultrawide) and CSIPHY4 (front, disabled until its sensor has a driver)
  with stock's clock levels (266.67/400/480 MHz) and supplies (L3G 1.2 V;
  L1F or L3I 0.88 V). L1F is also the UFS and eUSB2 PHYs' reference supply,
  so it is always-on. A PHY endpoint needs an available remote, and CAMSS
  registers only once every linked sensor has bound.
- `kernel/camera/sensors/0001`: Qualcomm's posted S5KJN5 driver (RESEND v3,
  not merged): 4096x3072 RAW10 (SGBRG10), four lanes at 1248 MHz, 19.2 MHz
  MCLK, which matches the board. The ultrawide node uses it.
- Result: `/dev/media0` with the sensor, CSIPHY1, five CSIDs, five VFEs (RDI
  only) and three test pattern generators. **The TPG works end to end**:
  color bars, 1920x1080 RAW10, through CSID0, VFE0 RDI0, the IOMMU and
  videobuf2 (`v4l2-ctl` on `msm_vfe0_video0`). The S5KJN5 streams (its frame
  counter runs at 30 fps; RAW10, four-lane mode, 4096x3072 read back), but
  nothing reaches the CSID: with every CSI-2 RX interrupt unmasked
  (`0040`, `rx_debug=1`) not one start of transmission arrives, and the
  PHY's per-lane status reads zero.
- The PHY: the Kaanapali fallback programmed SM8750's CSIPHY with X1E's lane
  table; `0039` adds Qualcomm's own v2.3.0 D-PHY sequence (camera-kernel,
  OnePlus SM8750 sources: common 0x1084/0x108C, `COMMON_CTRL0` = 0x02 for
  D-PHY, skew calibration above 1.5 Gbps a lane). Register reads mid-stream
  confirm it is applied (lane mask 0xd5, settle 0x1c). No frames yet with
  skew calibration on or off.
- Lead: stock's CSIPHY1 is `qcom,csiphy-dodgeultrawide`, and OnePlus's
  driver gives it its own tables (`cam_csiphy_2_3_0_hwreg_dodge_ultrawide.h`,
  likewise for the tele). The only difference from the generic v2.3.0 ones:
  `COMMON_CTRL35` (0x108C) is 0x0E unconditionally, where the generic
  D-PHY value is 0x00 (0x0E is the C-PHY value). The PHY module's
  `cmn_ctrl35` parameter tries it.
- Next otherwise: the lane mapping and polarity stock uses for this module
  (the sensor module XML in `com.qti.sensormodule.dodgeultrawideD.bin`), the
  PHY's interrupt status meaning (0x1138-0x1184, Qualcomm's dump code), a
  lower link rate.
- **Hazard**: after a stream that never delivered a frame, unloading CAMSS
  once hung in its interconnect vote: an RPMh active-only batch never
  completed (`rpmh.c:425`), the task held the interconnect lock, and UFS I/O
  stalled behind it. The watchdog does not fire (the kernel still
  schedules); SSH survived, and sysrq `s` then `b` recovered (ext4 replayed
  its journal). Reboot instead of unloading CAMSS after a failed stream.
- Tools: `scripts/camera/uwcap.sh` (link and capture), `cammode.py` (a Sony
  sensor's mode read back), `mmio.py` (register reads through `/dev/mem`,
  only while the block is clocked).

Front IMX615 driver (October 13, night): `kernel/camera/sensors/0002`, from
OnePlus's MT6893 kernel tables (same sensor; 2x2 binned 3280x2464 RAW10 RGGB,
four lanes at 709.25 MHz, 24 MHz MCLK, which this board's MCLK controller
offers), linked through CSIPHY4 in `sm8750-oneplus13-camss.dts`. Image 44
carries it with the PHY module's `cmn_ctrl35` for the ultrawide test; not
yet tested (the phone wedged first). Morning plan, one capture attempt per
boot: the ultrawide with `cmn_ctrl35=0x0e`, then the front camera.

## Overnight, October 13: C-PHY, the main camera, PHY order

- **Register tables for every sensor.** OPPO publishes the camera drivers of
  its Dimensity 9300 phones (`oppo-source/android_kernel_modules_oppo_mt6989`,
  `vendor/oplus/kernel/camera/imgsensor`, GPL-2.0), the same sensor family
  as this phone. Matched by chip ID: `nvwamain` reads 0x9186 (our main,
  LYT-808); `omegas2main`, `omegas3main`, `hondamain` and `milkywayc2main`
  accept 0x8202/0x8206 (our tele, LYT-600, base ID 0x0882); a dozen drivers
  carry the S5KJN5 (0x38E5). Every one has full mode tables (init plus 10-20
  modes) for a 24 MHz MCLK, which this board's MCLK controller offers. A
  sparse clone of that directory is in `out/camera-survey/oppo-mt6989`.
- **Main camera driver** (`kernel/camera/sensors/0003`, `lyt808`): three C-PHY
  trios at 2058 Msps (output PLL 24 MHz / 4 x 343), binned 2048x1536 and
  4096x3072 RAW10 RGGB at 30 fps (`nvwamain` custom14 and capture), pixel
  clock 2196 MHz. MediaTek's supplies match stock's (I/O 1.8 V, analog
  2.8 V, a second 1.8 V analog on L6M, digital 1.1 V, plus L14B).
- **C-PHY**: `0042` gives the CSI2 PHY driver Qualcomm's 3-phase sequence for
  CSIPHY v2.3.0 and its 29 rate tables; `0041` lets CAMSS take a C-PHY
  endpoint through a PHY device and sets the CSID's C-PHY bit (RX_CFG0
  bit 24). The sensor reports its symbol rate as the link frequency. Every
  CSIPHY but the ultrawide's runs Qualcomm's generic tables on this phone
  (no OnePlus tele variant in the DT). `kernel/sm8750-oneplus13-camss-main.dts`
  adds CSIPHY5 and the sensor, in its own image (`native-persistent46-main`)
  because CAMSS waits for every linked sensor.
- **PHY start order** (a lead for the silent ultrawide): Qualcomm's driver
  programs the CSIPHY while holding it in reset (0x1000 = 0x01), after the
  reference generator reports ready (0x1184 bit 7), and releases it last
  (0x02 for D-PHY; 0x0E and 3 ms for C-PHY). The mainline driver released
  the reset first and programmed a running PHY. `0039` now follows
  Qualcomm's order (`release_last=0` restores the old one) and warns when
  the reference generator is not ready.
- **The front camera is stock's "AON camera 0"**: a camera-top mux
  (CPAS top 0x0ac04000 + 0x1e0, bits 0 and 8) routes CSIPHY4 and MCLK4 to
  either the main pipeline or the always-on one; stock clears both bits
  before streaming. Read it (and clear it) on the first front-camera test.
- **Autofocus**: both LYT sensors have AK7316 lens drivers (OPPO's driver:
  10-bit positions, standby 0x40, a PID setting at 0x16); `sensors/0005` adds
  it to mainline's `ak7375` driver and the DT links each lens to its sensor
  (`lens-focus`), so libcamera's contrast autofocus can drive it. The tele
  is `sensors/0004` (LYT-600, OPPO's `omegas2main`: 2048x1536 at 24 fps on
  1440 Msps, 4096x3072 at 30 fps on 2004 Msps) on CSIPHY3.
- Not yet tested: the phone stayed wedged all night. `scripts/camera/camcap.sh
  SENSOR PHY [N] [OUT] [WxH]` captures from any sensor
  (`camcap.sh s5kjn5 1`, `camcap.sh imx615 4`, `camcap.sh lyt808 5 3 out.raw 2048x1536`).

The IMX615 (front) has no mode tables anywhere in stock's DT: its factory
table is the init part only (the factory test streams on the sensor's
power-on defaults: 6560x4928 RAW10, three lanes at about 2.6 Gbps). The full
modes are in `com.qti.sensormodule.dodgefront.bin` (CHI parameter format:
sections sensorDriverData, cameraModuleData, EEPROMDriverData; register
records are 56 bytes with indices into a deduplicated value pool), not yet
decoded.

## Frames from three cameras (October 14, image 47b)

`native-persistent47b-cams4` (RAM boot) with its camera modules installed
in the private tree, loaded by `scripts/camera/camload.sh` (the camera
clock controllers first; PHYs and CAMSS that already timed out waiting for
them are bound by hand), one `camcap.sh` capture per boot,
`scripts/camera/raw2png.py` to look at the result:

| Camera | Sensor, PHY | Result |
|---|---|---|
| Main | LYT-808, CSIPHY5 (C-PHY, 2.058 Gsps), 2048x1536 | three clean, well exposed frames with exposure and gain set (`cambright.sh lyt808`); at the driver's defaults (exposure 1000 lines, gain 0) only one frame, rows shifted or dropped and the last 38 missing, independent of the C-PHY settle (40/58/80 ns) |
| Tele | LYT-600, CSIPHY3 (C-PHY), 2048x1536 | three clean frames (keyboard and desk, out of focus) |
| Front | IMX615, CSIPHY4 (D-PHY, 709 MHz), 3280x2464 | three clean frames (dim scene at default exposure; buffer lines padded to 4112 bytes) |
| Ultrawide | S5KJN5, CSIPHY1 (D-PHY, 2.5 Gbps a lane) | still nothing, also with `cmn_ctrl35=0x0e` |

The camera-top mux did not need touching for the front camera. Tele and
front show evenly spaced bright rows: phase-detection pixels, for an ISP to
correct. All frames are very dark (default exposure and gain; no AE yet).
The main camera's frames come out rotated 180 degrees (the DT's
`rotation` should say so). The ultrawide is not a rate problem: a
680x512 mode at 624 Mbps a lane (OPPO's MT6989 S5KJN5 tables, `omegas3front`
init plus `custom13` "A2A2 FHD", added to the driver in the private tree
only) delivers nothing either, and stock's CSIPHY1 supplies are ours (L1F
0.88-0.92 V, L3G 1.2 V). Left: stock's `csiphy-dodgeultrawide` tables beyond
COMMON_CTRL35, and the module's lane assignment in its CHI module file. Next: why the default exposure breaks the main
camera's frames (its default register set), the ultrawide's rate (its one mode needs skew calibration; a slower mode or the
lane map), then exposure control and libcamera's simple pipeline on top.
Captures stay in ignored `out/camera-captures`.

## libcamera, the software ISP and autofocus (October 14, image 64)

Image `native-persistent64-cams` (6223105f..., RAM boot) is image 59 with
the camera chain in the display tree (`sm8750-oneplus13-dpu.dts` includes
`sm8750-oneplus13-camss-tele.dts`), and each sensor has `orientation` and
`rotation` from stock (`sensor-position-roll` 90 for the back cameras, 270
for the front): libcamera reports Rotation 90 / Location back for the main
camera. Suspend with Wi-Fi and Bluetooth on still passes with the camera
nodes present and the stack unloaded.

- libcamera 0.7.2 with all 26 patches is installed as `libcamera-oneplus13`
  (`adapter/camera/libcamera/PKGBUILD`, built on the phone by
  `scripts/phone-libcamera-package.sh`; build tools: verified Arch packages
  where the mirror still had the database's version, meson, Jinja2,
  MarkupSafe and cmake from PyPI under `/var/tmp/pydeps`). `cam --list`
  shows all four cameras once `camload.sh` has loaded the stack.
- The software ISP needs the system dma-buf heap (`system_heap.ko`, now in
  `camload.sh`). Through it the tele streams at 25 fps (2048x1536, BGR888)
  with auto exposure, white balance and, with `- Af:` added to the LYT
  tuning files, contrast autofocus on the AK7316 lens: a sharp, well
  exposed frame after 70 frames.
- The Omarchy Camera engine (`overlay/mobile/camera`) is built on the
  phone into `/root/.local/share/omarchy-mobile/qml/OmarchyCamera`, with
  GStreamer (video) and without exiv2 (no EXIF yet).
- The main camera stalls: its sensor streams (frame counter at 30 fps, read
  over i2c-dev) and CSID0 sees every frame (`rx_debug`: INPUT_SOF/EOF), but
  after the first frame the RDI path reports CAMIF_FRAME_DROP and never
  CAMIF_SOF again (Qualcomm's `cam_ife_csid980.h` names the bits). Not the
  CSID clock (480 MHz changes nothing; CAMSS now runs `csid` and
  `csid_csiphy_rx` at their top level anyway), not the exposure, not the
  memory vote (sized for 4096x3072 at 30 fps) or the camnoc clock. The
  timing points at the frame end: frame 1 shows SOF and lines but no EOF
  in its own interrupt; its EOF, buffer done and frame 2's SOF all arrive
  together a frame period later, so the next buffer's register update
  misses frame 2, CAMIF drops it and the path never restarts. A missing or
  late frame-end packet would also explain the captures losing their last
  38 rows and the sensor never reporting standby at stream off. Next: the
  sensor's frame-end/short-packet settings in OPPO's table versus stock's,
  and the C-PHY 2.1 Gsps table. The app, which opens the main camera first,
  will not show a picture until this is fixed.
- **The main camera's stall, measured** (CAMSS `0044`, `rdi_measure=1`: every
  RDI frame boundary logged with its time). The first frame starts (CAMIF
  and input SOF, register update done); its frame end (input and CAMIF EOF)
  arrives 31.6 ms later, one full frame period, in the same interrupt as
  frame 2's start and a CAMIF frame drop; after that every interrupt shows
  input EOF plus SOF together and CAMIF stays dropped. So the sensor sends
  its frame end packet only just before the next frame start (the
  MediaTek "VB_max" mode; MediaTek's receiver does not mind). The link is
  clean (no CRC, ECC or FIFO errors; UNMAPPED_VC_DT is the PDAF DT 0x30).
  The CAMIF line counter stops at 1498 of 1536 lines, and the captured
  frame's last 38 rows are empty while the rest shows stripes of displaced
  rows. Qualcomm's own driver ends frames early ("early EOF" at the
  vertical crop's last line); `0044` adds that as `early_eof=1`, but with
  1536 configured no frame ever ends (0 frames), so it is off by default.
  Next: stock's own LYT-808 mode registers (`com.qti.sensormodule.dodgemain.bin`,
  being decoded) for the frame end timing and PDAF routing Qualcomm's CSID
  expects.
- **The main camera works** (October 14, image 65): its 2x2-binned
  4096x3072 mode streams cleanly at 30 fps (frame end 13 ms after the
  start, all 3072 lines; a sharp, intact raw frame), and through libcamera
  at about 5 fps as 12 MP output or 16-30 fps as 2048x1536 (the software
  ISP halves it), with auto exposure and white balance. The failing mode
  was MediaTek's 4x4-binned 2048x1536 "VB_max" (custom14), and OPPO's
  4x4-binned 2048x1152 (custom1, up to 240 fps) fails the same way at any
  frame length (240, 120, 60 and 30 fps), with or without phase-detection
  output (0x3104, which stock's modes toggle) and with every register
  stock's matching mode 5 also writes: its frame end packet arrives a
  whole frame late and 18 lines are missing. The driver now offers
  4096x3072 only (the binned mode behind `binned_mode=1`, with per-mode
  pixel rate, link frequency and default frame length) and keeps
  phase-detection output off (`pd_output=1` restores it).
- **The ultrawide is a C-PHY module.** Stock carries three ultrawide module
  files (D: four D-PHY lanes; L and S: three C-PHY trios at 1996.8 Msps,
  `scripts/camera/chi-sensormodule.py` decodes them), told apart by sensor
  register 0x0010. This phone reads 0x06: the S module, so the ultrawide's
  link is three C-PHY trios, not the four D-PHY lanes our tree describes.
  That explains why CSIPHY1 never saw a packet.
- **The ultrawide works** (image 66, `native-persistent66-uw`, d50babee...,
  RAM boot): with the endpoints as three C-PHY trios at 1996.8 Msps and the
  driver on stock's S initialisation and mode 12 (`sensors/0006`), it
  streams 3136x2352 at 30 fps, every line, and gives a sharp, clean wide
  frame (exposure and gain set by hand). Stock's tables are generated into
  the kernel build tree by `scripts/camera/s5kjn5-cphy-tables.py` from
  stock's module file and never enter the repository. All four cameras now
  deliver frames.
- The driver's lack of `get_selection` (crop rectangles) only costs a
  warning in libcamera for now.
- **Hazard, again**: loading the stack well after the power sync (`camload.sh`
  at about 150 s instead of 16 s) and streaming the main camera ended in
  "Error sending AMC RPMH requests (-110)" inside a V4L2 ioctl, with UFS I/O
  stalled behind it; sysrq s, u, b over the serial console
  (`scripts/native-shell.py`) recovered. Load the camera stack early in the
  boot until this is understood, and never read `clk_summary` while the
  camera clock controller is half up.

## Mainline status

- Clocks: `camcc-sm8750` and `cambistmclkcc-sm8750` are in the tree.
- CCI: binding only upstream (falls back to msm8996-cci); our tree has the
  nodes (above).
- CAMSS: not in the tree. An SM8750 series (RDI only, plus a test pattern
  generator) is at v6 and depends on three unmerged series; the matching DT
  series was dropped for inactivity.
- C-PHY: none in mainline CAMSS for this CSIPHY (2.3.0); the only C-PHY work
  targets sdm845, and maintainers want it in a separate PHY driver, which is
  where ours went (`0042`, above).
- Sensors: Qualcomm posted an S5KJN5 driver (4-lane D-PHY), not yet merged;
  nothing for IMX615, LYT-808 or LYT-600 (ours: `0002`, `0003`); no AK7316
  driver.

## Plan, most feasible first

1. Torch: done ([controls](controls.md)).
2. Power and control: done (above).
3. CAMSS RDI: carry the SM8750 series and its dependencies; test pattern
   first, then the ultrawide with Qualcomm's S5KJN5 driver: the most
   realistic first raw frame.
4. Front IMX615: D-PHY; driver written (MediaTek tables), untested.
5. Main and tele: C-PHY written (Qualcomm's tables) and the LYT-808 driver
   (OPPO's tables), untested; LYT-600 next, from `omegas2main`.
6. Later: autofocus, OIS, ToF, EEPROM calibration.
7. Userspace: libcamera's simple pipeline handles qcom-camss with the
   software ISP on the GPU, as the Pixel's Omarchy Camera does. The hardware
   ISP is closed, so stock-level processing is out of reach.
