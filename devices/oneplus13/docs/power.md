# Power — October 13, 2026 (in progress)

The goal is the Pixel's: everything that is not in use is off, and a dark
phone idles at a few tens of milliwatts. The OnePlus 13 started far from
that: about 2.5 W with the screen on and an idle desktop, more with it off.

## October 14: UFS management/scaling deadlock corrected

Image 76 adds `kernel/power/0006` to image 75 and is installed on `boot_a`:
`out/native-persistent76-ufs-lock/boot-persistent.img`, SHA256
`32480c54e0aeac06dabd123b7066ac82f02dcac12f0bdba75b42fd7e9a4ae69e`.
Its configuration, device tree and module ABI are unchanged from image 75.

An image-75 startup stalled with the QTEE supplicant holding the read side
of `clk_scaling_lock` while waiting for `blk_execute_rq()`. The scaling
worker had already quiesced the host queues and waited for the write side.
Filesystem I/O and the block timeout worker then stopped progressing. This
is a lock-order problem in the UFS core, separate from the speaker-feedback
wiring introduced in image 75. The captured blocked-task stacks are private
under `out/audio-survey/speaker-feedback-validation`. Recovery rebooted the
phone, replayed the filesystem journal and temporarily disabled scaling.
The installed package hashes remained intact.

The patch drains management readers before quiescing queues, and unquiesces
before releasing the write lock. It applies the same order to the command
pause/resume helper used by TX equalization, preserving scan/write-booster
mutex ordering and pending-command checks. Checkpatch reports no errors or
warnings. Clock scaling is enabled normally again.

A sixty-second concurrent descriptor-query, frequency-change and private-file
fsync/hash test passed on both RAM and normal installed boots. The RAM run
completed 974,746 descriptor queries and 2,639 verified writes; the installed
run completed 1,139,913 queries and 2,642 writes. Each requested 390 alternating
frequency states and observed both 100 and 403 MHz 195 times, then restored
the original limits. Fingerprint enrollment state and both calibrated voice
profiles passed afterward. RAM-boot microphone capture, camera switching and
silent feedback/shared-clock teardown passed too. Full boot-partition
readback matched the image, and both GPT copies mark slot A successful.
These bounded tests address the observed deadlock, not every storage or
suspend failure. Reproduction script and logs are private in
`out/ufs-lock-survey`; no factory or RPMB data was modified by the test.

## October 14: current audio/fingerprint suspend regression

Image 72 remains installed. RAM-only image `native-persistent73-pmdebug`
(`ccb74d96432d8e72b5a98771abf67fbaf935c4599b4c3b177675404b1247fb12`)
adds only `CONFIG_PM_DEBUG` and its dependent `PM_SLEEP_DEBUG`. This exposes
`pm_wakeup_irq` and suspend logging; image 72 does not expose those files.

With PCIe wake temporarily disabled and the USB controller temporarily
unbound, two consecutive ten-second alarms produced 10.077 and 10.274 seconds
of suspended time (CLOCK_BOOTTIME minus CLOCK_MONOTONIC). Both woke on IRQ
216, `pm8xxx_rtc_alarm`, without rebooting. Fingerprint status still reported
one enrollment and no operation/lockout; both calibrated voice profiles,
mute and clean teardown passed afterward. Matching a physical finger still
requires the owner. All wake settings and USB networking were restored.

Other attempts woke early, including the first repeat on installed image 72
(4.470 seconds suspended). A private read-only GIC snapshot module found
IPCC pending after one early resume; that alone does not identify its sender
or prove causation. A snapshot at CPU_PM_EXIT showed that the pending timer
on successful RTC resumes appeared later during timekeeping restoration.
An attempt too close to boot also hit Bluetooth firmware-startup timeout.
Do not infer ten seconds of sleep merely from a successful suspend return.

The diagnostic module is unloaded and the phone is back on installed image
72. Scripts and logs are private under `/root/op13-dev/voice-ecns`; build
artifacts are in `out/power-wake-probe`. No automatic suspend is enabled.
CX/AOSS/DDR sleep counters remained zero; the deeper DDR-reset issue below
is unresolved, and physical power-key/modem wake tests remain pending.

## Measuring

- `qcom_stats` (debugfs, module `qcom_stats`, loaded by the session) is the
  ground truth for SoC sleep: `apss` (CPU subsystem collapse), `cxsd` (CX
  shutdown), `aosd` (AOSS sleep), `ddr` (self-refresh), and `ddr_stats` with
  per-frequency DDR residency (19.2 MHz ticks).
- `/sys/kernel/debug/pm_genpd/power-domain-*/idle_states` for cluster and
  system domain residency.
- Battery current from `qcom-battmgr-bat` is **negative while charging**
  and positive while discharging. With the cable in it is useless (the
  charger supplies the difference, and the USB `current_now` is a setting,
  not a measurement). Measure unplugged (`scripts/power-unplugged-test.sh`)
  or with the charger input suspended: writing 0 to
  `qcom-battmgr-usb/input_current_limit` (writable with
  `kernel/power/0002`) stops the input with USB data still up, so the gauge
  sees the whole draw; it stays stopped until the phone restarts (October
  19: writing a limit back and replugging the cable both left it off; a
  restart reloads the battery manager's firmware).
  USB connected this way adds only a few mA.
- The battery's **charge counter** (`qcom-battmgr-bat/charge_counter`,
  exported since October 15 by `kernel/power/0001`) is the firmware's
  coulomb count in 1 mAh steps, and it keeps counting through suspend. Dark
  and awake it fell 10 mAh in 361 s (100 mA) while `current_now` averaged
  88 mA, so `current_now` misses short peaks. Read it before and after a
  run for the average over sleeps the phone cannot report from.

## Unplugged, October 13

| State | Ours | Stock (OnePlus's power profile) |
|---|---|---|
| Screen on (lock screen, brightness 844 of 3515) | 198 mA, 871 mW | about 160 mA at that brightness |
| Always-on display | 150 mA, 659 mW | about 60 mA |
| Screen off, rails at boot maximum | 126 mA, 553 mW | about 10 mA |
| Screen off, rails synced | 77 mA, 338 mW | about 10 mA |

Stock's profile (`power_profile.xml`, LineageOS dodge tree): asleep 6.5 mA,
cellular paging 1.2, Wi-Fi idle 1.8, Bluetooth idle 1.7; display 93 mA plus
up to 202 mA at full brightness, 53 mA in ambient. NotebookCheck measured
stock at 0.28 W standby, 0.86-1.85 W display-on idle, about 1 W browsing on
Wi-Fi (22.5 h).

With the cable in and the input suspended, screen off and synced: 80 mA;
with the alert slider's polling, the sensor service, Bluetooth, Wi-Fi and
then the modem off as well, still about 75 mA. The floor is the SoC: the SoC
sleep counters (CX shutdown, AOSS sleep, DDR self-refresh) stay at zero in
every state, because the display subsystem stays powered with the screen
dark (MDSS_GDSC on, the bootloader's MDP clock running, its SVS vote on
MMCX, which pins CX at SVS too). Our scanout depends on the bootloader's
display setup and cannot rebuild it after a power-down; mainline's own
display driver (DPU 12.0, DSI and the 3 nm DSI PHY are in 7.3) can.

## Mainline display, October 13 evening

Image `native-persistent50-picture` (mainline DPU, the MDSS collapsing with
the screen dark, panel rails still up), unplugged and synced:

| State | Retained scanout | Mainline display |
|---|---|---|
| Screen on | 198 mA | 158 mA |
| Always-on display | 150 mA | 113 mA |
| Screen off | 77 mA | 86 mA |

CX shutdown, AOSS sleep and DDR self-refresh still never happened, so the
display was not the only blocker. With the screen off, the enabled clocks
under the XO (debugfs `clk_summary`) showed the rest:

- **UFS leaked a reference to all its clocks on every runtime resume**
  (`gcc_ufs_phy_unipro_core_clk` at 318 after an hour, growing by one per
  resume): `ufs_qcom_enable_lane_clks()` runs twice on resume and the
  disable once. With the counts stuck above zero, the UFS clocks, GPLL0 and
  the XO never stopped. `kernel/power/0003` makes the enable idempotent;
  on image `native-persistent51-ufsclk` the counts drop to 0 between bursts.
- The Bluetooth UART (`898000.serial`) keeps its clock while Bluetooth is
  on, and PCIe 0 (Wi-Fi) its aux clock; the alert slider's I2C bus
  autosuspends between polls. The ADSP and the modem sleep (their
  `qcom_stats` counters run) and released their proxy votes.
- The panel now powers down with the screen dark (`keep_power` off by
  default in `kernel/display/0001`; owner-checked picture after cold
  power-ups).

`scripts/power-unplugged-test.sh 120 radios` adds dark phases with
Bluetooth off, then Wi-Fi off as well.

Image 51 (UFS fix, panel powered down), unplugged: 138 mA screen on, 91 mA
always-on display, 76 mA screen off, 78 mA with Bluetooth off, 88 mA with
Wi-Fi off too; still no CX shutdown in any phase. The power domains with
the screen dark (debugfs `pm_genpd_summary`) showed why:

- **The display clock controller stayed runtime-active and kept MMCX
  voted**, with every display device suspended: the DSI PHY adds its iface
  clock with `pm_clk`, which keeps a clock prepared for good, and a
  prepared clock keeps its controller awake (`kernel/display/0007`
  prepares it in the PHY's own runtime callbacks).
- **The GPU clock controller stayed awake and kept MX and CX voted**, GPU
  idle: arm-smmu prepares its clocks at probe and only enables and disables
  them at runtime (`kernel/power/0004` unprepares them on runtime
  suspend).
- On image `native-persistent52-rpmclk` both controllers suspend with the
  screen dark and MMCX and MX are off; display and GPU work.
- **PCIe 0 keeps CX voted while the system is awake**: pcie-qcom holds a
  runtime PM reference from probe and powers down only in system suspend.
  So CX shutdown with Wi-Fi present needs system suspend (s2idle), as stock
  does.
- **s2idle works mechanically but Wi-Fi aborts it**: ath12k returns
  -EOPNOTSUPP from suspend because the station-probe patch set
  `supports_suspend = false` for Peach during bring-up. With it true
  (`out/native-persistent20-pcie-msi/ath12k-suspend`, installed in
  `/opt/oneplus13-wifi` with the previous module under `before-suspend/`)
  Wi-Fi suspends (it powers the chip off; resuming needed the fixes in
  "Wi-Fi through suspend" below).
- **Bluetooth failed suspends** at first: hci_qca waits for the
  controller's in-band sleep indication and timed out (-ETIMEDOUT); the boot
  log's IBS warnings ("WAKE_ACK in tx state 0", frame reassembly errors)
  are the same protocol trouble. Blocked across the sleep for now; an idle
  controller later suspended fine (below).

### Suspend to idle resets the SoC; suspend to RAM works

With Bluetooth blocked, s2idle reset the phone every time (into `boot_a`, no
log). Image `native-persistent53-pmdebug` (`CONFIG_PM_DEBUG`) narrowed it
down: `pm_test` `devices` and `platform` pass (every device suspends and
resumes through the noirq phase), WFI-only s2idle (cpuidle state 1
disabled) sleeps 45 s and wakes on the RTC alarm, and with the deep CPU idle
state enabled it resets within a 5 s sleep, with Wi-Fi unloaded and a DDR
vote held. So the s2idle path into the PSCI CPU and domain states kills it.
Suspend to RAM (`mem_sleep` `deep`, PSCI system suspend through Gunyah,
the kernel's default here) works: secondary CPUs off, RTC wake after 20 s,
clean resume, `suspend_stats` success. The shell's suspend adapter now uses
it. (PCIe wake on TLMM 104 woke an early s2idle try; it is the Wi-Fi chip's
WAKE#.)

### Suspend to RAM resets the phone unplugged (open)

The plugged-in success does not hold without the cable: unplugged, with
Wi-Fi connected the phone reset within seconds of entering suspend; with
the Wi-Fi driver unloaded it slept and reset about when the 120 s RTC alarm
should have woken it. Both times into `boot_a`, nothing logged (the kmsg
keeper cannot write before userspace thaws). The difference from the
plugged run is USB: connected, the USB controller stays a wakeup device in
suspend and keeps its domain and its CX vote (256) up; unplugged nothing
holds CX.

`scripts/deep-suspend-test.sh` reproduces it with the cable in: it unbinds
the USB controller (`dwc3-qcom`, as if unplugged; a USB soft-disconnect is
not enough, the controller stays up with its CX vote), unloads Wi-Fi,
blocks Bluetooth, logs which domains are on and the SoC sleep counters to
disk, suspends, then rebinds USB or reboots. Results (image 53):

| Test | Result |
|---|---|
| Baseline (UFS `spm_lvl` 3) | reset during the sleep |
| UFS `spm_lvl` 5 (link off) | reset during the sleep |
| PCIe disabled in the DT (image 54) | reset before suspending, right after the USB unbind |

Before suspending, with USB unbound, only PCIe 0 voted CX (64); the
remaining "on" domains (USB PHY and controller, UFS PHY, PCIe PHY) are
retention-capable and vote nothing. PMK8550's FAULT_REASON1 (PON_PBS + 0xc8) reads UVLO, but it stays set
across clean reboots, so it is latched from an older event, not these
resets.

**Solved (image `native-persistent57-pcieret`):** the reset is PCIe. With
the debug kernel, `pm_test` `devices` passes and `platform` (late and
noirq phases) resets, with USB unbound; with USB bound but not a wakeup
device it resets too, and holding CX (even at 256), XO or DDR through
suspend changes nothing. pcie-qcom keeps the link in L1 through suspend
(ASPM L1 on), but SM8750's GCC declared `pcie_0_gdsc` and
`pcie_0_phy_gdsc` `PWRSTS_OFF_ON`, so genpd cut them in the noirq phase
under the live link; a connected USB host, as a wakeup device, had kept
the domain tree up. With ASPM off (link to L2, full power-down) suspend
works; `kernel/power/0005` declares the two
domains `PWRSTS_RET_ON` as SM8550 and SM8650 do, and suspend to RAM works
with USB unbound, ASPM on, Wi-Fi loaded or not.

### Wi-Fi through suspend

Wi-Fi now comes back after suspend to RAM, connected or rfkill-blocked, and
across several suspends in one boot (reassociation and ping a few seconds
after resume). ath12k powers the chip off in `suspend_late` and boots its
firmware again in `resume_early`, keeping the MHI devices. Two things kept
it from finishing:

- The station probe dropped every FW_READY after the first ("no automatic
  recovery"), so the restart path never ran and `pci_pm_resume` timed out
  waiting for `restart_completed`. `kernel/peach-ath12k-suspend.patch`
  lets a later FW_READY take ath12k's normal restart path (calibration is
  not repeated: its DMA chunks are reused and the probe runs once) and
  sets `supports_suspend`.
- QRTR never came back. In this kernel the core sends the host's HELLO
  once, when an endpoint registers, and the name service no longer answers
  a remote HELLO. With the MHI devices kept, the endpoint survived while
  the firmware rebooted; the firmware's new HELLO (the one packet that
  arrived) went unanswered, so it never announced the WLAN QMI service.
  `kernel/qrtr-mhi-new-endpoint-on-resume.patch` makes `qrtr-mhi`
  unregister its endpoint when it resets the channels in `suspend_late`
  (as `remove()` would) and register a new one in `resume_early`, which
  sends the HELLO and clears the stale servers. The boot-time
  calibration restart worked all along because a full MHI power-down
  removes and re-probes `qrtr-mhi`.

Both modules are in `/opt/oneplus13-wifi` (previous files under
`before-resume/`, `before-dbg/` and `before-clean/`). Without a WoWLAN
configuration mac80211 stops the interface for suspend, so the phone
disconnects and reassociates on every resume; staying associated through
suspend (wake on packets, as stock does) needs ath12k WoW for Peach.

Still open in suspend:
- Bluetooth suspends (an idle controller passed with `KEEPBT=1`). Its
  peripheral core used to never sleep on its own; patching it as stock
  does (`kernel/peach-bluetooth-peri-patch.patch`) gives working in-band
  sleep in both directions. Image `native-persistent58-btwake` adds
  UART14's RX as a wake interrupt; suspend with Bluetooth and Wi-Fi on
  passes there, BLE wake itself is untested. See [Bluetooth](bluetooth.md).
- CX shutdown, AOSS sleep and DDR self-refresh still never happen in these
  suspends (cable in, charging); an unplugged run decides whether the
  charger is what holds them. The modem and ADSP do sleep (their
  `qcom_stats` counters run; CDSP and SOCCP are not running). PCIe 0 holds
  them (next section). A test that removed the endpoint and unbound its
  power sequencer (`deep-suspend-test.sh` `NOPCIE=1`) reset the phone
  during the removal, before suspending; do not repeat it as is.

### PCIe link-down suspend, and DDR sleep resets the phone (open)

pcie-qcom in 7.3 does take the link to L2 and power the controller down
in system suspend (`dw_pcie_suspend_noirq`), but only when every device
on the bus is in D3hot. The root port never is: it advertises Hot-Plug
(SltCap HotPlug+ Surprise+) and without native pciehp
`pci_bridge_d3_possible()` refuses it (a debug image logged the root port
at `PCI_UNKNOWN` with `bridge_d3` 0, the endpoint in D3hot). So the link
stays up in L1 with the controller, its clocks and its CX vote on.
`kernel/power/experimental/0001` clears Hot-Plug for a root port whose
device is in the devicetree; with it (image `native-persistent61-nohpc`)
the root port reaches D3hot, the link goes down (the chip, powered down by
ath12k, does not acknowledge PME_Turn_Off: "Timeout waiting for L2
entry", harmless), and on resume the link retrains and Wi-Fi reconnects.

That suspend works only before the interconnect and rpmhpd sync (about
58 s after the session starts). After it, with PCIe no longer holding
anything, every such suspend resets the phone (three of three). Holding
things through suspend narrows it down:

| Held through suspend | Result |
|---|---|
| nothing | reset |
| a DDR vote (`icc-hold` on `ufs-ddr`, always tag) | survives |
| XO (`clk-hold` on UFS `ref_clk`, `LN_BB_CLK3`) | reset |
| CX at level 64 in both sets (rpmhpd floor, image 62) | reset |
| no HLOS ACV vote, as stock's `sun.c` (image 63) | reset |

So DDR's own low-power entry, once Linux votes nothing for it, kills the
SoC, independent of CX and XO. Until that is understood the experimental
patch stays out of the images (with it, unattended suspend would reset).
Remaining differences from stock's interconnect driver are small (QUP
BCMs keepalive in mainline; IP0 absent). The PMIC's reason registers
(PON_PBS 0xc0-0xcf) read zero after these resets, so they do not say
which reset it is.

#### October 15, early morning: production suspend is reliable; the awake floor is the gap

`scripts/suspend-wake-survey.sh` suspends repeatedly with an RTC alarm,
USB unbound as if unplugged, and logs per sleep how long it lasted, the
wakeup sources whose counts changed and the interrupts that fired (image 83
has no `pm_wakeup_irq`). In the production configuration (DDR floor, Wi-Fi
and Bluetooth on):

- The ultrasonic fingerprint sensor raised its own interrupt about once a
  minute with nobody touching it and woke the phone (3 of 6 sleeps ended
  early). Waking on it is now opt-in (`oneplus13-fp wake_on_irq`).
- Right after boot (first minutes) the modem's start-up traffic ends sleeps
  early; later it does not.
- Soak, 20 sleeps of 300 s in one boot: no reset, no hang; 17 full, 3 ended
  early by modem or Wi-Fi traffic (glink/IPCC and Wi-Fi interrupts), not by
  a stray source. Wi-Fi and the modem were fine afterwards.
- CX and AOSS never sleep (`cxsd`, `aosd` 0), also with the PCIe link down
  (`pci-d3-root`): with DDR held at its floor, CX stays up for it. Stock's
  CX collapses as often as its DDR sleeps (1660 against 1676), so no deeper
  suspend comes before the DDR wake hang is solved.

**Suspend current, measured (October 15, 05:31-05:52):** four production
suspends of 302 s each (DDR floor, Wi-Fi, Bluetooth and the modem up, USB
unbound, charger input stopped), every one woken only by its RTC alarm.
The battery's charge counter fell 14 mAh over the 1241 s run, 40.6 mA on
average; without the run's 33 s awake (at 100 mA) the phone draws about
39 mA asleep (plus or minus 3 mA at the counter's 1 mAh steps). Dark and
awake it draws 100 mA by the same counter. So the suspend adapter will cut
a dark phone's drain about 2.5 times; the rest of the gap to stock is CX,
which never collapses while the DDR floor holds (`cxsd` stayed 0, `apss`
counted about 100-140 CPU subsystem collapses per sleep).

With the charger input stopped (USB data up), dark and awake, the phone draws
88 mA by `current_now` (100 mA by the charge counter); the always-on display adds about 20 mA (108 mA) and the lit lock
screen at night brightness 24 mA (112 mA). Stock suspends in those states
(about 10 mA dark, 53 mA in ambient by its power profile), so the gap is
the awake floor: enabling the suspend adapter (`adapter/suspend.py`) is the
next large saving, once the owner has checked the power-key and modem
(call, text) wakes. What can be seen without the owner: the power key
(`pon@1300:pwrkey`), the RTC and the battery manager's USB and wireless
supplies have `power/wakeup` enabled, so their drivers arm them at suspend;
the RTC demonstrably wakes. The modem's SMP2P lines are not wake sources,
but calls and texts arrive over GLINK through IPCC, and the soak's early
wakes without a wakeup source came with exactly that traffic. Morning test:
suspend dark on battery, then the power key, a text and a call from an
approved number, each must light the screen.

#### October 15, early morning: the hang needs DDR's own vote, nothing else

`scripts/ddr-try.sh` runs the runtime reproduction unattended: in a boot
without Wi-Fi (its start script made non-executable for one boot, since
`native-reboot` clears the skip marker) and with the DDR floor unloaded, it
turns the screen off, unbinds USB and logs the SoC sleep counters and DDR
low-power counts to disk every 2 s (or every 0.1 s with `FAST=`), then
rebinds USB. Test kernels 84 and 85 (RAM only) add the interconnect debugfs
test client (votes between named nodes such as `llcc_mc@interconnect-1`
and `ebi@interconnect-1`) and a `sleep_hold` parameter in the BCM voter
that keeps a minimal vote for the named BCMs in the sleep set.

| Held in the sleep set | Result |
|---|---|
| nothing | reset within 2 s of the first idle (with 0.1 s sampling keeping a CPU busy, no reset until it stops) |
| stock's MC4/SH5 fast-path votes (`kernel/tools/rsc-vote.c`) | reset |
| ACV only (`sleep_hold=ACV`) | reset |
| `llcc_mc` to `ebi` at 1 kBps (MC0 and ACV, no SH0) | survives 60 s |
| MC0 only (`sleep_hold=MC0`) | survives 60 s |

So the system cache fabric (SH0) may collapse, ACV and the fast-path BCMs
do not matter, and the failing step is DDR's own low-power transition: the
first one kills the SoC, before any DDR low-power entry is ever counted. The
LLCC slice table matches stock's (`retain_on_pc` off for the CPU slice on
both). Nor is it firmware data Linux overwrote: all 49 fixed regions in
stock's `reserved-memory` (AOP, cmd-db, hypervisor, the `lost_reg` areas and
the rest) lie inside regions image 83 reserves too; the 15 stock regions
without a fixed address are HLOS driver pools. Nor does LLCC programming
differ: downstream's `llcc-qcom.c` writes the same TRP registers at probe
(ALGO_CFG1-8, PCB_ACT, SCID_DIS_CAP_ALLOC, WRSC_EN, WRSC_CACHEABLE_EN) as
mainline's, and stock's AOP message `{class: ddr, res: drvs_ddr_votes}` is
`qcom_stats` reading DDR vote statistics, not a setting. The CRM driver's probe writes nothing that matters for the PCIe
block; reading the CRM blocks needs their power domains up and is still
open.

#### October 15 night: what stock votes when DDR sleeps

Stock OxygenOS (16.0.10.501, rooted) traced over 4.5 minutes unplugged with
the screen off (`out/stock-sleep-20261015`: tracefs `rpmh` and `crm`
events, `qcom_stats` before and after, cmd-db). DDR reached low power
1663 times (LPM `0xd4`, 52% of the time; `0xd3` never; `0x11` 13 times),
CX collapsed 1660 times, AOSS slept 3991 times, and every wake worked.

The apps RSC sleep set in place at 21 of 24 system suspends (one TCS, 11
commands):

| Resource | Sleep | Wake |
|---|---|---|
| MC0 (DDR) | 0 (commit, not valid) | x 1133, y 1823, response |
| SH0, SH1, SN0, CN0 | 0 | SH0 1618/4666, SH1 0/1, SN0 1/1, CN0 0/1 |
| MC4, SH5 (CPU fast path) | 0, **valid** | 0/1 |
| ACV | 0 (when present) | **bit 1** (0x2) |
| ldof1 (L1F 0.88 V: UFS PHY, CSIPHY) | off, LPM | on, HPM |
| ldog3 (L3G 1.2 V: UFS PLL, DSI and USB PHYs, CSIPHY) | off, LPM | on, HPM |

So stock's DDR sleep vote is zero too, and DDR still wakes. No ARC
(cx/mx/ebi) commands appear in its sleep or wake TCS during the trace: its
rail votes do not change between sets. The other suspends had MC0/SH0 at
1/1 (2) or 208/1208 (the first, just after screen off). The differences
left on the apps RSC side, none tested yet:

- **ACV.** Downstream `sun.c` (`out/crm-survey/msm`, sparse-fetched) gives
  the HLOS ACV no enable mask, only `perf_mode_mask = 0x2`; stock's trace
  shows bit 1 in perf mode and 0 otherwise. Mainline `sm8750.c` sets
  `enable_mask = BIT(0)` whenever DDR carries any vote, so our wake set has
  ACV bit 0, a bit stock's apps never set. (Image 63 dropped ACV entirely
  and still reset, so it is at most one part.)
- **MC4 and SH5.** Stock writes them every flush (sleep 0 with the valid
  bit, wake 0/1); Linux never touches them, so the apps DRV keeps whatever
  the bootloader left.
- **QUP0-2** are keepalive in mainline, not in downstream.
- L1F and L3G stay on through our sleep (mainline regulators vote active
  only). That costs power, not a hang.

The CRM hardware voters are the other side: stock's PCIe CRM votes MC0,
SH0, SH1 and SN4 (crm nodes 0-3) at 1/1 in power state 1 and 0 in states 0
and 2-4, plus a level of 1 (state 0) or 2 (state 1) on its ARC; the display
CESTA votes only while the panel runs. Next on Linux: read our TCS 3-6 in the
same state as the quick reproduction and diff against this table, then try
stock's MC4/SH5 votes and ACV bit 1 with the floor unloaded.

#### October 16, with the owner present: two more stock differences, no change

Our apps RSC sets read with the screen dark (`scripts/rsc-tcs-read.py`,
image test107, DDR floor on) against stock's table above: sleep MC0/SH0 at
the floor (x 1, y 208), **CN0 voted (y 1, valid; stock 0)**, SN0 and QUP1
0, no ACV; wake MC0/SH0 x 1 y 4512 and **no ACV (stock: bit 1)**. Each
difference tested with the October 14 reproduction (Wi-Fi up,
`pci-d3-root`, floor unloaded, a 20 s alarm; modules rebuilt for probe21):

| Change | Result |
|---|---|
| stock's ACV: wake bit 1, sleep 0 (`rsc-vote res=ACV sleep=0x60000000 wake=0x60000002`) | reset; the breadcrumb held the plain alarm time (no Linux resume ran) |
| CN0 free in sleep: Bluetooth blocked (its UART votes the config NoC 3000/3000 in all sets) and the slider/cover I2C (`9a4000.i2c`, 1/1) unbound; PCIe drops its CPU path at suspend | reset |

(The first CN0 try aborted on Bluetooth's UART wake line, GPIO 27, still
armed with Bluetooth blocked; its `power/wakeup` off for the second.) Also:
the quick reproduction without Wi-Fi no longer works on image 88 and later:
the PCIe controller binds without Wi-Fi now (the chip enumerates without its
driver) and votes DDR at 500 MB/s peak in all sets, so DDR never tries low
power; its driver forbids unbinding, and powering the endpoint off in that
boot (`NOPCIE=1`) reset the phone before any suspend. Left: the CRM voters,
the MC0 wake command's response flag (the reader prints data, not MSGID),
and firmware (AOP/hypervisor) configuration.

#### October 15 evening: the DDR wake hang also hits at runtime; DDR floor

The no-Wi-Fi reset narrowed down by hand, without suspend: screen off
survives; unbinding USB then resets the SoC within 5 s. With 1 MB/s held
on the PCIe memory path (`icc-hold`, all sets) the same steps survive. With
Wi-Fi never started, the display off and USB gone, DDR's only voters are the
two CPU bandwidth monitors, and they vote the active and wake sets only. So
as soon as the CPUs idle into the RSC's sleep set, DDR goes to low power and
the wake out of it dies. This is the deep-sleep wake hang, reached through
plain idle.

Normal boots were protected only by Wi-Fi's PCIe vote. A failed Wi-Fi start,
skipped on every later boot by its marker, would have made the phone reset
whenever the screen was off and USB unplugged. `start-native-power.sh` now
holds the same 1 kBps itself before it releases the boot votes
(`kernel/tools/icc-hold.c` as `extra/icc-hold.ko` in the private module tree:
`dev=1c00000.pcie path=pcie-mem avg=1 peak=1`). That costs nothing, since DDR
never sleeps today anyway, and it comes out once the wake hang is fixed. Holding
the AOSS knob `prevent_ddr_collapse` (debugfs `qcom_aoss`) instead of the
floor did not help: the same steps reset within 5 s. So the failing step is
not DDR's full collapse, or AOSS does not honour that knob here. The
sleep and wake sets do reach the hardware: `scripts/rsc-tcs-read.py`
(read-only, apps RSC DRV2, v3.8 layout: TCS 0-2 active, 3-4 sleep, 5-6 wake)
shows the BCM commands with cmd-db names (MC0 0x50000, SH0 0x50004, CN0/CN1,
QUP1, ACV 0x50068), and a sleep-only vote on a QUP path changed QUP1's sleep
entry after the next idle flush. So `rpmh_flush` works. The wake set's DDR,
SH0 and CN1 commands also request responses (MSGID bit 8, 0x10108), so the
RSC waits for DDR before releasing the CPUs. What fails is the wake from
DDR's sleep state below Linux. Also matching stock: the CPU and domain idle states
(PSCI parameters 0x04, 0x1000054, 0x200c354), the apps RSC register layout
(downstream uses the hardware-channel layout only for RSCs without a power
domain) and the flush on the RSC power domain's PRE_OFF. Neither driver
programs the RSC's next wakeup without a CONTROL TCS, and stock's
`qcom,tcs-config` has none either. The CRM voters cannot matter in the
quick reproduction (no PCIe, display off). The AOP messages in stock's first-stage
vendor modules (514 in `vendor_boot`'s ramdisk) are `clock gpu_noc_wa`,
`clock qdss`, `ddr freqsync`, `ddr pasr` (partial array self refresh),
`ddr drvs_ddr_votes`, `image load_state`, `volt_flr zero_temp` and debug
classes (`lpm_mon`, `misc_debug`). Mainline sends `load_state` and
`volt_flr`, and none of the others looks like a wake requirement.
`vendor_dlkm` is not extracted yet.

A lead for the hang itself: stock's apps RSC has one more command set than
ours. Its `qcom,tcs-config` adds a fast-path TCS (type 4), which stock's
`qcom,dcvs-fp` uses for the CPUs' own DDR and LLCC votes on separate BCMs
(`MC4`, `SH5`). Mainline has no fast path; our CPU votes come from the two
bandwidth monitors on the regular BCMs, active and wake sets only. Together
with the CRM voters (PCIe and display CESTA), that is what stock's DDR
voting has and ours lacks. The quick reproduction without suspend (no
Wi-Fi, floor module unloaded, screen off, USB unbound: reset within 5 s)
makes each attempt cheap. Downstream sources for the CRM side, sparse-fetched from
OnePlusOSS/android_kernel_oneplus_sm8750 (branch
`oneplus/sm8750_b_16.0.0_oneplus_13`) into `out/crm-survey/msm`:
`drivers/soc/qcom/crm-v2.c`, the CRM-aware
`drivers/interconnect/qcom/bcm-voter.c` (a voter with `qcom,crm-name`
writes per-power-state bandwidth votes with `crm_write_bw_pt_vote`, which the
hardware applies as the PCIe link or the display changes state),
`rpmh-rsc.c` and `dcvs/dcvs_fp.c`.

#### October 15 evening: a boot without PCIe is not a valid test yet

To see whether DDR sleep can wake at all without PCIe in the picture
(stock lets PCIe drop its DDR vote through its CRM voter, mainline powers
the controller down mid-suspend), one boot skipped Wi-Fi (the
`wifi-starting` marker, set before a sysrq reset because native-reboot
clears markers). The PCIe controller then never binds (no PHY module) and
holds no interconnect vote. The phone reset before suspend: the test log
stops after its first line, before "usb unbound", and the resume-trace
register was unchanged, unlike every earlier failing run. The controller
retries its deferred probe on every bind or unbind, so the USB unbind is
the suspect, but a second run with its `driver_override` set to `none`
(no more probe attempts) reset at the same point. So in a boot without
Wi-Fi, the display-off or USB-unbind step itself resets the SoC, which is
a separate problem to find before this comparison works. CRM side still
open. Stock's `{class: ddr, action: freqsync}`
is downstream `qcom_stats` refreshing DDR statistics before a read, so it
is not a sleep requirement.

#### October 15: the wake hangs before any Linux code runs

`kernel/power/tools/resume-trace` (out-of-tree module: `make -C
out/linux-op13 M=$PWD`) leaves breadcrumbs in the PMK8550 RTC's alarm
register (0x6240, kept across warm resets, written over SPMI only on the
resume path, after the wake alarm fired): 0xa5000021 at syscore resume, the
first Linux code after the firmware returns, up to 0xa5000025 after the
post-suspend notifier. A normal 20 s suspend (PCIe holding DDR) left
0xa5000025. The failing DDR-sleep suspend (`pci-d3-root`, 20 s alarm,
reset 86 s after starting) left the plain alarm time 0x02d10842: **not even
syscore resume ran**. With the earlier timing (reset about 50 s after the
wake event), the hang is in the firmware's wake path out of DDR low power
(PSCI/hypervisor/AOP), so the missing piece is state Linux leaves before
suspend, not a driver's resume. Stock sends a few AOP QMP messages mainline
does not (from its vendor modules: `{class: ddr, action: freqsync}` in
qcom_stats, `{class: bcm, res: ipa_pc, val: 1}` in ipam, lpm_mon debug
classes); IPA cannot matter (the no-modem run reset too).

#### October 14 evening: the first wake from DDR sleep hangs

Image 78 reproduces it without a new boot image: `out/pci-d3-root`
(bring-up module) clears the root port's hot-plug flags and sets
`bridge_d3` at run time, as the experimental patch does at enumeration.
`icc-hold` gained a `tag` parameter, and `out/arc-floor` votes ARC levels
into the apps RSC's sleep set. `deep-suspend-test.sh` gained `MEMSLEEP`
(s2idle) and logs the DDR LPM counters after resume. All runs after the
sync, Wi-Fi loaded, Bluetooth on (`KEEPWIFI=1 KEEPBT=1`):

| Run | Result |
|---|---|
| nothing held, 120 s and 300 s alarms | reset |
| suspend to idle instead of PSCI system suspend | reset |
| DDR 1 kBps, always tag | survives (DDR at 200 MHz throughout, no LPM) |
| DDR 1 kBps, active and wake sets only | reset |
| DDR 1 kBps, sleep set only | survives |
| modem stopped after boot | survives (DDR LPM count still 0) |
| modem radio off (`low-power` operating mode) | reset |
| modem never started (session guard) | reset |
| MX and EBI at retention in the sleep set (stock's floor) | reset |
| cx, mx, mxc, ebi, lcx, lmx at retention in the sleep set (stock's full floor, `arc-floor` `sleep_only` for all six, loaded after the sync), 20 s alarm | resumed, but woken after 2 s (no wake IRQ recorded, likely the modem) and DDR LPM count 0 |
| the same, 120 s alarm | hung: no reset, no wake from the alarm or the power key; owner's forced restart |

A deliberate sysrq reset reaches the next kernel in about 5 s, so the
times between suspend entry and the next boot place every reset about
50 s after the first wake event: 70 s into a 20 s alarm, 170 s into a
120 s alarm, and about 55 s with the modem running, whose own traffic
wakes the system within seconds. The SoC does not reset when DDR goes
down; the first wake out of that state hangs, and something (a watchdog)
resets about 50 s later. It does not depend on the modem, the IPA, the
wake source, the suspend path (s2idle or system suspend), the wake-set
DDR vote, or CX, MX and EBI floors (CX in image 62 was floored in all
three sets). What the sleep set needs is a DDR vote of its own.

That is what production suspend already has: with the link up, pcie-qcom
keeps 1 kBps on its memory path through suspend (`qcom_pcie_suspend_noirq`),
so DDR stays at 200 MHz and the phone survives. Stock floors cx, mx, mxc,
ebi, lcx and lmx at RETENTION through its ARC regulators' minimum level;
mainline votes hlvl 0 (off in cmd-db) for the unused ones. Flooring MX and
EBI alone did not help; the full set (October 14, late night) turned the
reset into a hang without any reset, so the floor is not the missing piece
either. (A stale `arc-floor.ko` without `sleep_only` on the phone took the
parameter silently, insmod ignores unknown parameters, and wrote wake
votes of 0 on all six rails; the phone was rebooted before any suspend.
Check `modinfo -p` before loading a bring-up module. `sleep_only` does not
make `arc-floor` safe on a rail that rpmhpd votes: its sleep vote replaces
rpmhpd's instead of adding to it. On October 15 a sleep-only MXC vote at
retention lowered MXC under video's and EVA's level, camcc's PLL6 failed to
lock, and the phone hung on its next reboot. Floors on those rails belong in
rpmhpd, as in `kernel/power/experimental/0002`.) Stock also votes MC0,
SH0, ACV and IP0 through hardware CRM voters (PCIe and display CESTA,
`crm-v2`), which mainline does not model. Next: the full stock floor set,
then the CRM side; a module that logs resume progress to PMIC SDAM (it
survives warm resets) would show where the wake hangs.
- The suspend adapter (`adapter/suspend.py`, for
  `/root/.config/omarchy-mobile/suspend`) keeps Bluetooth on and refuses
  kernels before build #114 (image 57), which reset in suspend. **Installed
  October 15 after the owner's wake test on image 86:** seven sleeps on
  battery, no failure; the power key lit the screen, a text woke the phone
  and arrived (texts post a notification and do not light the screen, by
  the shell's policy), a call woke it and rang. Two findings on the way:
  the battery manager's status does not follow the cable ("Discharging"
  in 468 of 487 samples plugged in and charging, "Charging" unplugged), so
  the adapter now goes by the supplies' online flags only; and the shell
  never sleeps under the always-on clock on this phone (the profile leaves
  ambientSleep off, as the display driver turns the panel off in suspend),
  so with the always-on display on the phone stays awake. Wake reasons read
  "unknown" then: that kernel had no `/sys/power/pm_wakeup_irq`
  (`CONFIG_PM_SLEEP_DEBUG`; `kernel/sleep-debug.config`, in `boot_a` since
  test107 on October 16).
- **Sleeping under the always-on clock (October 16, on).** The panel
  keeps the clock through suspend (`kernel/display/0009`: held in idle mode
  while the host is off, its power mode read back on resume) and the
  adapter wakes for each minute (`OMARCHY_MOBILE_MINUTE_TICK`): it writes
  the file, waits until the GPU has been quiet for 0.2 s with a display
  frame after its last work (`gpu-irq`, then two `msm-kms`; the DSI host's
  interrupt is for commands only) and sleeps again: 0.25 s awake a minute
  (a fixed 1.5 s wait at first). The clock's pocket check (tilt, light,
  proximity) lets its sensors go meanwhile (`omarchy-mobile-sensors-paused`,
  as the Pixel's adapter pauses its sensor service): the sensor hub's
  samples woke every suspend within 12 ms, and libssc's no-wakeup delivery
  did not stop that. A suspend aborted by a wake event ("Wakeup pending",
  EBUSY) is tried again. `scripts/ambient-sleep-test.sh SECONDS [dark]` runs
  one adapter sleep with USB unbound (wake sources, interrupts, time awake
  per wake). Results: 252 s asleep of 253 with four ticks; the shell's own
  loop (`ambientSleep` on) slept 233 s under the clock, four ticks, and the
  compositor showed the current minute after; with the sensors let go, ten
  of ten 60 s sleeps under the clock ran to their alarm. Some sleeps still
  end early with `pm_wakeup_irq` empty (test107): no armed wake interrupt,
  so a message from the modem or a DSP over IPCC/glink (those interrupts
  wake the SoC without being wake sources), as in dark sleeps; the shell
  holds 10 s and sleeps again. The adapter waits 1.5 s after the sensors
  let go: the hub sent samples for a moment (one early wake 14 s into a
  sleep that began 0.5 s after the pause). A `dsi_err_worker: status=4` (a DSI FIFO status)
  shows once in most runs on resume, with no effect seen. Current under the
  clock, unplugged, is still to be measured (the test with the cable out).
  A test once left `/run/oneplus13-suspend-allow-charging` behind and the
  shell slept the phone for 81 minutes with USB unbound: tests now allow
  the charger for their own call only (`OP13_SUSPEND_ALLOW_CHARGING=1`).
- **Mobile data wakes the phone (October 16).** The IPA's wake interrupt
  works: with a request over mobile data (`qmapmux0.0`) waiting on its
  answer, two dark sleeps ended on `[254] ipa` and both answers arrived
  (`scripts/data-wake-test.sh`, USB unbound; a control sleep without one
  ended on an unnamed modem/DSP wake). So pushes over mobile data can reach
  a sleeping phone, as the Pixel's adapter arranges for Android's
  connections in deep sleep. Wi-Fi cannot: ath12k powers the chip down in
  every suspend (it leaves the network, `DEAUTH_LEAVING`, and joins again
  on resume, also at each minute of the always-on clock). Android runs on
  demand here (Waydroid's session is stopped until an Android app opens).
  The suspend adapter now does what the Pixel's does while microG's push
  connection (port 5228) is up: Wi-Fi off for the sleep (not with the
  hotspot on), Android's connections closed so they open again over mobile
  data, a wake every 10 minutes for microG's heartbeat, a wake with mobile
  data packets reported as "network", and Wi-Fi back (Android's connections
  moved onto it) when the screen lights (power key, or the display hook's
  `--wifi-back`) or for a background check over Wi-Fi
  (`scripts/push-sleep-test.sh` on the phone: Wi-Fi off, uplink on
  `qmapmux0.0`, back on after a 60 s sleep's alarm). Without that
  connection nothing changes: Android dozes out of sight and its apps
  reopen nothing (Signal's and another app's sockets stayed closed), and
  microG here had no push connection until the owner turned on its
  Google device registration and cloud messaging (October 16): it then
  connected to port 5228, and a sleep moved it onto mobile data ("moved")
  and back onto Wi-Fi after.
- **The modem's dormancy reports (October 16).** With mobile data
  carrying the uplink, three dark 60 s sleeps in five ended within 24-42 s
  on unnamed wakes: ModemManager's debug log showed QMI WDS event reports
  with Dormancy Status, one each time the data link went active and one
  when it went dormant about 10 s later (14 of them against 3 NAS System
  Info in the window). ModemManager asks for them and only logs them;
  Android's radio layer filters the same report while the screen is off.
  `adapter/modem/mm-quiet.c`, preloaded by `modemmanager.sh`, keeps that
  switch off: no dormancy reports with traffic after it, and four sleeps
  in five ran to their alarm (the early one 37 s into the first, just
  after the connections moved).

#### October 19, 22:05: neither PASR nor the wake vote

Two more candidates for the DDR wake hang, with the owner present:

- **PASR (partial array self-refresh).** Stock's `mem-offline.ko` sends
  the AOP `{class: ddr, event: pasr, addr_hi, addr_lo, refresh: on|off}`.
  If the bootloader had told the AOP not to refresh memory that stock keeps
  offline at boot, a kernel using it from the start would lose it at the
  first self-refresh, and wake into a hang. But none of vendor_boot's eight
  Sun (sm8750) DTBs has a `qcom,mem-offline` node, only the Kera and Tuna
  ones do. So stock's OnePlus 13 never sends these messages: ruled out.
- **The wake set's DDR vote.** Ours asks MC0 for a high peak (y 4512, the
  CPU bandwidth monitors), where stock's asked about 1823; a jump from self
  refresh straight to a high frequency could be what hangs.
  `scripts/ddr-wake-vote-test.sh` unbinds both bandwidth monitors, lets the
  root port reach D3 (`pci-d3-root`) and unloads the floor before a 20 s
  suspend. Before it, the wake set held no MC0 command at all (0x50010,
  0x50030 and 0x50044 only), and the phone still reset about 50 s after the
  alarm, as every earlier run. So the wake vote is not it either.

Left: the CRM hardware voters (PCIe and display CESTA) and firmware
configuration.

#### October 19 night: sleep current measured with the cable in

`scripts/plugged-sleep-power.sh` stops the charger input (the gauge then
sees the whole draw; USB data stays up, the gadget soft-disconnects) and
reads the charge counter over 20 minutes of sleeps (root's adapter, the
charger allowed for its own calls only). Battery 97-93%, the desktop as
an unprivileged user, each run asleep for more than 99% of its time
(`scripts/plugged-sleep-ab.sh 20`):

| Sleep | Average |
|---|---|
| dark, Bluetooth on | 32 mA |
| dark, Bluetooth off | 29 mA |
| always-on clock, Wi-Fi on | 53 mA |
| always-on clock, Wi-Fi off | 53 mA |

The counter's 1 mAh steps make that +-3 mA, and the method drifts over a
night: the same dark sleep read 44 mA at 06:00 (and 44/41 with a phone-key
wake device and its suspend scan, back to back: no cost there). So dark
sleep is 30-44 mA now (39 on October 15), only adjacent runs compare, Bluetooth costs about 3 mA asleep (the Pixel's
4.4), and ath12k's rejoin at each minute of the always-on clock costs
nothing measurable; the clock itself about 21 mA (the panel held in AOD).
Traps: the input stays stopped until the phone restarts; a full
battery's counter holds and then jumps; the allow-charging file lets the
shell's own loop sleep the phone too, and the two raced (EBUSY, minutes
awake), so tests allow the charger by the environment.

## Findings and changes

1. **DDR pinned at its top frequency.** Until every interconnect provider has
   synced its state, the interconnect core keeps every node at the maximum
   vote; DDR ran at 4224 MHz for the whole boot. Two providers wait for the
   crypto engine (no driver) and two for the CPU bandwidth monitors (driver
   not loaded). The display scanout, the other user of the boot votes, voted
   nothing. Now:
   - `oneplus13-scanout` holds an `mdp0-mem` vote while the display is enabled
     (2.4 GB/s average, 4 GB/s peak for 120 full frames a second) and drops it
     once the panel sleeps; its read-only `bus_vote` parameter says so.
   - `scripts/start-native-power.sh` (from the session, 45 s after start)
     loads `icc-bwmon` (CPU-to-DDR bandwidth follows measured traffic) and
     `qcom_stats`, then forces `sync_state` (`state_synced`) on the providers
     still waiting, only when the scanout reports its vote.
   - Result: screen on, DDR at 1353 MHz instead of 4224 MHz; screen off, 35%
     at 547 MHz and the rest at 1353 MHz.
2. **Cluster power-down** (stock "ret-pll-off", upstream `cluster_cl5`):
   clusters off 77% (cluster 0) and 98% (cluster 1) of an idle screen-off
   period.
3. **APSS collapse** (stock "apps-pc", upstream `domain_ss3`): the CPU
   subsystem collapses and the RSC hands RPMh its sleep votes; about 3700
   collapses in the first minute after boot, modem running. The always-on
   memory-mapped timer is the broadcast timer.
4. **Touch** reports on its interrupt and sleeps while the screen is dark
   (display hook).
5. **TE interrupts on demand.** The scanout kept the panel's TE interrupt
   unmasked and held a vblank reference for good, so a CPU woke 120 times a
   second with the screen on and nothing changing. TE is now unmasked only
   while DRM has vblank users (the compositor's frames, early flips) and
   masked 5 s after the last; at rest TE is off about 80% of the time (the
   shell redraws a few frames every 30 s).

6. **Wi-Fi power save** (ath12k): on, by NetworkManager's default
   (`adapter/NetworkManager-oneplus13.conf`, `wifi.powersave=3`); the saved
   connection had its own `disable`, now `default`. A minute of pings: no
   loss, about 5 ms to the gateway; Wi-Fi interrupts down to about 14 a
   second.
7. **Always-on display** in the panel's idle mode ([panel](panel.md)).

Items 1-5 went in with `native-persistent30-idle` (installed October 13), after
a ten-cycle screen off/on soak with the modem up and the owner's check of
scrolling, apps and power-button wake; 7 with `native-persistent35-aod`.

## Rails (rpmhpd), October 13: votes in place, the sync saves 49 mA

Until rpmhpd syncs its state it holds every rail at its boot maximum, in the
active and the sleep set, so CX never collapses (`cxsd` count 0). It waits on
three clock controllers: camcc, cambistmclkcc and videocc.

- **Votes.** `kernel/sm8750-oneplus13-power.dts` (in
  `native-persistent39-watchdog`, RAM-tested) puts GCC on CX: the GDSC driver
  then makes the GCC GDSCs CX subdomains, and their devices' votes reach CX
  (USB nominal; UFS and PCIe low SVS by OPP, UFS nominal while devfreq runs it
  at 403 MHz). Before, CX's only children were MMCX and the GPU's CX GDSC. The
  display holds the bootloader's MDP clock (337 MHz: SVS in the MDP table)
  and DSI byte clock (170.4 MHz at 1363.2 Mbps a lane: low SVS) for good, so
  the display-probe device on MDSS_GDSC carries `required-opps = svs`: MMCX
  128 instead of dispcc's 64. Every running block's clock matched its vote.
- **Sync works.** Loading the three clock controllers syncs rpmhpd
  (`state_synced` 1), and everything kept working: display frames, the GPU
  (222-342 MHz), Wi-Fi, a 200 MB synced UFS write (660 MB/s), all four camera
  IDs, the ADSP and the modem; no kernel warnings in five minutes.
- **It saves power.** Unplugged, screen off: 126 mA with the boot maximums,
  77 mA synced (553 to 338 mW). The plugged-in A/B first read as a cost
  because the gauge counts charging as negative; read correctly it showed
  the same saving. (The ADSP's `q6v5 ready` interrupt, about 5.6 a second,
  fires with or without the sync.)

## Still open

- Rails: sync at boot; then `clk_ignore_unused`/`pd_ignore_unused`/
  `regulator_ignore_unused` can go.
- The display subsystem must power down with the screen dark (mainline DPU,
  DSI and a panel driver) before CX, AOSS and DDR can sleep.
- CX shutdown, AOSS sleep and DDR self-refresh: none yet, even unplugged
  and synced (the display's vote, above).
- The shell redraws a few frames every 30 s (likely the status bar), which
  keeps TE on for 5 s each time; DRM's off-delay could also be shorter.
- The panel sleeps with its rails, power IC and reset left up. Stock also
  cuts vci, the PMIC GPIO for the panel's power IC and vddio, and asserts
  reset (tlmm 98); waking from that needs a full panel init, including the
  DSC PPS. (The earlier "screen off costs 60 mA more" was a plugged-in
  misreading; unplugged, off is 77 mA against 198 on.)
- System suspend (s2idle), modem low-power reporting.
- Unplugged numbers: `scripts/power-unplugged-test.sh` (staged in
  `/root/op13-dev`) logs screen on, AOD and screen off with the cable out.

### October 20, 01:00: DDR sleep reset the phone in everyday use

The first unplugged night with DDR sleep on (SoCCP parked in D3 at boot,
floor released, pci-d3-root) reset the phone three times in 15 minutes
(01:01, 01:12, 01:14), in a pocket and face down: each boot's last kernel
line is `PM: suspend entry (deep)`, no exit, the wake hang of October 14
again. The third reset came 92 s after boot, at its first suspend. The two
supervised suspends of October 19 (USB unbound, little running) were not
enough: with Wi-Fi, the modem, Bluetooth and the desktop up, a wake out of
DDR low power still hangs. start-native-power.sh now parks the SoCCP and
releases the floor only with /var/lib/oneplus13/ddr-sleep-on (supervised
tests); everyday boots keep the 1 kBps floor (about 39 mA asleep). Next:
find what differs between the tests and everyday sleep (the modem and its
IPA, Bluetooth, the ADSP's sensor traffic, the display path), one at a
time, with the owner present.

Checked in the everyday configuration that night (floor held, Wi-Fi, the
modem and Bluetooth up, the always-on clock with minute ticks, USB unbound
as unplugged; `scripts/fingerprint/aod-touch-sleep-test.sh`): one sleep of
819 s with 14 ticks, then six 10-minute runs back to back, about 2400 s
asleep in all, every run on the same boot. Runs ended early only on a
network wake (the test stops there; the shell's loop sleeps again).

### October 20, morning: dark under the clock, the phone never slept

Unplugged at the 07:20 alarm and left face down, the phone lost 3% in an hour:
the sleep log has a suspend every 11.5 s from 07:20 to 08:13, each ending at
once ("unknown", no time in suspend), 9 s asleep in 53 minutes. Face down or in
a pocket the always-on clock goes dark (ambient-sleep), and its watcher
(`omarchy-mobile-ambient`) keeps the accelerometer and light (and proximity in a
pocket) streaming to see the phone picked up; the adapter let the sensors go
only under the visible clock. `scripts/dark-sleep-test.sh SECONDS live|paused`
(the dark state, USB unbound, the adapter as the shell's loop runs it) showed it
both ways: streaming, 36 suspends in 2 minutes, each 0 s asleep, and 4232
`glink-smem` interrupts; paused, 35 to 61 s sleeps and 91. The adapter now lets
the sensors go for every sleep, and dark under the clock it wakes each minute
(`PICKUP_EVERY`) and gives them back for up to 3 s (`PICKUP_LOOK`): a phone
picked up or taken out brings the clock back within a minute (`woke: pickup`).
The same live run then slept 142 s of 154 with two looks.

That morning the sensor service (iio-sensor-proxy) had also ended, sometime
after 04:19, without a word in its log; `start-native-sensors.sh` started it
once per boot, so the face-down check, rotation and auto-brightness were gone
until a reboot. It now starts it again (up to 20 times) and logs how it ended.

### October 20, noon: Wi-Fi stays on the network through sleep

Wi-Fi took 10 to 16 s to come back after every wake (owner, and
`wifi-wake-test.sh`: 16.6 s from resume to the gateway). Since Android runs
in the background, the suspend adapter turned the Wi-Fi radio off for each
sleep to move microG's push connection onto mobile data (a Wi-Fi packet
cannot wake this phone; one over mobile data wakes it through the IPA), and
every wake rejoined from scratch. Now Wi-Fi stays associated through
suspend (WoWLAN `disconnect` trigger, `start-native-wifi.sh`; without
triggers ath12k powers the chip off and leaves the network), with the
chip's and its root port's PCI wakeup off (a WoW suspend aborted on the root
port's PME interrupt otherwise), and only Android's traffic moves: a routing
rule sends 192.168.240.0/24 through mobile data (table 7701) for the sleep,
and the lit screen moves it back. Measured through the adapter's own path
(`dark-sleep-test.sh 60 paused`): Wi-Fi connected through every sleep, the
gateway answering 0.01-0.08 s after the wake; sleeps as long as before
(7-90 s with the early unknown wakes), Android moved once and found on data
by the following sleeps. Open: the sleep current with the chip associated.

### October 20, evening: a Wi-Fi firmware crash in sleep stalled every wake

The phone froze on the always-on clock. There was no
fingerprint, no power key, then 20 to 30 s later it lit and worked. No
reset (up 9.7 h). Every wake since 18:01 had taken 20.4 to 22.5 s
(`awake_in_call` in sleep.log; 0.3 s before). At 18:01 the Wi-Fi firmware
crashed during a WoW sleep (WoWLAN since noon, above): MHI found
`SYS ERROR Detect` leaving M3, and the chip sat in RAM-dump mode. The failed
MHI resume was not reported (void), so that wake waited out the WoW wakeup
and a WMI command (6 s), and mac80211 gave up on the hardware. The MHI
SUSPEND bit then stayed set and refused every later power-off, DEINIT and
INIT, so each resume failed to power the chip up (-22) and still waited the
whole 20 s for a restart (98 times until the reboot).

A first fix (force MHI off on the next sleep, boot the firmware on the wake)
recovered MHI and QMI, but HTT never answered, the in-driver restart failed
halfway, and the following FW_READY set up rings that failure had freed: an
oops in `ath12k_wifi7_hal_srng_get_ring_id`, another in `ath12k_ce_send`,
and a reset. That is why Peach has no automatic recovery. Now
(`kernel/peach-ath12k-crash-asleep.patch`, `scripts/wifi-recover.sh`):
the failed MHI resume fails the firmware's commands at once and marks it
dead (`peach_fw_dead`); later sleeps leave the chip alone; the suspend
adapter reloads the modules in the background (the boot's own path) and
refuses to sleep until that is done ("Wi-Fi is restarting after a firmware
crash", the shell retries in 60 s). Tested with the firmware told to assert
8 s into a WoW sleep (`peach_test_crash_in_wow_ms`,
`scripts/wifi/crash-asleep-test.sh`): the wake took 0.5 s, the reload 15 s
(connected, saved address, gateway 2.8 ms), the next WoW sleep woke in
0.3 s connected. With the reloads used up (three an hour,
`scripts/wifi/dead-left-test.sh`), the crash wake took 0.5 s and the
following sleeps with the dead chip woke in 1.2 s; a reload by hand then
brought Wi-Fi back (29 s). No oops in either test. The module is installed
in `/opt/oneplus13-wifi` (SHA256SUMS updated; the previous one in
`/root/op13-dev/wifi-before-crash-asleep`).

Unloading the stuck driver of the old build leaked `mhi0_IPCR` (its MHI was
never powered down), so the new load collided with it: that state needed a
reboot. Open: why the firmware crashed (no RAM dump is collected).

### October 20, night: what preceded the crash, and logging for the next one

The crash followed a transition from Wi-Fi to cellular data. In the
last 11 minutes of kernel time before the crash, 14 sleeps woke with
mac80211's "resume with hardware scan still in progress" (NetworkManager
scanning off its network; 18 of the day's 467 sleeps). No log said more:
there was no syslog (wpa_supplicant and NetworkManager logged nowhere) and
the kmsg keeper kept warnings only.

Reproduction attempts: 50 sleeps begun right after a scan connected, 50
disconnected (`scripts/wifi/scan-sleep-test.sh`; 16 began mid-scan), all
woke in 0.2-0.5 s, no crash. The network vanishing during WoW sleeps (the
laptop as a test access point switched off and on every 65 s,
`scripts/wifi/ap-loss-test.sh`): 204 sleeps through 19 drops, no crash.
So no one condition brings it on in about 300 sleeps: it is rare (one in
about 5.5 hours of WoW sleeps that day), and it came off the home network,
scanning. If the next one comes the same way, not using WoW off a network
is the lever (the chip powered off in those sleeps; wakes then take about
1.4 s instead of 0.3 s). The access-point test showed something else: the
phone noticed only one of the 19 drops (beacon loss); through the others the
firmware stayed associated asleep and the link was found stale on its next
use (deauthenticated locally, PREV_AUTH_NOT_VALID), so a short outage in a
sleep can leave Wi-Fi looking connected for a moment.

For the next crash: the driver saves the firmware's RAM dump
(devcoredump) before the reload, and `wifi-recover.sh` keeps it with the
assertion it records (a forced assert reads `Asserted in:0x1dbbc10:0x1292c78,
line#1944`, `cmnos_assert_patched.c`: a crash's PC and line are its
fingerprint, though without firmware symbols); a crash while awake is handled
too (uevent, udev rule). BusyBox syslogd now takes wpa_supplicant and
NetworkManager, the kmsg keeper keeps the Wi-Fi driver's and station's lines
with wall-clock times, and each sleep records the Wi-Fi signal it began with.
Where to look: [wireless](wireless.md), "When Wi-Fi misbehaves".

### October 20, late night: off a network the chip is parked; a stuck log line cost every wake 1 s

The kmsg keeper's history decided the mode: since October 18 about 1,900
sleeps that powered the Wi-Fi chip off and booted it on the wake had no
Wi-Fi error, while WoW crashed within its first ~400 real sleeps, off a
network. So WoW stays for sleeps on a network (0.3 s wakes, Wi-Fi there at
once) and off one the chip is parked ([wireless](wireless.md)): powered off
while the phone is awake after two minutes off a network, left alone by
suspend and resume, booted for a look every 15 minutes and when the screen
lights. The power cycle in the wake path would have cost 1.1 s per wake
(`pm_print_times`: 0.68 s in `pci_pm_resume_early`, MHI to mission mode,
0.40 s in `pci_pm_resume`, QMI and FW_READY).

Parked wakes then took 1.2 s instead of 0.2, but only while nothing was
logged during the sleep: `pm_print_times` or `pm_debug_messages` made it go
away, as did the WoW path (ath12k logs MHI_CB_IDLE on resume). The second was
`console_resume_all()`'s `pr_flush(1000)`, waiting for the console to print a
record that never ended: OPLUS's camera_extension formats every message as
`"... %s "`, a space after the message's own newline, so each record stays
open for a continuation until something else is logged, and the ToF
driver's resume line was the last one. `kernel/camera-stock/extension-log-
newline.patch` ends the lines (rebuilt camera_extension.ko installed in
/opt/oneplus13-camera-stock, SHA256SUMS updated, the old one in
/root/op13-dev/camera-before-newline): parked wakes 0.2 s over 11 sleeps.
Ruled out on the way: the framebuffer console, the console's level, D3 of the
parked chip, the PCIe link, `sync`, the kmsg keeper, deferred probing (one
CoreSight block, `109ab000.tn`, stays deferred; a probe pass takes 1 ms).
For a few minutes after a boot every wake takes about 0.6 s (prepare 260 ms
then, 89 ms settled).

End to end (`scripts/wifi/park-ap-test.sh`, the laptop's access point off
for 270 s): WoW wakes 0.3 s; the network's loss seen at the next wakes; parked
two minutes later; parked wakes 0.2 s; a look with the network still off
parked again after its scan; a look with it back joined, WoW after that. The
first sleep after the access point vanished took 5.3 s to enter (WoW
suspend waits up to 5 s, `ATH12K_FLUSH_TIMEOUT`, for frames to an access
point that is gone): open, once per leaving a network, felt only by a power
key press in those seconds.

### October 21: the 5 s sleep entry, and what a parked look costs

WoW suspend waited up to 5 s per queue (`ATH12K_FLUSH_TIMEOUT`) for frames
still in flight; with an access point that just vanished (mac80211 probing
it) one sleep took 5.3 s to enter. Not reproduced on demand (an access point
switched off mid-sleep, a sleep begun at the beacon loss, 14 sleeps through a
loss): the WoW suspend now gives each queue 0.5 s and goes on, and logs its
steps (flush, WoW enable, MHI suspend; on resume MHI resume, WoW wakeup)
whenever it or the resume takes over a second, so the kmsg keeper names the
step if it comes back. Ten WoW sleeps with a ping every 0.2 s: 0.1-0.3 s.

A parked look, measured on the cable with the battery full (the USB input
then feeds the whole phone; `scripts/wifi/look-cost-test.py`): until the
first scan is in, 8.0 s at about 1.2 W, some 0.6 mAh against sleeping (it
waited a fixed 10 s before, and a saved network out of reach kept it awake
for nothing). Every 15 minutes that is about 2.4 mA on average off a
network, so looks come every 30 minutes (about 1.2 mA). Wi-Fi on and
scanning costs about 0.1-0.4 W more than parked while awake. Open: sleep
current parked against WoW off a network (the battery read full: its counter
holds).

With Settings' "Only at known places" there are no timed looks at all: away
from the cell towers where the phone was on a network, Wi-Fi costs nothing
(the 1.2 mA of looks gone), and the modem's serving cell is asked at most
every 5 minutes asleep, on wakes that come anyway (a 20 ms QMI question).
Wi-Fi turned off in Settings is parked at once too ([wireless](wireless.md)).

### October 21, afternoon: what runs while nothing should (screen on, at home)

`scripts/profile/idle-census.py 40` (CPU and wakeups per thread, GPU time
per DRM client, disk writes, interrupts) with the phone on the home screen,
untouched; the process spawns by watching `/proc` for new PIDs.

| | before | after |
|---|---|---|
| two parked web apps, VizCompositorThread | 120 wakeups/s each, ~2.5 % of a core each | 0 (Qt WebEngine 0009) |
| `theme sync` in every Quickshell instance every 30 s | ~3 % of a core | the shell only, every 2 min |
| shell volume status every 10 s (pw-dump, four wpctl) | ~1 % of a core | every 10 min (the shade reads it as it opens) |
| two watchdogs (pgrep and sleep every 3 s) | ~2 processes/s | no process while all is well |
| `hyprctl -j monitors` from the sleep daemon and controls | a process every 2-4 s | Hyprland's socket from Python |
| process spawns, all told | 6.7/s | ~0.1/s |
| USB connector guard unplugged | a battery-manager read a second | every 5 s |

Also from the shell's animations (the same day): GPU buffers made and freed
per frame (commit 8801f5b) took the shell from 1.38 GB of GPU memory to
770 MB.

Left, as found:
- Waydroid's hwcomposer vsync thread wakes at the panel rate (120/s) for
  as long as the container runs, whether SurfaceFlinger wants vsync or not
  (its loop only skips the callback). A fix needs the loop to block until
  vsync is enabled (a code change in the vendor image, not a byte patch);
  a longer sleep while disabled would delay Android's first frame.
- iio-sensor-proxy: ~26 wakeups/s with the screen on, raw accelerometer and
  light samples from the SSC for rotation and auto-brightness. Stock uses
  the DSP's own orientation sensor, which wakes the CPU on a change only.
- Snapchat's page keeps a dedicated worker and a service worker busy while
  parked (~1 % of a core): the site's own code.
- An animated dashboard draws continuously in front. VizCompositor
  recorded 373 wakeups/s.

### October 22: what the 44 mA asleep is made of

Twenty-minute charge-counter runs on the charger with the input stopped
(`scripts/plugged-sleep-power.sh`, the battery at 79 %; 1 mAh steps, so
about ±3 mA), the screen dark, the DDR floor held (everyday config):

| Asleep with | mA | Sleeps in 20 min |
|---|---|---|
| everything as in daily use (Wi-Fi associated in WoW, the car's BLE link held, the motion detector, the modem) | 44 | 9 |
| Wi-Fi off (parked), the rest on, the VPN tunnel down | 32 | 2 |
| Wi-Fi and Bluetooth off | 32 | 1 |
| Wi-Fi, Bluetooth and the motion service off, the VPN tunnel left up | 32 | 68 (the tunnel's keepalives over mobile data) |

So Wi-Fi staying associated through sleep costs about 12 mA; the car's held
BLE link (Bluetooth's connection events every 30-50 ms) and the motion
detector cost nothing this resolution sees; and 32 mA is the floor itself:
DDR held out of low power (the 1 kBps icc-hold that keeps the wake hang
away) and no CX collapse (cxsd/aosd 0; the PCIe link in L1 holds CX).
Below 10 mA needs both: DDR low power without the reset (above), and the
PCIe link down in suspend with Wi-Fi waking the phone by its own line, as
stock and the Pixel do. The overnight run of October 21-22 (77 mA average
over 6.2 h, 91 % asleep) was half asleep at about 44 mA and half its 40
minutes awake. The plugged runs stop the charger input until a restart.

### October 22, late morning: DDR sleep with the watchdog stopped

A fresh look at the DDR-sleep reset (ddr-sleep-on boot: SoCCP parked, floor
released, pci-d3-root; on the charger so only the tests sleep):

- The Gunyah watchdog is not it. Stopped through its device
  (`WDIOS_DISABLECARD`; rmmod refuses while it runs), a DDR-sleep run went
  10 s, 11 s, then through the adapter 35.9 s (100 LPM entries, woken by
  mobile data), 13.2 s, and the third sleep reset the phone (no kmsg after
  the second's exit, no pstore). So a sleep past 30 s can survive, and the
  reset is not a fixed time after entry.
- Today's early wakes: the always-on VPN's keepalives over mobile data
  (IPA, irq 254) every 10 s with Wi-Fi off; take the tunnel down for tests.
  Many short DDR low-power stretches (a busy modem: 100 entries in 36 s)
  seem to survive where a quiet system (the October 20 runs, every sleep
  of 15 s or more reset ~30 s after entry) did not: the lead is a long
  continuous stretch in low power, perhaps a deeper mode (ddr_stats 0xd3
  and 0x11 have never counted) whose exit fails.
- pci-d3-root with Wi-Fi in WoW: the link goes down under the firmware,
  which asserted (`sta_twt_session_handle != NULL`); the resume failed with
  -108 and the new scan-vdev patch kept the phone up, wifi-recover.sh
  reloaded it in 30 s. WoW with the link down needs the firmware's own
  wake line and stock's PCIe resource handover, not just D3.

### October 22, midday: the quiet ladder and leftover clocks

- A quiet phone (Wi-Fi, mobile data, the VPN and the motion service off;
  Bluetooth must stay on: rfkill-blocked, its UART wake line fires and
  every suspend aborts) survived a 4 s DDR sleep (12 entries, 165 ms a
  stretch) and reset in the next, a 15 s one. With mobile data up, 9, 2
  and 14 s sleeps (stretches up to 549 ms on average) survived, but all
  were woken early, so busy-versus-quiet is not settled.
- In system suspend Linux writes the RSC's next wakeup as never
  (`rpmh_rsc_write_next_wakeup`, `system_state == SYSTEM_SUSPEND`), which
  lets the firmware take its deepest state; stock writes the same, so the
  difference is in what our side leaves on or does not set up.
- clk_summary lists 142 clocks enabled in hardware with no consumer
  (clk_ignore_unused), but the list misleads: GPU_CC branches read "on"
  with their domain off (enabling them fails), and gcc_ddrss_gpu_axi_clk is
  voted and stays on after a release (`out/clk-off`, a diagnostic module).
  A RAM boot without clk_ignore_unused (the built-in command line patched
  in the Image, `out/native-test108-noclkignore`) came up with the display
  unclaimed (no bandwidth vote, load 16), so that test needs a display
  claim first.

### October 22, afternoon: XO held, regulator modes, and where 30 mA is not

- **Holding XO stops the DDR-sleep resets, mostly.** With the SoCCP
  parked, the floor released and `bi_tcxo` (`RPMH_CXO_CLK`) held on by
  `out/clk-off` (`hold=1 clocks=sm8750-rpmh-clk,0`), quiet DDR sleeps that
  reset every time before survived: 20 s, then a 20-minute plugged run with
  sleeps of up to 518 s (1187 s asleep, ddr_stats 0xd4 +1203 entries,
  565 s in LPM). So the step that kills the SoC is XO shutdown (AOSS
  deep sleep, `aosd`), not DDR's own low-power entry. Not a full cure,
  though: a second run, with every buck forced to auto mode and VPN
  keepalives waking the phone every 9 s, reset after 82 sleeps (13 min).
- **DDR sleep with XO held saves nothing:** that run measured 32 mA, the
  same as the floor. What sleep could save lies behind XO shutdown and CX
  collapse (`aosd`, `cxsd`, still 0).
- **Regulator modes are not the drain.** Our device trees boot every buck
  in HPM (forced PWM: `s1d`, `s4d_wlan`, `s5f_wlan`, `s7i` read "fast")
  and about ten LDOs in HPM, and mainline's regulator votes are
  active-only, so they hold through sleep. Stock leaves the bucks to the
  PMIC (`s7i` in retention below 200 mA) and its LDOs drop to LPM below
  10-30 mA. `out/vreg-mode` (vreg-mode.ko / vreg-sleep.ko: `vregs=` cmd-db
  names, `modes=`, `restore=`, `sleep=1` for the RSC sleep set only) put
  the bucks in auto and the LDOs in LPM for sleep; the sleep TCS showed
  them (the UFS rails drop out: the UFS driver already votes LPM when
  idle, and an equal sleep and wake value is not flushed). Measured in
  the floor config, Wi-Fi off and mobile data down: 30 mA with the modes,
  29 mA without (20 minutes each, ±3 mA).
- **Where the 29 mA is:** the floor config with Wi-Fi off, mobile data
  down, the modem's radio off (`nmcli radio wwan off`, low power), the
  sensor services and Waydroid stopped slept one unbroken 1201 s and
  measured 23 mA. So the radio, sensors and wakes are about 6 mA, and
  the SoC itself (XO on, DDR held awake by the floor, CX never collapsed)
  about 23. Under 10 mA has to come from CXSD/AOSD. Trap: Bluetooth
  powered off by `bluetoothctl power off` aborts every suspend the same
  way an rfkill block does (628 tries, 0 s asleep).
- **Others on the same reset.** armada-os reached CXSD and DDR LPM on an
  SM8750 handheld (AYN Odin 3; 7.8 mA over 4+ hours) with the SoCCP park,
  the PCIe GDSCs no longer kept on through suspend, the PCIe and display
  CESTA/CRM votes released, and LPASS clocks dropped in s2idle
  (github.com/armada-os/armada pull 723). On the Snapdragon X Elite,
  x1e-sleep sees a hard reset ("Reset by PSHOLD") only while the SoC is
  in AOSD (XO off), and keeps the AOP out of AOSD with one QMP message,
  `{class: aoss_slp, res: sleep, val: disable}`: CXSD and DDR LPM go on,
  at no worse power (github.com/justririll/x1e-sleep). Holding XO, as
  above, also blocks CXSD. Mainline's debugfs `prevent_aoss_sleep` sends
  `{class: aoss_slp, res: sleep: enable}` (no `val`), so `out/aoss-msg`
  sends the exact string instead (`msg=`, `exit_msg=`).
- **AOSD off is not enough here.** On a ddr-sleep-on boot with
  `aoss-msg.ko` (the AOP took the message: `qmp_send` 0) a quiet 20 s
  sleep woke on its alarm (19 s in DDR LPM; such sleeps used to hang on
  the wake), and the next, a 60 s one, reset the SoC about 30 s after
  entry, the old timing. `cxsd` and `aosd` stayed 0 throughout, so CX
  never collapsed either. With an MX floor added (`arc-floor.ko
  res=mx.lvl hlvl=3`), two rounds survived, but unknown wakes (empty
  `pm_wakeup_irq`: modem or DSP) cut every sleep to 4-18 s, short of the
  30 s mark: not settled. What dies is tied to XO going off and comes a
  fixed ~30 s into a quiet sleep, which looks like a watchdog's bite
  after something stalls without XO. Next steps: armada-os's list (PCIe
  GDSCs off through suspend, the PCIe and display CESTA/CRM votes, LPASS
  clocks in s2idle) to let CX collapse; quieter sleeps to settle the MX
  test. The phone is back in the floor config (no ddr-sleep-on).
- **armada-os's SM8750 recipe, read in full** (pull 723, merged): the
  SoCCP reload and park (ours since 10-19), and audio: the LPASS macros,
  SoundWire and the LPI pin controller forced into runtime suspend across
  system sleep (their 0563-0565; the macro clocks under runtime PM are
  Linux 7.3 patches, 0557-0562), and the board I2S clock released in
  suspend (0531), because the ADSP's AUDIO voter otherwise blocks CX
  collapse. Their notes name a second cause of the wake hang: PCIe GDSCs
  kept on through suspend (PWRSTS_RET_ON) leave the controller powered,
  the wake hangs without a PCIe bus vote in the sleep set, and that vote
  blocks CX shutdown. Our gcc-sm8750 has both PCIe GDSCs PWRSTS_RET_ON.
  Also on their list: 0504 masks the IPCC summary interrupt for
  suspend-to-RAM (our early wakes with an empty `pm_wakeup_irq` are
  modem/DSP IPCC), 0048 reparents the DSI byte/pixel clocks to XO on
  disable, 0204 masks tsens lower thresholds across suspend.
- **PCIe GDSCs allowed off** (`kernel/tools/gdsc-off.c` sets their
  pwrsts to PWRSTS_OFF_ON at runtime, a ddr-sleep-on boot): with Wi-Fi
  bound, each resume re-probed the Wi-Fi firmware and the next suspends
  aborted on the Bluetooth UART wake (IRQ 197); with ath12k unbound, the
  controller re-initialised cleanly each resume ("link up") and 12, 21 and
  5 s sleeps survived, all cut short by IPCC wakes. `cxsd` stayed 0 even
  then, so CX has another voter: audio is the likely one (armada's list).
  Next: the LPASS force-suspend patches and the IPCC mask, then a quiet
  sleep past 30 s with the PCIe GDSCs off. Phone back in the floor config.
- **First long quiet DDR sleeps without holding XO.** A ddr-sleep-on boot
  with ath12k unbound, the PCIe GDSCs allowed off, the sensor services
  stopped and the modem in low power (`nmcli radio wwan off`): 20 s on the
  alarm (20.3 s in DDR LPM), 32 s (an IPCC wake, past the old 30 s death),
  then a full 120 s on the alarm (119.4 s in LPM, 18 entries), no reset.
  A 20-minute plugged run in that config: 1193 of 1202 s asleep, almost
  all of it in DDR LPM, **20 mA**, against 23 mA for the same parts off
  with the floor. `cxsd`/`aosd` still 0. Which of Wi-Fi bound, the PCIe
  GDSCs, the sensors or the modem brought the reset is not split yet.
  The plugged method keeps the USB controller bound (its GDSC on), which
  can itself hold CX up: measure the CXSD attempts unplugged or with USB
  unbound.

### October 22-23, night: CX collapses

- **What held CX:** `kernel/tools/genpd-snap.c` prints the domain tree
  under CX from a syscore suspend hook (the last step before the SoC
  sleeps). Every night so far CX stayed ON there, at level 256 (nominal)
  in an unplugged sleep. `gcc_usb3_phy_gdsc`, the USB3 PHY's domain, had
  no device (this phone's USB is USB2 only) and stayed on, and an
  off child keeps its last performance level, so CX also carried the USB
  controller's nominal vote through sleep.
- **Why it never went off:** genpd keeps a domain that was on at boot on
  (`stay_on`) until its provider's sync_state. GCC never reaches it,
  because some of its consumers (camera and CVP nodes with no mainline
  driver) never probe: `state_synced` read 0. `pd_ignore_unused` is on
  the built-in command line too. A stand-in device (`gdsc-park.c`) did
  not help: `stay_on` comes first.
- **Fix, at runtime:** force GCC's sync_state with
  `printf 1 > /sys/bus/platform/devices/100000.clock-controller/state_synced`.
  It must be exactly "1", no newline. The USB3 PHY domain then went off,
  and so did UFS's while idle; USB and storage kept working.
- **Result:** a ddr-sleep-on boot with GCC synced, the phone unplugged
  (USB bound; unbinding it left both USB domains empty and on), the
  modem in low power, the sensor services stopped and ath12k unbound.
  CX collapsed for the first time: `cxsd` +1, +2, +1 over sleeps of 3,
  62 and 121 s, 183 s accumulated, all of the time asleep. DDR stayed in
  LPM throughout, with no reset. `aosd` is still 0. Before that: with
  ath12k unbound and the modem in low power, quiet sleeps of 37, 39 and
  121 s survived without the PCIe GDSC change or the sensor stop, so
  those two remove the ~30 s reset. In sleep the audio/sensor DSP woke
  about 0.8 times a second.
- **Next:** measure the current in this state (unplugged, battery
  counter). Check whether the reset comes back with Wi-Fi bound
  (parked) and the modem on. Then make GCC sync and DDR sleep the
  everyday config. Also drop `pd_ignore_unused` from the image's
  command line, after checking what else it keeps on.

### October 23, morning: the reset is the Wi-Fi chip

- **GCC sync at boot (97a4a0a):** `start-native-power.sh` now forces
  GCC's sync_state once the rails are synced, in every boot, with or
  without DDR sleep.
- **Modem on, Wi-Fi bound: reset.** A ddr-sleep-on boot (GCC synced) with
  the modem on (mobile data down) and ath12k bound with its radio off.
  The cable stayed in, so the first sleep ran plugged with USB bound. The
  phone reset about 36 s after entering it (suspend 09:05:55, next boot
  09:06:31).
- **Modem on, Wi-Fi unbound: no reset, CX collapses plugged.** The same
  boot type with ath12k unbound and the modem on: sleeps of 20, 7 and
  27 s (the modem woke the last two early), `cxsd` +36, +13, +47, the
  same as the DDR LPM entries, so every LPM entry collapsed CX. With GCC
  synced, unbinding USB now lets both USB domains go off (no device, no
  `stay_on`), so plugged runs with USB unbound count CXSD too.
- **Not settled by these two.** The unbound run's sleeps were all short
  (the modem woke it within 27 s), and the resets come 15 s or more into a
  sleep, so it did not clear the modem. The everyday park (`peach_park`:
  chip off while awake, suspend and resume skip it) comes 15 minutes after
  the screen goes dark, on a network too.

### October 23, late morning: the SoCCP wakes with CX

- **Parked chip, VPN up: 41 mA, no reset.** A 20-minute plugged run
  (input stopped, USB unbound, chip parked, modem and mobile data on):
  144 sleeps, CX collapsed for 767 of 1029 s asleep (6816 entries), no
  reset. The sleeps were 9 s apart: Android's WhatsApp, not the VPN (see
  below).
- **The per-sleep gate (this commit).** `start-native-power.sh` (with
  ddr-sleep-on) parks the SoCCP, keeps the floor and loads `pci-d3-root`
  with D3 refused (`allow=0`, a new writable parameter: the old module
  could not be undone). Before each sleep `suspend.py` (`ddr_sleep_gate`)
  releases the floor and allows D3 only while the Wi-Fi chip is parked or
  unbound and the SoCCP is in D3, and holds both otherwise; an unpark
  holds them before the chip boots. Its decision is the `ddr` field of
  each sleep's result.
- **The gate's first run reset at 10:18.** The SoCCP read something other
  than D3 from the second sleep on; that version then left the floor
  released, and the fourth sleep reset the SoC ~30 s in.
- **What the SoCCP does** (`soccp-watch.sh`, Wi-Fi unbound, modem on,
  floor held whenever it is not in D3): every sleep with CX collapsed
  leaves it at 0x1 just after the wake (not a D-state in the register's
  map: 2 D0, 4 D1, 8 D3), and it parks itself again within a second or
  two. A sleep begun before that left it in D1 (0x4), where a D3 request
  alone did nothing (the request bit was already set); a D0 request and
  then D3 parked it (0x4, 0x2, 0x8). In a 20-minute run of the gate with
  only the D3 check, it fell back to the floor after the fourth sleep and
  stayed there (cxsd 4 s, 66 mA, no reset). The gate now waits up to 2 s
  for 0x1 to settle and wakes and parks it from D0/D1, else the floor.
- **The 9 s wakes were WhatsApp.** Headers on the mobile interface with
  Wi-Fi off (`flowsniff.py`): TCP to port 5222 every ~10 s, the socket of
  `com.whatsapp` (signed in at 09:45). Android saw "AC powered" (the
  cable), so it never dozed, and with no Google push WhatsApp keeps its
  own connection. Unplugged, Android sees the battery and dozes a few
  minutes into the dark; plugged measurements must unplug Android's view
  (`dumpsys battery unplug`) or they measure WhatsApp.
- **A long sleep gave no DDR LPM with a crashed modem.** Chip parked,
  Android unplugged and in light idle (`dumpsys battery unplug`,
  `deviceidle force-idle light`): no reset, one sleep of 862 s, the gate
  chose DDR every time, but `cxsd` and DDR LPM stayed at 0 (32 mA). The
  modem had crashed at boot, 52 s in ("DOG detects stalled
  initialization", before any SoCCP step); a modem stuck in its crash
  handling keeps its votes. One "Timeout waiting for L2 entry" at the
  root port's D3 with the parked chip.
- **The modem crashed in the next run too.** Same test, working modem: the
  first sleep was a DDR one (CX collapsed), and the SoCCP then read 0x1
  for the whole run (the gate held the floor for the other 12 sleeps:
  59 mA, `cxsd` 8 s). The modem asserted 34 s after that first sleep,
  just after a later resume (`nr5g_rrc_llc.c:8138: DS early bearer update
  timer expired`). Two modem crashes in two ddr-sleep-on boots, none
  logged in today's other boots (kernel-warnings.log starts at 09:37).
  In soccp-watch.sh a D3 request moved 0x1 to 0x8 at once; the gate
  only waits for 0x1, which it never left here.
- **Where this leaves DDR sleep (12:15).** Opt-in still; the phone in the
  floor config. Open: what 0x1 is and what stock does on each wake (a D3
  request at every resume?); whether the SoCCP sitting at 0x1 is what
  stalls the modem; the L2 entry with a parked chip. The first plugged
  run (no gate, floor released at boot, the SoCCP never checked) kept
  the modem up through 144 DDR sleeps with CX collapsed 75% of the time.

### October 23, afternoon: hand-made SoCCP requests, and armada's driver

- **D3 requests by hand did not help.** With the gate asking for D3 at 0x1
  and for D0 then D3 at D1: a run with the modem on parked it for 7 DDR
  sleeps, then it stayed in D1 (the D0 request returns while it still
  reads D1, the D3 one timed out). No reset, the modem stayed up.
- **A quiet run reset with them.** Wi-Fi unbound, modem in airplane mode
  (the configuration that never reset, last night or October 22), the
  gate's requests on: the first sleep 47 s, the second reset the SoC about
  30 s in. The gate now only reads the SoCCP's state and holds the floor
  when it is not in D3; it never asks.
- **armada-os does it differently** (their 0556 and 0556a patches): the
  SoCCP is a proper remoteproc (`qcom,sm8750-soccp-pas`: PAS 51, the q6v5
  interrupts on its SMP2P edge, CX/MX proxy domains, SSR and sysmon), it
  votes its own path to DDR (1200 kBps) at probe and drops the vote once
  the TCSR register reads D3, at handover or at suspend prepare (and
  never again after that). They send no D-state requests at all, and use
  s2idle. Every node their tree needs exists in ours (the SOCCP
  interconnect IDs, `soccp_mem`, a free TCSR range at 0x1fc0000), and
  `qcom_q6v5_pas` is a module here; the SMP2P edge and the node need an
  image with a new DTB. Their device has no modem, so the modem's part in
  our resets is ours to find.

### October 23, 14:00: the SoCCP as a remoteproc, and what stock does

- **Test image 110** (image 108 with only a new embedded tree from
  `scripts/soccp-dtb.py`, RAM boot) runs the SoCCP as a remoteproc
  (`qcom_soccp_pas`, kernel/power/0011): it booted stock's image at 53 s,
  parked in D3 within 60 ms, and the driver dropped its boot vote. Modem,
  ADSP and CDSP stayed up.
- **The SoCCP does not park again by itself.** A 20-minute everyday run
  (chip parked, modem and data on, Android in light idle): after the first
  DDR sleep it read 0x1 for the rest of the run, so the gate held the
  floor (159 of 160 sleeps, 69 mA, no reset, the modem up). Our requests
  were not what put it there.
- **Out of D3 it is not safe, even quiet.** Wi-Fi unbound, modem in
  airplane mode, the gate told to ignore the SoCCP (`OP13_DDR_IGNORE_SOCCP`,
  tests only): 11 DDR sleeps of up to 88 s, then a reset about 30 s into
  the 12th (14:16). A notification's buzz at 14:11:35 kept the motor on
  through the next sleep (fixed in the haptics driver, 1e9f01c).
- **Stock's driver** (OnePlusOSS android_kernel_oneplus_sm8750,
  `drivers/remoteproc/qcom_q6v5_pas.c`; sun.dtsi `remoteproc-soccp`):
  `rproc_set_state()` is a counted vote for clients. To D0 it takes the
  SoCCP's CX and MX (low SVS), XO, its DDR path (1200 kBps,
  `rproc-ddr-lowsvs-icc-bw`) and a CNOC path, sets the "wakeup" SMP2P bit
  (10) and waits for D0/D1 in TCSR (`soccp-tcsr = <&tcsr 0x1a000>`, ours)
  and for 1 in a spare register (`soccp-spare = <0xda0024>`). To D3 it sets
  "sleep" (bit 9), waits for D3 and only then drops those votes. No
  suspend handling of its own; the callers are vendor modules. So in stock
  the SoCCP is never awake without the APPS side's votes, and ours runs
  at 0x1 after every CX collapse with none. Next: those votes while it is
  out of D3, and a proper D3 request (sleep bit, with them held) before a
  DDR sleep.
- **Parking it again at each suspend did not work** (15:20, test image 110,
  kernel/power/experimental/0012 in `qcom_soccp_pas`: XO and DDR held, the
  wakeup bit, then the sleep bit). Chip parked, modem and data on, Android
  in light idle: 1 park and 64 failures. After the first CX collapse it sat
  in D1 (0x4) and neither request moved it within 5 and 10 ms; the
  driver's DDR vote held each sleep (77 mA, `cxsd` 10 s, no reset).
- **The modem crashed again**, 0.4 s after the first failed park, with the
  same assert as at 11:49 (`nr5g_rrc_llc.c:8138`, "DS early bearer update
  timer expired"). Three modem crashes in ddr-sleep-on boots, each with the
  SoCCP out of D3; none in the 20-minute 13:44 run, where it sat at 0x1 and
  nothing asked it for anything. The modem seems to need what stock does
  around the SoCCP. Next: find stock's callers of `rproc_set_state()` (the
  vendor modules, not the kernel tree) and what wakes the SoCCP after a CX
  collapse; until then DDR sleep stays opt-in and off.
- **Stock's vote cycle parks it.** The SoCCP hosts the hardware fences;
  stock's GPU (`kgsl_gmu_core.c`) and hardware-fence driver
  (`hw_fence_drv_utils.c`, LineageOS's sm8750 modules) vote it up and down
  with `rproc_set_state()`. The same cycle at each resume's complete and
  each suspend's prepare (CX, MX, XO and DDR held, the wakeup bit, D0/D1,
  then 1 in the spare register at 0xda0024, the sleep bit, D3):
  without the spare register's handshake it never got past D1 (64 and 141
  failures in two runs); with it, 43 parks, no failure (0x1 > 0x2, spare 1
  > 0x8). Chip parked, modem and data on: CX collapsed for 169 of 530 s
  asleep (1506 entries), DDR LPM 170 s, no reset, 65 mA over 10 minutes
  with WhatsApp's wakes (Android dozing).
- **But the modem crashed anyway** (same `nr5g_rrc_llc.c:8138` assert), at
  170 s, with the SoCCP parked: so the crashes come from the deep sleep
  itself while mobile data is up, not from the SoCCP. Never in airplane
  mode. Lead: the modem's data path through the IPA, which sits on CX.
  Next: the IPA's state and votes across a CX collapse (mainline's
  `ipa_suspend`, against stock's), before DDR sleep can be everyday.
- **IPA register retention is not it.** The same 10-minute run with the
  AOP told `{ class: bcm, res: ipa_pc, val: 1 }` first (`aoss-msg.ko`,
  accepted; mainline's IPA sends it only once its microcontroller reports
  in): the modem asserted the same way 17 s into the DDR sleeps (SoCCP
  parked 4 of 4). The run that kept the modem up for 20 minutes (09:52)
  had traffic every few seconds; the crashes come after quieter stretches,
  so the next look is the modem taking its data path back up (RRC idle to
  connected, the IPA clock query and its SMP2P "clock enabled" state)
  while the AP is in a CX collapse.
