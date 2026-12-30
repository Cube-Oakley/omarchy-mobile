# Modem — October 12, 2026

The stock modem firmware boots on the native kernel with every boot, publishes
its QMI services over QRTR (voice, network access, wireless data, UIM, SMS,
IMS, AT, location), and IPA v5.5 carries its data: `rmnet_ipa0` appears and
ModemManager 1.24.2 creates the modem through its `qcom-soc` plugin
(QRTR control, IPA data), with GSM/UMTS, LTE and 5G NR bands and the
"CDMAless-Verizon" carrier configuration. No SIM has been used yet: the
physical tray (slot 1) is empty and the eUICC (slot 2) has no enabled
profile.

## How it starts

The session (`scripts/native-persistent-session.sh`) runs
`scripts/start-native-modem.sh` when the boot tree has the IPA node, with a
guard: `/var/lib/oneplus13/modem-starting` is written first and removed once
the modem has run for 20 seconds, so a start that resets the SoC is skipped on
later boots until the marker is removed.

1. Verifies `/opt/oneplus13-modem` (firmware from the stock `modem_a`
   partition, `ipa_fws`, the `modem_pr` carrier configs, and `rmtfs`,
   `tqftpserv`, `libqrtr`, `qrtr-lookup` built from linux-msm sources on the
   phone) and links the firmware for both the kernel loader (recovery root) and
   tqftpserv (this root).
2. Resolves `modemst1`, `modemst2`, `fsg`, `fsc`, `oplusstanvbk_a` and
   `oplusdycnvbk` from sysfs `PARTNAME`, checks that each is **kernel
   read-only**, and links them under the names rmtfs asks for in
   `/run/oneplus13-efs`. Nothing is copied.
3. Loads `rmtfs_mem` (region `rmtfs@d7c00000`) and IPA (`--no-ipa` leaves it
   out, for bring-up).
4. Enables the IPA and modem nodes at runtime (`kernel/diag/op13-of-enable.c`).
   They are disabled in the boot tree: an enabled modem node takes
   `remoteproc0`, which the early ADSP loader expects, and IPA needs its
   firmware link first.
5. Starts tqftpserv, then `rmtfs -o /run/oneplus13-efs -r -s`: read-only, the
   modem's EFS writes stay in rmtfs's RAM shadow; `-s` starts the remoteproc.

With the user's approval the EFS/NV partitions are only read. Factory copies
stay in the private backups.

ModemManager is D-Bus activated (NetworkManager asks for it at boot). Without
systemd the system bus runs `adapter/modem/modemmanager.sh` through the
override in `/usr/local/share/dbus-1/system-services`; it gives ModemManager a
`PATH` and logs to `/run/ModemManager.log`. The packaged activation, with an
empty environment and no log, never created the modem.

`native-reboot` stops the modem before it stops the installed root's
processes: a modem that loses rmtfs under it crashes.

## Device tree (`kernel/sm8750-oneplus13-modem.dts`)

- The stock MPSS, MPSS DTB, both DSM and the IPA firmware carveouts match
  upstream sm8750.dtsi; `prepare-probe-dtb.py --mpss` keeps and checks them.
- `rmtfs@d7c00000` (4 MiB, client 1, MSS VM): Android allocates this buffer
  dynamically; here it is fixed in stock System RAM, clear of all carveouts.
- `ramoops@bfe000000`, loaded by the session, which saves any records to
  `/var/log/oneplus13/pstore-*`. Nothing has survived a reset so far: memory
  does not survive a forced (button) reset on this phone, and watchdog resets
  have left it empty too.
- IPA node from SM8650's with SM8750's interrupt (SPI 655), 3-cell GIC
  specifiers, AP-loaded GSI firmware, IMEM modem tables at 0x14683000 (stock
  `qcom,additional-mapping`).

## IPA patches (`kernel/modem/`)

1. **SM8750 data** (`0001`): SM8750 is IPA v5.5 like SM8550, but its
   IPA-local memory differs (196 filter/route statistics counters, which moves
   every later region; smaller PDN region), its SMEM item is 0xd800 bytes, and
   the vendor endpoint map (LAN RX 17, AP modem RX 24, modem AP RX 22; 16 and
   23 are coalescing pipes) differs from mainline's v5.5 table (a copy of
   v5.0's). Before this, the SoC reset within a second of the modem running.
2. **Init request TLVs** (`0002`): vendor drivers tell the modem the SMEM item
   size (TLV 0x24) and its filter/route statistics range (0x23). Without 0x24
   the modem allocates SMEM item 497 itself after the AP has, and asserts:
   `ipa_ipfltri_sys_mem_init:shared memory allocation failure of size 55296`.
   The peripheral statistics block (0x25) is behind the `per_stats` module
   parameter (off).
3. **Power until offline** (`0003`): mainline cleans up when the modem is about
   to stop and then lets runtime PM turn the IPA clock off while the modem is
   still shutting down. On SM8750 that hung the bus (ADSP and PCIe requests
   timed out) and the SoC reset. Vendor drivers keep an IPA clock vote until
   the modem is offline; so does this patch. An orderly stop now works.

`kernel/diag/op13-smem-peek.c` (read-only) reports an SMEM item's size and a
partition's free space; it showed item 497 present at 0xd800 bytes with about
400 KiB free, ruling out space.

## Status

- Boots with every boot; QMI services and `rmnet_ipa0` up; ModemManager
  creates the modem.
- Orderly stop works (and `native-reboot` uses it). Starting the modem again
  after a stop (also with the IPA driver reloaded in between, October 13)
  brings it up, and 57 ms later the **ADSP** reports a fatal error ("ERR FATAL
  happened", no reason string); ADSP recovery then resets the SoC. Sysmon is
  in place (both publish their subsystem-control services, instances 0x12
  and 0x14), so the ADSP is told of the modem's stop and start. Modem
  recovery stays disabled (`no-recovery`) until this is understood.
- Once (October 15, image 83's second boot) the modem came up at 10 s and its
  own watchdog stopped it at 51 s: "fatal error received:
  dog_hal_common.c:178:DOG detects stalled initialization". rmtfs and
  tqftpserv had started at 9 and 8 s, as usual; the next boot was normal (5G
  connected). With recovery disabled the modem stays down until a reboot.
  Not seen in other boots, but the per-boot kernel logs stop at about 80 KB,
  before 51 s, so older occurrences would not show.
- **SIM, data, SMS (October 14)** are described below.
- Not yet: calls (and call audio), the shell's telephony on this phone,
  GNSS through the modem.

## Picture messages (October 15)

Messages' MMS support (`overlay/mobile/messages.py` and `mms.py`, the Pixel's)
runs over ModemManager here: a WAP push arrives as a data SMS, is filed as
"downloading" and fetched from the carrier's server, and `send-mms` posts.
It needs the server and the mobile interface in
`/root/.config/omarchy-mobile/telephony.json`:
`{"mms": {"interface": "qmapmux0.0", "mmsc": "https://mmsc.example.invalid/", "proxy": ""}}`
Use the carrier's actual MMSC. In this test only the mobile bearer could
reach it. With no backend key, messages stay on ModemManager. SMS and MMS
arrived and the application saved the complete attachment. Sending
a picture message (`send-mms`, Messages' paperclip) needs an approved
recipient and is not tested yet.

## SIM, mobile data and SMS (October 14)

The test began with a physical SIM inserted into slot 1 while running.

- **The SIM.** The card reads as present with a USIM and an ISIM, but the
  firmware opens no provisioning session by itself (the OnePlus 7 Pro's did
  not either), so ModemManager fails with "GW primary session index
  unknown" / `sim-missing`. `qmicli --uim-change-provisioning-session` for
  the USIM application opens it. After restart, ModemManager registered
  on LTE and 5G NR with an automatically selected carrier profile.
- **Mobile data.** A GSM profile with a carrier-specific APN, route
  metric 700 and autoconnect enabled brings up a multiplexed bearer on
  `qmapmux0.0` over `rmnet_ipa0`, IPv6 plus 464XLAT-style IPv4; HTTPS 200
  through it in 0.18 s.
- **IMS and SMS.** On this network texts need IMS, and the modem's IMS stack
  asks the AP for its IMS PDN through QMI IMS DCM, as on the OnePlus 7 Pro
  (`devices/oneplus7pro/docs/cellular-sim-20260926.md`). Its
  `scripts/phone-qmi.py ims-dcm` serves it here too, with one fix: start the
  call on the profile index the modem names (0xFFFF0002, profile 2 = APN
  `ims`) rather than by APN name, which this modem accepted once and then
  refused with "call already present" (internal reason 236), even after a
  radio cycle and on a fresh mux. Then IMSA (bound to subscription 0)
  reports IMS registered over WWAN with SMS and voice available, and a
  test text was sent.
- **VoLTE calls connect** (dialing, ringing-out, active) while IMS is up,
  but carry no audio either way (the ADSP's voice path is not set up) and
  end after about 20 s, as on the OnePlus 7 Pro before its uplink worked
  (no RTP from the phone). The modem also dropped its IMS PDN once after
  about 9 minutes and never asked for it again, so the first call attempt
  failed; the DCM server now publishes itself again when a deactivation
  leaves no PDN for 20 s, which restarts the modem's handshake.
- `scripts/start-native-cellular.sh` (started by the boot session once the
  modem runs) opens the provisioning session for the card's USIM when none
  exists, restarts ModemManager if it already gave up, then stays as the
  IMS DCM server (`phone-qmi.py`, installed beside it).
