# Mainline display — October 13, 2026 (in progress)

Why: the bootloader-retained scanout keeps the display subsystem powered
for good (MDSS_GDSC, the MDP clock, an SVS vote that pins CX), so the SoC
never reaches CX shutdown, AOSS sleep or DDR self-refresh (see
[power](power.md)). Mainline's display driver powers it down with the
screen dark and rebuilds it on wake.

## What is in place

- `kernel/sm8750-oneplus13-dpu.dts`: the upstream MDSS node back (the
  display probe overlay had replaced it), DSI0 and its 3 nm PHY, the panel
  with its supplies: L12B 1.8 V (vddio), L13B 3.0 V (vci), the panel power
  IC on PM8550VE (SPMI 5) GPIO 7, reset on TLMM 98, TE on TLMM 86.
- `kernel/display/0001`: `panel-oneplus-aa569`, stock's 150-command on
  sequence and off sequence, stock's power and reset order, DCS brightness
  (1..3515), DSC 1.2 at 10 bpc. `kernel/display.config` turns on DPU and
  DSI.
- `scripts/native-persistent-start.sh` loads the old scanout only when the
  display probe is in the device tree; `scripts/start-ram-desktop.sh` loads
  the panel module and prefers a card with a DSI connector.

RAM test (`native-persistent42b-dpu`): DPU 12.0 binds DSI, the panel module
binds, `card2-DSI-1` connected, Hyprland runs on it, the console framebuffer
comes up, the panel is reset and initialised by Linux. The SMMU faults at
0.4 s are the bootloader's scanout cut off when Linux takes stream 0x800
(harmless); the DSI PHY warns "PLL lock failed" while adopting the
bootloader's PLL, then works.

## Why the picture was noise

The panel is PenTile with host-side sub-pixel rendering
(`qcom,spr-pack-type = "pentile"` in stock's panel node). Stock's display
processor runs SPR in the pingpongs (PP0/PP1 at +0x400, `SPR` version
0x20010000; the bootloader's 44 values are in
`kernel/display/spr-bootloader-snapshot.txt`) and the result, two components
a pixel, goes through DSC in native 4:2:2 mode: the panel's own parameter
block (vendor register 0x81 on command page 7 in the on sequence) has
`convert_rgb` off and a 16.0 bits-per-pixel field with a 720-byte chunk for
720-pixel slices. msm sends RGB 4:4:4 DSC (it forces `convert_rgb` and the
DSC 1.1 pre-SCR rate tables), so the panel decodes noise.

## SPR and native 4:2:2 (October 13, later)

- Stock's catalog puts SPR v2.0 in the DSPPs (DSPP n + 0x15400 - n * 0x1000,
  i.e. pingpong n + 0x400); downstream programs it from the Android HAL's
  data, entirely inside the block (config at +0x04, mixer count at +0x08,
  filters from +0x24), flushed with CTL DSPP bit 8. `kernel/display/0002`
  replays the bootloader's values (`omarchy,spr-init` in the DPU node, 63
  pairs from 0x004 to 0x0fc) into each reserved DSPP on modeset.
- `kernel/display/0003`: msm's DSI host honours `native_422` (no RGB
  conversion, the 1.2 4:2:2 rate table, the rate model at twice the bpp, as
  downstream's helper does; the DSC block doubles the bpp it is given).
- `kernel/display/0006`: the DPU's DSC encoder in native 4:2:2 (see below).
- `kernel/display/0008`: brightness goes to the panel only between its
  enable and disable. A brightness write as the screen turned off timed out
  on the stopping DSI host and left the PHY's PLL and the pixel clock on
  (`dsi_cmds2buf_tx ... data0=0x51 ... -110`, "pclk0_clk status stuck at
  'on'", a clk_branch WARNING): 2 in 20 quick screen-offs in the function
  soak before, none in 40 after (module in the private tree, October 16).
- `kernel/display/0009`: the always-on display through suspend. msm turns
  the display off as the phone suspends and on as it resumes; under the
  always-on display the panel now stays in idle mode with its rails up
  (`ambient_hold`, 1 by default: system suspend only; 2 also holds through a
  screen off, for tests) and resumes without a reset once its power mode
  reads back on, out of sleep and idle. On the test TE: 1 Hz through a screen
  off with the host down, and after it, three cycles. Leaving the always-on
  display while held powers the panel off and starts it as usual: a reset
  alone, rails up, left it dark (no TE). Module installed October 16 (in the
  private tree); the phone sleeps under the clock with it (`ambientSleep`,
  see [power](power.md)).
- Both on by default now: `msm.spr` (applies `omarchy,spr-init` when the DT
  has it) and `msm.dsc_native_422` (-1, the panel's choice).

## The picture: correct (October 13, evening)

With screen off/on fixed, native 4:2:2 alone gave pingpong-done timeouts and
noise. Against the bootloader's working pipeline (read under the retained
scanout: `kernel/display/bootloader-pipeline-snapshot.txt`) the DSI stream
setup matched exactly (720-byte packets, two a line, 240 pclks, 3168 lines);
the DSC encoder differed in three places, all of them now as the bootloader
has them and as the panel's own PPS (in stock's on-sequence, vendor 0x81)
decodes:

- initial lines 4, not 1: msm's estimate is for 4:4:4; downstream's encoder
  latency model (half-width containers of four components, the multiplexed
  output budget) gives 4 (`0006`);
- full ICH error precision above 8 bpc, ENC_DF_CTRL bit 12 (downstream on
  DPU 10.0 and later; `0006`);
- the DSC 1.2 first line BPG offset from the slice height, 13 for 22-line
  slices, where DRM's 4:2:2 table has a fixed 15; with it the NFL offset
  (1268), decoder delay (482) and scale increment (333) match too (`0003`).

Then 4:2:2 alone shows a recognisable pink/green picture (RGB fed to a
two-component stream), and with SPR the colours are right: owner-checked
on image `native-persistent50-picture` (both on by default) from cold boot
and after screen off/on (under boot votes, after sync, with MM0 held),
"looks like stock". The remaining register differences from the
bootloader are harmless: DSI destination format 9 against 8, msm also
configuring the unused stream 1, and the tear check settings.

Screen off/on was broken: after the screen went dark, the panel answered
none or only a few of its commands on the way back (`cmd dma tx failed ...
-110`), the pingpong never finished a frame and the CTL reset failed.

Hazard: reading undocumented ranges of the display blocks through
`/dev/mem` hung the SoC (the Gunyah watchdog reset it); read only a block's
real registers, or the driver's snapshot (`dri/N/kms` in debugfs).

## The re-enable bug: the AXI port into the NoC (October 13, solved)

The cause is outside the display blocks. MDSS_GDSC collapses with the screen
dark (registers come back at reset values; msm rebuilds them all on the next
enable, so every DSI, PHY, PLL and DPU register matched a working enable).
What survives is the NoC side of the display's AXI port when the multimedia
NoC stays powered through the collapse: after power-up the port stalls the
first transactions (VBIF `XIN_HALT_CTRL1` and `AXI_HALT_CTRL1` idle bits
clear), so DSI command DMA times out and plane fetches never complete; the
GPU's GMU, behind the same memory NoC, then times out too.

The NoC (its MM0 node, `qns_mem_noc_hf`, shared with the cameras' HF path)
stays powered whenever something votes for it: the interconnect framework's
boot votes until every provider has synced (a global switch; here
`scripts/start-native-power.sh` syncs the last ones about 58 s after the
session starts, which is why the failure looked like a boot-window race),
or another master such as a streaming camera. Evidence, with
`kernel/tools/icc-hold.c` (a test module that holds a second vote on a
device's DT path; built from a copy with its Makefile in `out/icc-hold`):

| Condition during the collapse | Result |
| --- | --- |
| Boot votes (before sync), MM0 at INT_MAX | fails |
| All providers synced, MM0 at 0 | works |
| Synced, display path held (MM0 800 MB/s) | fails |
| Synced, USB-to-DDR path held (DDR, LLCC high; MM0 0) | works |
| Display path held, CLK_ARES on `GCC_DISP_HF_AXI_CLK` while collapsed | works (3 of 3), control without it fails |

Ruled out on the way: the DSI PLL (bias muxes, init table, resets, rates),
panel command timing, GDSC hardware control and flip-flop retention, an MDSS
core reset on resume (worse: fails at the first command), the VBIF AXI halt
before collapse that downstream does, and keeping the AXI clock running.

Fix: `kernel/display/0004` adds the display AXI branch's async reset to
SM8750's GCC (`GCC_DISP_HF_AXI_CLK_ARES`, 0x27008 bit 2), and
`kernel/display/0005` makes msm_mdss pulse it from a power domain notifier
each time MDSS_GDSC has powered off (an optional `axi` reset; the DPU
overlay names both resets). Image `native-persistent48b-no0004` (clean tree:
pristine 7.3-rc2, the display series, the fix): screen off/on works under
boot votes, after sync and with MM0 held, six cycles of six. The earlier
"PLL bias muxes" patch was a wrong theory and is gone.

Left over: the PHY's takeover of the bootloader's PLL at probe still logs
"DSI PLL(0) lock failed" twice and an unbalanced clock disable warning
(dispcc's orphans are reparented onto the PLL before the PHY is up);
harmless, the first modeset sets the PLL up again.

Stock's panel declares 4:2:2 itself (`qcom,src-chroma-format = <1>`), which
confirms the native 4:2:2 DSC. In command mode msm times the link at 48 bits
a pixel clock with the wide bus, so only its link-rate estimate assumes
three components (a higher, still sufficient rate: 1457 against stock's
1363.2 Mbps).

## Always-on display and power scripts (October 13, night)

- The panel driver has the scanout's always-on display: `ambient` (0 off,
  1 low 10 nit, 2 high 50 nit) puts the panel in idle mode with stock's lp1
  commands and the AOD brightness, in low-power transmission; brightness
  changes wait while it is on. `adapter/display-hook.sh` drives whichever
  driver is loaded.
- `scripts/start-native-power.sh` releases the boot bandwidth votes and syncs
  the rails with mainline's display as well: DPU votes its memory bandwidth
  per frame and MMCX through its clock's OPP table, and drops both 58 ms
  after the last frame (idle power collapse, `has_idle_pc` in SM8750's
  catalog).
- Image `native-persistent45-dpu` was 43f rebuilt from the tree of the
  time: the always-on display and the reboot fallback in the initramfs.

## Adaptive refresh (October 14)

The panel is LTPO with stock's ADFR: on command page 0x2d, register 0x83
holds a frame skip count, and without a new frame the panel refreshes from
its own memory at 120 Hz / (skip + 1). Stock's steps (`adfr-min-fps-0..6`
and `oplus,adfr-min-fps-mapping-table`) are 120, 60, 30, 20, 10, 5 and 1 Hz
(skip 0x00, 0x01, 0x03, 0x05, 0x0b, 0x17, 0x77); the 120 Hz on sequence
leaves 0x00. Stock's `hpwm` variants write the same register, the `bigdc`
ones 0x8e. The TE line stays at 120 Hz (`oplus,adfr-oa-use-fixed-te`), so
DPU's frame timing and the first frame after idle are unchanged; stock's
test TE (`oplus,adfr-test-te-gpio`, TLMM 85) follows the panel's real
refresh.

`panel-oneplus-aa569` has a `min_fps` parameter (120 by default; applied at
once while lit, else with the on sequence) and `start-ram-desktop.sh` sets
1 Hz (owner: no flicker at 10 Hz; 1 Hz as stock's lowest step). After a
frame the panel steps down through the on sequence's table (40, 30, 10,
5 Hz) to the minimum; with no frames for 10 s it measured 1.0 Hz. Measured on GPIO 85 through the GPIO character device
(`gpio-edges.py`, edge events), compositor idle:

| `min_fps` | Real refresh |
|---|---|
| 120 | 121.0 Hz |
| 60 | 60.3 Hz |
| 30 | 30.3 Hz |
| 10 | 10.3 Hz |
| 1 | 1.3 Hz |

With a client drawing continuously (weston-simple-shm) at `min_fps` 10 the
panel refreshes at 121 Hz with 8.0 to 8.5 ms intervals, and drops back to
10 Hz as soon as it stops. The always-on display keeps the idle mode's own
30 Hz and the 10 Hz minimum returns afterwards. DCS brightness writes land
at the next internal refresh, so the driver refreshes at 120 Hz from a
brightness change until a second after the last one (stock keeps adaptive
refresh and backlight changes apart too): 121 edges in the second after a
change, then back down.

The always-on display uses stock's ultra-low-power AOD as well (page 0x2d
register 0x90 = 0x1d, 0x00 to leave; `aod_ulp`, on by default): the idle
mode refreshes at 1 Hz instead of 30 (986 ms intervals on the test TE,
through the shell's own `omarchy-mobile-display ambient`), and the screen
returns to the 10 Hz idle minimum when it turns on. A `dcs` parameter (root
only, write-only) sends raw DCS writes for bring-up, e.g. `ff 5a a5 2d; 90
1d; ff 5a a5 00`.

**Power saving, measured October 15:** screen on, static desktop, battery
full (the charger supplies the system and the battery gauge sits at a
constant trickle, so the USB input's `current_now`, which follows the load,
measures the draw): 386 and 391 mA at 5.0 V with `min_fps` 120, 309 and 304
mA with `min_fps` 1, alternating 30 s phases. Idling at 1 Hz saves about
82 mA at the USB input, roughly 0.4 W, a fifth of the idle screen-on draw.
(This image's `input_current_limit` is read-only, so the input cannot be
suspended for a battery-side figure.)

Still to do: an owner look for flicker at low brightness, and 90/60 Hz
modes (stock's timing-switch commands) if a compositor mode change is ever
wanted.

## Next

1. Power: panel rails and reset down with the screen dark (the panel
   driver's `keep_power=0`), the always-on display on the panel's idle mode,
   and the unplugged measurement against the retained scanout's.
2. Then make mainline the installed display (boot_a), once a day of use on
   a RAM-booted image shows nothing new.
