# OnePlus 13 wireless bring-up

This is experimental CPH2655 Wi-Fi support. Scanning, association and traffic
now work from the installed native image, including automatic reconnect after
normal boot, and a 2.4 GHz hotspot shares mobile data (see Hotspot). Keep the
previous earlyflip image and stock backups described in [recovery](recovery.md).

## Verified on the handset

1. The private Peach power-sequencing profile votes the six stock rails and
   RF_CLK1 before raising GPIO16. PCIe0 and its PHY enumerate `17cb:110e`,
   revision 01, at Gen1 x2. AER counters were zero before firmware loading.
2. GIC ITS routing accepted the initial firmware stage but delivered no MHI
   interrupts. Removing only PCIe0's `msi-map` and `msi-map-mask` selects the
   existing DWC internal MSI interrupts. The IOMMU mapping stays enabled.
3. With DWC MSI, the stock `peach/amss20.bin` reaches MHI mission mode in about
   0.6 seconds. QMI returns chip ID 2, family 4, board ID ff, SoC 40210200 and
   firmware version 10097fff. Mainline MHI already handles this image's second
   ELF header; no MHI image-format patch is needed.
4. The stock-init probe accepts the exact US `bdwlan.b0a`, `regdb.bin`,
   `phy_ucode20.elf`, `aux_ucode20.elf` and `qdss_trace_config_v2.cfg` and receives
   firmware-ready. The optional TME RAM patch returns result 1/error 83, also
   present in both saved Android boots. Only that observed failure is tolerated.

The firmware-only probe blocks all WLAN-mode commands and ignores firmware-ready
for normal driver startup. The separate opt-in calibration probe now completes
stock calibration in approximately 8.4 seconds, sends OFF, and unloads cleanly.
It reports zero downloaded calibration-file bytes, matching the stock BDF
CalDB=0 path; no factory calibration is modified. QMI transactions may return
a positive decoded-message length on success, which the probe normalizes.

The station probe adds an MHI power cycle after calibration/OFF, retaining the
DMA buffers and advertising cal_done=1 on the next firmware boot, as CNSS does.
Without that restart, the firmware times out on the next INI command. With it,
the normal firmware, CE and WMI startup reaches Linux interface registration.
The initial station-only profile had an invalid interface-combination list;
a corrected profile omits combinations for a single station. The borrowed
WCN7850 radio-kill GPIO was also disabled: the phone has no such switch.

The first passive scan found 63 BSS entries across 2.4, 5 and 6 GHz. The driver
retains the stock self-managed US regulatory domain and uses signed Linux
regulatory data. It logs a rejected country update and a regulatory update
timeout during association; the existing firmware domain remains in force.
No country or power restrictions were overridden.

On the owner's selected network, 5 GHz WPA2 association, DHCP, DNS and HTTPS
passed. The initial DHCP attempt stalled; retrying with NetworkManager restarted
succeeded, and a subsequent disconnect/reconnect also passed. A 32 MiB transfer
in each direction verified matching SHA256 hashes, at about 93 Mbps download
and 82 Mbps upload on this test path. This is not a maximum-throughput result.
There were no new kernel faults during scanning, association or transfers.
A subsequent clean RAM boot and installed normal boot both have taint 4096
(out-of-tree modules only), with no kernel WARN/OOPS. Screen-off/wake preserved
12 consecutive ping replies and a later HTTPS request. Suspend to RAM is
covered below.
Physical power-off followed by the owner's Power-button boot also passed:
Wi-Fi reconnected automatically, HTTPS passed and the desktop stayed responsive
through its normal idle screen-off and wake. No kernel warning taint was added.

Factory MAC retrieval through modem DMS is not implemented. Firmware returns
a placeholder; before interface-up, the probe replaces it with a random local
unicast identity saved privately on the handset. NetworkManager's default for
new profiles is a stable address per network. Password entry uses the existing
on-phone helper; credentials are not copied into this repository.

Twenty selected TCL/REO/WBM register offsets match the official Peach v2
headers. The basic TCL/REO/WBM descriptors are 32 bytes and CE source descriptors
16 bytes, matching the current HAL. Other ring/descriptor details remain under
validation. Stock exposes eight TCL banks; the borrowed profile uses seven,
a conservative subset. Station probes disabled AP (back since the hotspot
patch) and monitor support, idle power saving and automatic crash recovery.

## Suspend to RAM

With `kernel/peach-ath12k-suspend.patch` and
`kernel/qrtr-mhi-new-endpoint-on-resume.patch`, Wi-Fi comes back after
suspend to RAM: connected (mac80211 stops the interface, the chip is
powered off, NetworkManager reassociates a few seconds after resume) or
rfkill-blocked, and across three suspends in one boot. The ath12k patch
lets a FW_READY after the first take the normal restart path, without
repeating calibration. The qrtr-mhi patch registers a new QRTR endpoint
after the channels were reset: this kernel's QRTR core sends the host's
HELLO only for a new endpoint, and the rebooted firmware announces its
QMI service only after that HELLO. Details are in [power](power.md).
With WoWLAN triggers set (`iw phy phy0 wowlan enable magic-packet
disconnect`) the firmware stays associated through suspend (no
deauthentication, no reconnect after resume). Waking on a packet does not
work yet: the WAKE# line (TLMM 104) was described active high, so the PCI
core armed a level-high wake interrupt on an idle-high line (fixed in
image `native-persistent59-wakelow`), and even then, with the root port's
wakeup enabled, a WoW suspend aborts at once ("Wakeup pending. Abort CPU
freeze"), apparently the chip pulling WAKE# as it enters M3; without
wakeup it sleeps but a magic packet does not wake it.

A firmware crash in a WoW sleep (October 20, once in about 5.5 hours of
sleeps) is found on the wake ("Did not enter M0 state ... SYS ERROR
Detect"). Restarting the firmware inside the driver is not safe here: it
failed to reach HTT, and the next start used rings the failure had freed (an
oops, then a reset). So the driver marks the firmware dead
(`/sys/module/ath12k/parameters/peach_fw_dead`), the suspend adapter starts
`wifi-recover.sh` (rmmod/insmod as at boot, the saved local address and the
WoWLAN trigger again, at most three times an hour), and sleep waits while
it runs. A crash while awake starts it through udev
(`session/71-oneplus13-wifi-recover.rules`).

Off a network the chip is parked instead (October 20, night): the crash came
in WoW sleeps off a network, and before WoW about 1,900 sleeps that powered
the chip off and booted it on the wake had no Wi-Fi error. Parking keeps the
boot out of the wakes too (it took 1.1 s each: 0.68 s for MHI to reach
mission mode, 0.40 s for QMI and FW_READY). After two minutes off a network
(Wi-Fi enabled, no hotspot) the suspend adapter soft-blocks Wi-Fi and writes
1 to ath12k's `peach_park`: the chip is powered off the way the boot's
post-calibration restart does it, with the phone awake, and suspend and
resume leave it alone (parked wakes 0.2 s, as with WoW). Writing 0 boots it
again (1.1 s; a failed boot marks the firmware dead and the driver is
reloaded); the interface cannot start while parked. It boots when the screen
lights (the display hook's `--wifi-back`) and every 30 minutes for a look:
until NetworkManager's first scan is in (its `LastScan`, about 7 s; 8 s in
all at about 1.2 W, some 0.6 mAh), and when a saved network is in it up to
25 s to join it; no look without a saved network. Coming back to a network
while the phone is dark is noticed at the next look. Wi-Fi that the owner
turns off is parked at once (the record says `off`) and stays so, with no
looks and nothing at the lit screen, until it is turned on: Settings' radio
switch and the hotspot go through the adapter (`adapter/wifi.py on`, which
boots the chip before NetworkManager's radio), and a radio turned on past it
(`nmcli radio wifi on`) is seen at the next lit screen. NetworkManager keeps
the owner's switch (`WirelessEnabled` in its state file) apart from our
radio block, which it logs as "disabled by radio killswitch".

Joining after Wi-Fi comes back took about 14 s: NetworkManager scanned with
a random address (`wifi.scan-rand-mac-address`), then set the profile's own
address to connect, which takes the link down and up (it does so for any
address change), the driver's channel list changes (6 GHz enabled) and
wpa_supplicant scans everything again (6.5 s each). Scans now use the
phone's own address (`NetworkManager-oneplus13.conf`) and it joins after the
first scan, about 7 s (October 21). Settings' "Private scanning" puts the
random address back (`/etc/NetworkManager/conf.d/25-oneplus13-scan-privacy.conf`,
applied at once with `nmcli general reload conf`) for public places. The
firmware's own per-scan random address (`WMI_SCAN_ADD_SPOOF_MAC_IN_PROBE_REQ`)
would need NetworkManager to ask for it, which 1.58 does not.

### Wi-Fi only at known places (October 21)

A Settings switch (Wi-Fi, "Only at known places"): Wi-Fi stays parked away
from the places where the phone has been on a network, with no looks and no
scanning, so no power spent and nothing that a fake access point could
answer. Places are cell towers, not GPS: going into a sleep on a network,
the suspend adapter asks the modem for its serving cell (`qmicli
--nas-get-cell-location-info`, 20 ms) and keeps the tower, the gNB (5G NR
cell ID without its 12 cell bits) or the eNB (LTE cell ID without its 8),
with the network's name, in `/var/lib/omarchy-mobile/oneplus13/wifi-places.json`
(root's, 0600, the 64 most recent, never sent anywhere). Cell IDs can change
when switching sectors or frequency bands on the same tower. Learning runs only with the switch on; turning it on learns the
network the phone is on.

With it on, a parked phone looks for a network only when the modem is on a
known tower: at the next wake (asked at most every 5 minutes asleep, and at
each sleep entry), the same tower again after 30 minutes. The lit screen
boots the chip only there. Elsewhere Wi-Fi stays off until turned on in
Settings; a network joined then is learned at the next sleep. A tower that
also serves somewhere else nearby makes a look there too (a few seconds of
scanning); a home tower not learned yet keeps Wi-Fi off there until one
sleep on the network learns it. "Forget known places" drops them all.

### When Wi-Fi misbehaves: where to look

- `/var/log/oneplus13/wifi-recover.log`: each reload, why, and the readable
  lines of the firmware's dump (`Asserted in:PC:CALLER, line#N` is the
  crash's own; most other lines are message templates in its RAM).
- `/var/log/oneplus13/wifi-crash/ath12k-*.bin.zst`: the last five firmware
  dumps (`ATH12K-FW-DUMP` header, then paging, RDDM and host memory TLVs;
  about 22 MB, 6.5 MB compressed). `zstd -d`, then `strings`.
- `/var/log/oneplus13/syslog` (BusyBox syslogd, started by `session.sh`):
  wpa_supplicant (associations, disconnects and their reasons) and
  NetworkManager (`backend=syslog` in its configuration).
- `/var/log/oneplus13/kernel-warnings.log`: besides warnings, the driver's
  (`ath12k`, `mhi`) and the station's (`wlp1s0`) lines, each header with
  `wall=EPOCH` (the kernel's own clock stops in a sleep).
- `~/.local/state/omarchy-mobile/sleep.log` tracks `wifi_link` per sleep (the
  signal going into it in dBm, or `none` off a network) and `awake_in_call`
  (0.3 s normally with WoWLAN; tens of seconds means a driver held the wake).

## Hotspot (October 14)

The phone shares mobile data over a 2.4 GHz Wi-Fi hotspot, through the
shared `omarchy-mobile-hotspot` helper (Settings > Network) like the Pixel's.
As on Android, Wi-Fi leaves its network while the hotspot is on and goes
back when it is off.

- `kernel/peach-ath12k-hotspot.patch` (after the suspend patch) adds AP mode
  to the Peach profile: `iw list` now offers managed + AP (one station plus
  access points, up to two channels). Installed in `/opt/oneplus13-wifi`
  (the station-only module is kept in `before-ap/`, the release AP pair in
  `release-ap/`).
- NAT: the kernel has no nf_tables and Arch's `iptables` is the nf_tables
  one, so NetworkManager's firewall is off (`firewall-backend=none` in
  `adapter/NetworkManager-oneplus13.conf`). `adapter/hotspot-dispatcher.sh`
  (`/etc/NetworkManager/dispatcher.d/52-oneplus13-hotspot`) loads the NAT
  modules from the private module tree when the hotspot comes up, adds the
  legacy-iptables MASQUERADE and a TCP MSS clamp (mobile data's MTU is 1472),
  and unloads the NAT and mangle tables when it goes down, so nothing tracks
  packets while the hotspot is off. NetworkManager enables forwarding on the
  hotspot and mobile data interfaces itself; `dnsmasq` (2.93, from Arch Linux
  ARM) serves DHCP and DNS.
- The NAT modules come from `kernel/hotspot.config` applied to a copy of the
  running image's tree (`out/linux-op13-nat`). Only modules change:
  `nf_conntrack` gains NAT state, so the 16 netfilter and bridge modules
  already in the private tree were rebuilt with it (old copies in
  `/root/op13-dev/modules-before/nat`) beside 16 new ones. nf_tables would
  change `struct net` and `sk_buff` and needs a full image.

Results with a laptop as the client: WPA2/WPA3, DHCP and DNS, Wi-Fi 6 2x2 at
229-258 Mbit/s link rate; 103-164 Mbit/s phone to laptop on the Wi-Fi alone;
through NAT to mobile data typically 48-70 Mbit/s down and 65 Mbit/s up
(the phone's own mobile data did 82 Mbit/s at the same time). Some single
5 MB runs fell to 2-4 Mbit/s while the next ones were fast; the phone sent no
TCP resets and its interfaces dropped 4 packets in total, so this looks like
the mobile link. Hotspot on/off
cycles return to the home network.

Open:

- **5 GHz hotspot**: the access point starts on channels 36 or 149 and beacons
  (clients see it), with the same host commands as on 2.4 GHz, but the
  firmware delivers no management frames at all: zero WMI management RX
  events with `debug_mask=0x100` in a debug build
  (`out/native-persistent20-pcie-msi/ath12k-ap-dbg`; 2.4 GHz: hundreds),
  so clients' authentication goes unanswered. Setting the firmware's
  country explicitly (that build also takes user regulatory hints; `iw reg
  set CA` then `US`, both accepted) did not change it. Settings offers no band choice, so the helper's 2.4 GHz default
  stands; `set band 5` from the command line gives an unjoinable hotspot.
  October 15, with `hostapd` 2.12 (Arch Linux ARM, installed for this) on
  the bare interface: a legacy 802.11a network (no 11n/ac/ax/be, country
  US) on channel 36 received no management frames either, and the laptop
  did not even list it, while the same method on 2.4 GHz channel 6 was
  listed, joined and received probe requests. So it is not the EHT/HE
  modes; the firmware's 5 GHz access point does not work from this driver.
  October 15, stock OxygenOS (qcacld 5.2.1.119O, same firmware family):
  `cmd wifi start-softap ... -b 5 -f 5180` came up on channel 36 (40 MHz;
  `-f 5745` gave 153/149) and the firmware passed up management frames at
  once: about 10 `WMI_MGMT_RX` events a second on channel 36 (neighbours'
  beacons, 6 Mbit/s), with no client joining. The qcacld debugfs WMI logs
  (`/sys/kernel/debug/qca_cld3_peach_v2/WMI_SOC0_PDEV0`, first 16 bytes of
  each command) are in `out/stock-sap-20261015`; `scripts/wifi/wmi-log-decode.py`
  names them from the vendor `wmi_unified.h` (`out/fw-api`, from the OnePlus
  kernel-modules tree) or ath12k's `wmi.h`. Stock's AP start, in order:
  vdev create (AP); `SET_MULTIPLE_PDEV_VDEV_PARAM` batches; adaptive OCS off;
  WoW wake events and patterns; enhanced multicast filter; `COEX_MULTIPLE_CONFIG`;
  pdev params burst 1, CCK TX FIR override 0, hysteresis 1; channel-avoid
  update; **a scan on the AP vdev itself** before it starts; RTS and
  fragmentation thresholds on every vdev; HE MU mode; the BSS peer;
  `VDEV_CHAINMASK_CONFIG`; custom aggregation sizes; DFS phyerr offload;
  vdev start (beacon interval 100, DTIM 2); GTX; keepalive; HE ops; DCS off;
  **`VDEV_SET_TPC_POWER` on 5 GHz** (ath12k sends it on 6 GHz only); WMM;
  probe and beacon templates; vdev up; OBSS color detection; IPA offload;
  TWT off; group key. ath12k sends the DFS offload at start, and no chainmask
  config, no AP-vdev scan and no 5 GHz TPC command. Next on Linux: the
  `ath12k_wmi_cmd` tracepoint (full buffers) for our AP start, then add the
  missing commands one at a time, the TPC power and the pre-start scan first.
  Our own 5 GHz and 2.4 GHz AP starts (debug logs saved on the phone as
  `/root/op13-dev/ap5-start-debug.log` and `ap24-start-debug.log`, copies in
  `out/stock-sap-20261015/ours`) send the same command sequence on both
  bands.
  Tried October 15: stock's `VDEV_CHAINMASK_CONFIG` (0x5021, two chains and
  two streams on both bands) from an experimental ath12k
  (`out/native-persistent20-pcie-msi/ath12k-ap5`, module parameter
  `peach_ap_chains`, off by default). With the TLV tag from the vendor
  header (0x301) the firmware crashed into RAM-dump mode at the AP's vdev
  creation, both before and after the BSS peer (stock's order); Wi-Fi then
  stays down until a reboot. The vendor tag enum (the OnePlus fw-api
  `wmi_tlv_defs.h`) and ath12k's disagree from about 0x29e on (vendor +2,
  +6 at 0x334, +18 at 0x3B5; ath12k puts the chainmask config at 0x2ff), so
  which numbering this firmware uses for newer tags is open. The installed
  driver was restored each time (`/opt/oneplus13-wifi/before-ap5`).
- Once, after the first hotspot session, an NM restart and a reassociation
  to the home network, the chip wrote to an unmapped address (one SMMU fault,
  SID 0x1400) and every WMI command timed out after that, holding the network
  lock until a reboot (log in `/var/log/oneplus13/wifi-ap-hang-20261014.log`).
  It did not recur in two more hotspot cycles, four NM restarts and two
  handshakes interrupted on purpose. Automatic firmware recovery is still
  disabled.
- Hotspot beside a Wi-Fi connection (a second interface, as on the Pixel) is
  not tried; the driver allows it.
- Fixed: every association and interface change used to wait out a 3 s
  "Timeout while waiting for regulatory update" (3 to 12 per boot). The
  802.11d country updates after scans are rejected by the firmware (status 1,
  it keeps its regd) and ath12k dropped that event before learning its radio,
  so the waiter was never released. `kernel/peach-ath12k-regulatory.patch`
  (after the hotspot patch) releases it for a dropped event and logs the
  firmware's status; 0 timeouts per boot since (installed in
  `/opt/oneplus13-wifi`, previous module in `before-reg/`). The wiphy stays
  self-managed US from the stock BDF; the global domain stays `00`.

## VPN (October 19)

OpenVPN through NetworkManager: Arch's `openvpn`, `networkmanager-vpn-plugin-openvpn`
and `pkcs11-helper` (installed with `pacman -U`, no GTK editor). Settings >
Network adds one from an `.ovpn` (or a WireGuard `.conf`) in Downloads,
Documents or the home folder, keeps its username and password, and turns on
**Always on**: up by itself on mobile data and any Wi-Fi but the ones marked
home, down on those (`overlay/mobile/vpn.py`). NetworkManager's importer
refuses `compress stub`; the import rewrites it to a bare `compress`, the same
framing. Root parts, installed by hand on this phone:

```
install -m755 -o root overlay/mobile/vpn.py /usr/local/lib/omarchy-mobile/omarchy-mobile-vpn
install -m755 -o root overlay/mobile/vpn-dispatcher.sh /etc/NetworkManager/dispatcher.d/55-omarchy-mobile-vpn
```

The dispatcher runs the root copy, never the account's, and logs to
`/run/omarchy-mobile-vpn.log`. A profile, its keys and the server's name stay
on the phone (`/etc/NetworkManager/system-connections`, the importer's
`~/.local/share/networkmanagement/certificates`, both 0600) and never in git.

### The phone's own OpenVPN, kept up while in use (October 21)

The test profile used the wrong transport for the server and the
certificate needed `--x509-username-field`. NetworkManager's plugin
could not pass this option. NetworkManager also drops the tunnel when
the underlying connection goes away. The phone now runs `openvpn`
(`vpn.py tunnel`; the profile, keys and password stay NetworkManager's):

- **Routes.** The server's pushed routes use metric 1000, below the
  priority of Wi-Fi at 600. App hosts use the tunnel at metric 50,
  keeping an established stream on one route across network changes.
- **Roaming.** With UDP the server identifies the peer by peer ID.
  One keep-alive HTTP connection through the tunnel carried requests
  every 200 ms. Turning off Wi-Fi caused a 0.6 s pause (one 1.1 s pause later on
  mobile data); Wi-Fi back on, no pause. A connect takes 1.6-1.8 s.
- **Packet size:** mobile data's link takes 1472 bytes (464XLAT), and the
  server pushes a 1500-byte tunnel, so a full tunnel packet went out at
  about 1550 bytes and was lost once fragmented: pings and small pages
  passed, music stopped (a 352 KB file stalled after 4 KB, October 21).
  UDP tunnels get `--mssfix 1400 mtu` (TCP inside them sends segments to
  fit) unless the profile sets its own: the same file in 0.4-0.6 s.
- **When it is up:** the always-on one while the phone is in use (screen
  on, or audio playing with it off), and down just before the phone sleeps:
  the server's keepalives (ping 10) would wake a sleeping phone every 10 s.
  The sleep policy does both (`sleep.py`, Tunnel); a car connecting brings it
  up before music resumes (`CarResume.qml`). Brought down by hand with the
  screen on, the sleep policy had it back in 2.8 s.
- **Root:** `oneplus13-root vpn-tunnel up [NAME]|down|status` runs the root
  copy; `~/.config/omarchy-mobile/vpn-tunnel` is its adapter. State, log and
  the login file (0600) are in `/run/omarchy-mobile-vpn/`.

Remaining test — how long a weakening Wi-Fi link delays a transition to
cellular data. Tunnel packets stay on Wi-Fi until NetworkManager lets go.

## IPv6 on Wi-Fi (October 20)

On an IPv4-only Wi-Fi network the only IPv6 default route belonged to
the modem. Dual-stack sites used cellular data even with Wi-Fi active.
When mobile data was unavailable, HTTPS requests stalled. To constrain
traffic to the default network's available address families,
`overlay/mobile/ipv6-dispatcher.sh` adds an unreachable IPv6 default at
metric 650 (between Wi-Fi's 600 and mobile's 700) while a link other than
mobile data carries the IPv4 default and has no IPv6 route of its own, and
removes it otherwise. Dual-stack connections then fail at once and go over
IPv4 on the Wi-Fi; a socket bound to `qmapmux0.0` (MMS) still gets mobile's
route.

```
install -m755 -o root overlay/mobile/ipv6-dispatcher.sh /etc/NetworkManager/dispatcher.d/56-omarchy-mobile-ipv6
```

## SSH over Wi-Fi on trusted subnets (October 21)

Root SSH is USB's (`scripts/native-arch-services.sh`, 10.77.13.1). When that
link failed with the camera on, nothing could reach the phone, so it also
answers on explicitly allowed Wi-Fi subnets. `adapter/ssh-wifi-dispatcher.sh`
(`/etc/NetworkManager/dispatcher.d/56-oneplus13-ssh-wifi`) runs a second
`sshd` on the Wi-Fi address while that address is in a subnet listed in
`/etc/omarchy-mobile/ssh-wifi` (local configuration only), for clients
in that subnet only
(`AllowUsers root@SUBNET`), with USB's rules otherwise: the same host key,
root by key only, no passwords, no forwarding, three tries. Off that network
or off Wi-Fi (parked included) it is stopped. Run the script with
`wlp1s0 up` to apply a change of the file.

The laptop's `ssh` wrapper (in `out/`, the session's key beside it) goes over
USB when 10.77.13.1 answers a ping, else over Wi-Fi to the last address
known, else the one the laptop's neighbour table has for the phone's Wi-Fi
MAC, checking the host key as USB's (`HostKeyAlias`).

## Firmware-only shutdown

Removing the initial capabilities-only driver skipped hardware-group power-down
because that group never started. Reloading left a stale MHI IPCR child and
produced a QMI/MHI use-after-free fault and an IOMMU fault. The test was recovered
by syncing and remounting the native filesystem read-only before bootloader
restart. Do not repeat an unload/reload cycle with that probe.

The first correction still ran cleanup for an uninitialized hardware data path,
and the normal power-down guard skipped MHI because CE initialization had not
completed. Removal reset the phone, which recovered into installed Omarchy.
The corrected probe skips that group cleanup and checks MHI power-on state
independently of CE initialization. Two firmware-ready/unload cycles now pass
in the same boot, with no stale IPCR child or new kernel taint. These fixes are
scoped to the firmware-only Peach profile; revisit them when enabling its normal
data path. The station version uses normal removal once registered. A registered
interface unload passed before connection testing; removal after connected
traffic also passed in a clean boot, without new taint or a stale MHI child.

## Source and artifact map

- `kernel/sm8750-oneplus13-pcie.dts`: optional rails, power sequence and PCIe PHY.
- `kernel/sm8750-oneplus13-pcie-msi.dts`: DWC MSI selection.
- `kernel/peach-pwrseq-enumeration.patch`: private PMU binding and PCI endpoint.
- `kernel/peach-ath12k-bootprobe.patch`: capabilities-only ath12k profile.
- `kernel/peach-ath12k-stock-init-probe.patch`: incremental stock firmware setup
  and experimental shutdown changes. Apply after the bootprobe patch.
- `kernel/peach-ath12k-calibration-probe.patch`: opt-in one-shot calibration
  extension; completion/OFF/unload verified. Mission mode remains blocked.
- `kernel/peach-ath12k-station-probe.patch`: experimental station startup after
  calibration and MHI restart. Apply after the calibration patch. Both module
  parameters must be enabled explicitly. These four patches and the suspend
  patch apply cleanly to the original ath12k sources and reproduce the
  modified files that were built.
- `kernel/peach-ath12k-suspend.patch`: suspend support (restart on a later
  FW_READY, `supports_suspend`). Apply after the station patch.
- `kernel/peach-ath12k-crash-asleep.patch` (after the regulatory patch): a
  firmware crash no longer stalls every wake. A crash (MHI_CB_EE_RDDM, awake
  or found on a resume) fails the firmware's commands at once and sets the
  read-only parameter `peach_fw_dead` (1 while its RAM dump is saved through
  devcoredump, `CONFIG_ATH12K_COREDUMP` built in, then 2 and a uevent
  `ATH12K_PEACH_FW=dead`); suspend and resume then leave the chip alone; a
  resume that never completed lets the next power-off force MHI down (so an
  unload removes `mhi0_IPCR`); a failed power-up no longer waits out the
  20 s restart. `scripts/wifi-recover.sh` saves the dump and reloads the
  modules. `peach_park` powers the chip off while awake and back on (below);
  the interface cannot start while parked. The one-shot test parameter
  `peach_test_crash_in_wow_ms` asks the firmware to assert that long into
  the next WoW sleep. Details in [power](power.md).
- `kernel/peach-ath12k-scan-vdev-no-radio.patch` (after the crash-asleep
  patch, October 22): a resume that found the firmware gone ("resume with
  hardware scan still in progress", key removals failing with -EIO) failed
  mac80211's reconfig, cfg80211 stopped the interfaces from inside the
  resume, and the scan vdev's clean-up dereferenced a link vif with no radio
  (`arvif->ar` NULL): an oops in the async resume worker, the resume never
  finished, and the phone stayed asleep with idle CPUs (the watchdog counts
  busy time only) until a forced reset. The clean-up now leaves such a vif
  alone. Built in `out/ath12k-crash-asleep` (the unchanged build reproduced
  the installed module byte for byte; only `mac.o` changed), installed with
  the release's SHA256SUMS updated (previous in
  `/root/op13-dev/wifi-before-scan-null`) and loaded by `wifi-recover.sh
  --force`. The suspend adapter also waits for a running scan to end
  (wpa_supplicant's `Scanning`, 8 s at most) before each sleep, the trigger
  both times; the sleep log notes `scan_wait`.
- `kernel/qrtr-mhi-new-endpoint-on-resume.patch`: `qrtr-mhi` (built out of
  tree for the bundle) re-registers its endpoint across suspend.
- `scripts/start-native-wifi.sh`: optional startup with handset, kernel,
  DWC MSI, IOMMU and file-hash checks. A persistent interrupted-start marker
  prevents repeating a failed initialization on the following boot.
- `adapter/NetworkManager-oneplus13.conf`: keeps USB unmanaged, Wi-Fi power
  saving on, scans from the phone's own address.
- `adapter/ssh-wifi-dispatcher.sh`: SSH over Wi-Fi on configured subnets only.
- `adapter/wifi.py`: Settings' Wi-Fi adapter (oneplus13-root `wifi`): the
  radio switch around the parked chip, known places, private scanning.

The validated MSI image, retained as a Wi-Fi rollback, is
`out/native-persistent20-pcie-msi/boot-persistent.img`, SHA256
`3aba4fe36fecfa44e53701d14423a1c40bf6b0666b337400ce42b23f6bb1ef85`.
Its actual embedded DTB was produced by deleting only the two MSI properties
from the already-tested enumeration DTB. Files prefixed `compiled-` in that
directory are separate, untested build variants.
The current installed Bluetooth revision adds only `aliases/serial0` to that
tree and preserves this Wi-Fi path; its image and hash are in
[recovery](recovery.md).

The verified package is installed at `/opt/oneplus13-wifi` on the handset.
`native-persistent-session.sh` starts the shared system bus before launching
the optional Wi-Fi helper after desktop readiness. An initial normal-boot test
exposed this bus dependency; correcting the ordering restored automatic startup.
The helper checks SHA256SUMS and exposes firmware to the outer initramfs:
the kernel firmware worker cannot use the Arch chroot's path directly.
All modules match the probe20 ABI. A failure leaves
`/var/lib/omarchy-mobile/oneplus13/wifi-starting`; inspect the log and clear
that marker explicitly before retrying in a clean boot. The older earlyflip
image lacks the required DT nodes and safely fails the helper's initial guard.

Private evidence is under `out/native-persistent20-pcie`,
`out/native-persistent20-pcie-msi` and `out/wireless-survey`. Firmware comes from
the verified handset backup: `firmware.tar` and `odm_a` extracted from `super.img`.
Stock-init manifests record original paths, sizes and hashes. These files,
calibration data, logs and network credentials must remain uncommitted.

## References

The primary reference is OnePlus's
[SM8750 vendor source](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750/tree/d50b305f7da9e14715a25120a4ac7b1a4b8b97c3/vendor/qcom/opensource/wlan),
including CNSS2, its QMI protocol definitions, Peach HAL and stock device tree.
The local source manifests pin individual URLs and hashes.

The related [pagani port](https://github.com/renhiyama/pagani-linux/commit/c49d202f6c16e2b0f9e4d762a031ebf082a7f2cc)
provided starting points for the six-rail profile and ath12k additions. Its
TME/QDSS QMI layouts match the official source. Its PDC voltage overrides and
skipped PHY firmware were not adopted: this probe follows the CPH2655 stock
rail ranges and firmware sequence. Its presence does not establish usable
OnePlus 13 Wi-Fi.
