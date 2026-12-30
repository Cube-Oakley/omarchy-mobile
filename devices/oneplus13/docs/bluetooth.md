# OnePlus 13 Bluetooth bring-up

Experimental Bluetooth now starts automatically from the installed native
image. Stock firmware, LE discovery, BlueZ/mobile-shell discovery and three
off/on cycles passed alongside Wi-Fi traffic. Pairing, accessory data, audio,
range, suspend and factory address retrieval remain unverified.

The installed image is `out/native-persistent20-bt-uart/boot-persistent.img`,
SHA256 `f981a3532097eb8bf2978b35dc1af999b08e32078d467771e895b2683eb4c8ea`.
It adds only a boot-time UART alias to the validated Wi-Fi device tree.
Bluetooth firmware is loaded into chip RAM from the saved stock backup;
the firmware/calibration partitions remain untouched.

## Stock evidence

The exact saved `bluetooth_a` partition is 12 MiB, SHA256
`dcb7856c74e5273ce95695a0cb58698530c61fbb6d4c68406fd6c54aef5e0eda`.
It contains a FAT16 filesystem whose header declares a 64 MiB volume. The
original backup remains untouched; a private analysis copy was zero-padded
to the declared size for extraction. All 214 files extracted successfully;
private manifests record individual hashes. The Ganges 2.0 firmware family
includes `gngbtfw20.mbn`, board-specific `gngbtnv20` files, and peripheral/UWB
images. The Bluetooth patch is an ELF image. No firmware was installed on the
phone by the identification probe.

The stock live device tree and OnePlus's
[Peach Bluetooth description](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750/blob/d50b305f7da9e14715a25120a4ac7b1a4b8b97c3/vendor/qcom/opensource/bt-devicetree/sun-peach-bt-v8.dtsi)
identify UART14 at `0x898000`, TX/RX GPIO26/27, CTS/RTS GPIO24/25,
BT_EN on PM8550VE-F GPIO3 and SW_CTRL on TLMM GPIO18. The chip shares the
six physical Wi-Fi rails and RF_CLK1. The saved stock kernel log reports
SoC version `40210200`. GPIO16 is WLAN_EN and must stay owned by Wi-Fi.

## Identification probe

- `kernel/peach-bluetooth-version-probe.patch` adds a private CPH2655 QCA UART
  profile with explicit `peach_version_probe=1` opt-in. It takes independent
  votes on the existing stock-constrained rails, follows the 50 ms BT_EN
  sequence, reads ROM identity at 115200 baud, and powers down. It makes one
  attempt per module load, with no firmware loading, radio setup or automatic
  retry. Its power-off path releases its own regulator votes.
- `kernel/peach-bluetooth-probe-overlay.dts` adds the UART/pins and private
  serdev node. The loader checks the handset, exact base phandles, RF clock,
  bound Wi-Fi endpoint and boot-time UART alias. It has no unload hook;
  reboot removes the entire probe. Compile this overlay without `dtc -@`:
  local phandle fixups are needed, exported symbols are not. The base tree
  has no symbol table and the kernel rejects an overlay exporting symbols.
- `kernel/peach-bluetooth-alias-overlay.dts` is applied on the host before
  building a RAM test image. GENI's driver requires a serial alias cached at
  boot; dynamically enabling the UART without it returned `Invalid line -19`.
  Adding only `aliases/serial0` preserves every existing node and phandle.

The ROM query returned product `0x21`, SoC `0x40210200`, ROM `0x0200` and
patch `0x6d58`, matching stock evidence. After power-off all six Bluetooth
regulator votes returned to zero, BT_EN went low, and Wi-Fi still passed
HTTPS traffic. The kernel had only its existing out-of-tree-module taint.

## Firmware probe

`kernel/peach-bluetooth-firmware-probe.patch` applies after the identification
patch. Both `peach_version_probe=1` and `peach_firmware_probe=1` are required.
It verifies the exact ROM identity, loads the saved Ganges ELF patch, reads
the firmware board ID and selects its corresponding stock NVM file. A
missing board-specific NVM is an error; there is no generic-file fallback.
The downloaded NVM is volatile controller configuration, not a write to any
factory calibration partition. Each attempt ends by powering off.

The probe retains the verified 115200 baud rate. The first unpaced transfer
queued the entire image ahead of the final acknowledged command and hit
the HCI core's two-second transmit timeout. Retrying then stalled in UART
close with pending bytes; controlled reboot to fastboot recovered normally.
The revised probe paces unacknowledged segments and flushes the UART before
dropping BT_EN. No kernel command timeout is globally extended. This revision
passed: board ID `0000` selected the stock `gngbtnv20.bin`, and the chip
reported `BTFW.GANGES.2.0.0-00343-PATCHZ-1_DEF` for firmware and NVM. All six
Bluetooth votes returned to zero and Wi-Fi HTTPS still passed. The HCI core
logged a reset timeout after the probe deliberately powered the chip off;
this is separate from the successful firmware/HCI-reset/build-info sequence.

## Experimental controller

`kernel/peach-bluetooth-radio-probe.patch` adds a third explicit opt-in,
`peach_radio_probe=1`, on top of both earlier patches. It keeps the successfully
initialized controller powered, enables the existing QCA in-band sleep
protocol and lets Linux initialize HCI. Errors still power down without
automatic retry or firmware fallback. The installed startup uses this profile
with the separately validated high-speed option described below.

BlueZ recognizes the controller after assigning a private test address; the
factory address retrieval path is still pending. The address is kept in a
mode-0600 file on the phone, outside version control. No factory identity
partition was changed. Basic initialization and repeated power sequences
have passed. At
115200 baud, the first LE discovery command (`0x202d`) timed out even though
the IBS wake acknowledgement arrived. That path is not usable Bluetooth.

The installed kernel configuration lacks Bluetooth LE, RFCOMM and BNEP.
An isolated copy of the same kernel build applies `kernel/bluetooth.config`;
its configuration diff changes those Bluetooth options and enables the UHID
module needed by BlueZ for Bluetooth LE keyboards and mice. The complete
Bluetooth core, UART drivers and protocol modules are rebuilt together to
keep their conditional structures consistent. They can replace the old
Bluetooth modules in RAM; the Wi-Fi and other kernel modules are unchanged.
The original kernel build tree remains intact. The
[ROCKNIX WCN7860 patch](https://github.com/ROCKNIX/distribution/blob/bcf3b5bc574990b96543484575b06f912153a715/projects/ROCKNIX/devices/SM8750/patches/linux/0045-Bluetooth-qca-add-WCN7860-support.patch)
provides the Ganges peripheral baud-command sequence. Its generic power
profile was not adopted.

`kernel/peach-bluetooth-speed-probe.patch` adds a separately opted-in
`peach_highspeed_probe=1` path: peripheral wake/baud command, HCI baud command,
host switch to 3 Mbaud, then a second ROM identity read before downloading
firmware. Raw-command TX is explicitly kicked and waits are bounded. The
firmware-only test passed at 3 Mbaud in approximately 1.5 seconds and powered
off cleanly, with Wi-Fi still working. Peripheral startup can emit an
unrecognized frame and an IBS acknowledgement outside the ordinary state;
these remain visible in logs. At 3 Mbaud, a ten-second LE scan found 27 unique
advertisers after an idle interval, and BlueZ/shared-shell scanning passed.
Three mobile-shell off/on cycles passed (about 0.2/1.7 seconds), with Wi-Fi
HTTPS after every cycle. Automatic startup passed a fresh RAM boot and a
normal boot after flashing; full image readback matched and the seven other
checked boot partitions were unchanged. The kernel retained only its expected
out-of-tree module taint. Accessory pairing and audio remain pending.
Further normal boots passed, including automatic UHID creation. The existing
mobile pairing agent's D-Bus interface successfully registered and unregistered
with BlueZ without initiating any remote pairing. Its `python-gobject`
dependency was installed from signed Arch Linux ARM packages alongside
`bluez` and `bluez-utils`.

## Peripheral patch and in-band sleep

Ganges puts the UART behind a peripheral ("Peri") core, shared with UWB,
that runs its own ROM. Unpatched, it answers the host's IBS wakes but never
sleeps on its own: no SLEEP_IND or WAKE_IND ever arrived, so the controller
kept its UART side awake and suspend relied on luck. The stock HAL
(`android.hardware.bluetooth@1.0-impl-qti.so`, `PeriPatchDLManager`)
patches the peripheral before the BT core, and
`kernel/peach-bluetooth-peri-patch.patch` (`peach_peri_patch=1`, now in the
startup script) does the same, in RAM only:

- Commands: `31 00 f0 ff <len> <payload>` for EDL requests (subcommand,
  flag 0 for the peripheral, data) and `31 00 f1 ff <len> <payload>` for
  management (the existing baud command is subcommand 2 here). Events:
  `34 00 ff <len> f0 ...`, now parsed instead of failing frame reassembly;
  EDL replies carry a status byte (0 is success; the HAL's table names the
  rest, e.g. 0x10 TYPE_ERROR, 0x14 ID_ERROR).
- Sequence: version (`05`), deactivate BT (`f1`: `00 01 00`), patch
  arbitration (`08 00 00`), patch config (`07 00 00 00 00 00`), the ELF
  patch `gngperifw20.mbn` and NVM `gngperinv20.bin` in 243-byte segments
  (`06 00 <len> <data>`, every segment answered), peripheral reset (`f1`:
  `03`), wake, version again, activate BT (`00 01 01`). The NVM's tag 17
  baud byte is set to the running 3 Mbaud, the only edit the HAL makes.
  Without arbitration the peripheral rejects the patch (status 0x0c, or
  ID/type errors per segment).
- Result: the peripheral reports patch 0x7fab (ROM 0x6d58), the BT patch
  follows as before, and both directions now sleep when idle (the
  controller sent 34 SLEEP_INDs and 33 WAKE_INDs over a scan and idle
  minute); LE scanning works. A failed peripheral patch is logged and the
  ROM peripheral is kept.

Wake from suspend: image `native-persistent58-btwake` gives UART14 the RX
line (TLMM 27, PDC 84) as a falling-edge wake interrupt and sleep pin states
as upstream sc7280 boards do (RTS pulled low so the controller may send, RX
pulled up), and `kernel/peach-bluetooth-wakeup.patch` reports the UART's
wake capability to the Bluetooth core (upstream's `qca_wakeup` asks the
serdev controller device, which is never wakeup-capable). A 30 s suspend
with Bluetooth and Wi-Fi on passed: no spurious wake, both radios working
after. Not yet tested: BLE traffic actually waking the phone (needs a peer
device). For phone keys note that the kernel's `hci_suspend_sync`
disconnects every link on suspend and only rescans for wake-allowed
devices; keeping an LE link through sleep needs the opt-in kernel change
described below (October 20).

## Startup and recovery

The verified package lives in `/opt/oneplus13-bluetooth`. Its manifest covers
all modules (including UHID), the exact stock patch/NVM and kernel release. Optional
`start-native-bluetooth.sh` waits for Wi-Fi initialization, applies the guarded
UART overlay, loads the complete LE stack, verifies the private test address
through Linux MGMT, and starts BlueZ. The existing mobile Bluetooth UI is used.

An interrupted initialization leaves
`/var/lib/omarchy-mobile/oneplus13/bluetooth-starting`, suppressing another
attempt on the next boot. Inspect `/run/oneplus13-bluetooth.log` and
`/run/oneplus13-bluetoothd.log` before clearing it. The previous Wi-Fi boot image
has no UART alias, so this helper exits before powering Bluetooth or setting
the failure marker. The dynamic overlay has no removal hook; reboot to remove
it. Normal driver teardown has been tested, but never force-unload the overlay.

Private source copies, extracted firmware, build manifests and probe logs
are under `out/bluetooth-survey`; the alias-only image is under
`out/native-persistent20-bt-uart`. Firmware, identities, nearby-device records
and binary packages are private ignored artifacts.

## Waking from sleep on a nearby device (October 19: works)

The phone key needs the phone, asleep, to notice the car's advertisements.
Linux has the mechanism: at suspend, `hci_suspend_sync` keeps an LE passive
scan limited to the accept list's devices that carry the remote-wakeup flag,
and the controller's report wakes the host through its UART's wake line
(`898000.serial:wakeup`, TLMM GPIO 27, PDC pin 84). Tested with the laptop
as the "car", no pairing:

```
btmgmt add-device -a 0 -t 1 ADDR      # background scan for ADDR (LE public)
btmgmt set-flags -f 1 -t 1 ADDR       # remote wakeup
```

- The first try (00:30) slept through 30 s of the laptop's advertising.
  Not a broken path: the kernel's suspend scan listens 11.25 ms every
  1.28 s (`DISCOV_LE_SCAN_WIN_SLOW1`/`INT_SLOW1`, MGMT system configuration
  0x0010/0x000f) and BlueZ advertises every 1.28 s by default, so about 0.2
  reports were to be expected in that time.
- With the laptop advertising every 100 ms and the suspend scan at 30 ms
  every 60 ms (`btmgmt set-sysconfig -v 000f:2:6000 0010:2:3000`), the
  phone woke the moment the advertising began ("woke": "bluetooth", IRQ
  197), and again at each sleep after while it went on.

So the OS side of a phone key is: the car's address as a wake device (its
app adds it through MGMT, or BlueZ's `WakeAllowed` for a paired device) and
a suspend scan quick enough for a walk-up. The scan only runs while a wake
device is listed. The car app itself lives elsewhere.

Its cost asleep (`scripts/plugged-sleep-ble.sh`, 20 minutes each, back to
back, dark): 44 mA with a wake device at the kernel's suspend scan, 41 mA
at 30 ms every 300 ms (Android's low-power scan duty), 44 mA right after
with no wake device at all. So nothing measurable (the counter's steps make
it +-3 mA): a 10% suspend scan, which hears a car advertising every 100 ms
within about a second, is affordable. (The same dark sleep read 32 mA
three hours earlier: these numbers drift over a night, so only runs next to
each other compare.)

## Keeping a phone-key connection through sleep (October 20)

The installed phone-key daemon had disabled advertising wake after connecting,
assuming the link would survive sleep. A `btmon` trace of a bounded suspend
proved the opposite: Linux sent `Disconnect` before suspend, and the daemon
only established a new session after an unrelated wake.

`kernel/bluetooth-suspend-keep-wake-le.patch` adds the default-off Bluetooth
module parameter `suspend_keep_wake_le`. On a controller with a working wake
callback, it retains established LE connections whose connection parameters
carry `HCI_CONN_FLAG_REMOTE_WAKEUP`. Other connections still disconnect;
power-off always disconnects everything. It keeps Disconnection Complete
events enabled while any link remains, so losing the car can wake the host
to resume discovery. Incoming GATT traffic wakes through the existing UART
RX interrupt.

The OnePlus startup opts in when the installed module offers the parameter.
The session adapter now accepts three modes:

- `ble-wake on ADDRESS public|random`: report advertisements and allow wake.
- `ble-wake connected ADDRESS public|random`: require enabled kernel retention,
  select direct-connection policy (no advertisement reports while connected),
  and retain the remote-wakeup flag.
- `ble-wake off ADDRESS public|random`: remove the device registration.

A test client selected `connected` after connecting, restored `on` after
link loss and retried a previously working connection after one second.
It kept wake enabled throughout and surfaced any configuration failures.

Built against the matching `out/linux-op13-p21` headers and Bluetooth source;
the original `bluetooth.ko` matched the installed module byte for byte.
The replacement was loaded without rebooting or flashing. A repeat probe
slept 22 seconds until the RTC alarm, with no HCI disconnect and the same
authenticated connection before and after.

A battery test kept the authenticated peripheral link while asleep. The
sleep trace showed `898000.serial:wakeup msmgpio`, IRQ 197. The adapter can
also classify a UART wake as network traffic if mobile data arrives at
the same time. Loss of range and long-term power cost remain unmeasured.

## No suspend scan for a kept link (October 22)

During a test with a nearby BLE peripheral, the host woke eight times
in 43 seconds despite no traffic on the connected link. A btmon trace
showed background scanning for a second paired device. The connected
peripheral was still on the accept list and continued advertising. Its
LE Extended Advertising Report woke the host on each suspend. Upstream
normally disconnects all links first.

`kernel/bluetooth-suspend-no-scan-for-kept-links.patch`, on top of the
keep-wake patches: in a suspend that keeps links, a connected device leaves
the accept list (its link wakes the host by itself). Built in
`out/car-audio-20261021` (srcversion 3F3C6AA3E3358F1C2351DCA) and installed
with its `install.sh` from `/root/op13-dev/bt-noscan-update` (the previous
module in its `backup/`). The same two-minute sleep on the charger: 15
advertising reports and 5 Bluetooth wakes before, none after (sleeps of
49 s and 95 s), the peripheral stayed connected.

## Bluetooth audio through suspend (October 21)

A btmon trace of the classic audio link showed several separate problems.

- **Auto-connect.** BlueZ gives the remote-wakeup flag only to devices whose
  profile declares wake support (keyboards), so the car's classic address
  had none and a sleeping phone did not page-scan for it. BlueZ patch 0003
  (`adapter/userspace/bluez`) declares it for bonded A2DP sinks (cars,
  headphones); `WakeAllowed` turns it off per device.
- **The link through sleep.** The car then connected by itself, and the
  next suspend tore the link down ("terminated by local host for suspend").
  `kernel/bluetooth-suspend-keep-wake-acl.patch`, on top of the LE patch
  and under the same parameter, keeps an established ACL link with the
  wake flag as well; AVRCP, HFP or a stream starting wakes the host. Built
  in `out/car-audio-20261021` and installed in
  `/opt/oneplus13-bluetooth/RELEASE/` (the LE-only module is in
  `/root/op13-dev/car-audio-update/backup/`).
- **Play state, progress, titles.** The car set the addressed player to the
  one already addressed; bluetoothd answered with the player id
  byte-swapped and rejected every pending notification, and the car never
  registered again for play status or the track (BlueZ 0002).
- **Album art.** With that fixed, the car read the cover art's properties
  and left: they gave the pixel size as `200x200`, where BIP writes
  `200*200` (BlueZ 0004).

With the changes, the test system reconnected automatically, kept the link
through sleep and displayed playback state, progress and album art.
