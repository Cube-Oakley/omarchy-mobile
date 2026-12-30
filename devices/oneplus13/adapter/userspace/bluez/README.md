# BlueZ with AVRCP cover art (OnePlus 13)

A car's screen shows the album art of what the phone plays when the phone's
AVRCP target offers cover art (AVRCP 1.6, BIP over OBEX). Arch's BlueZ 5.87
has only the controller side. Jan-Michael Brummer's "Add cover art support"
(f564a391812ee22092d379939d4d55ca74a44afa, 2026-09-07, posted to
linux-bluetooth; in the GitHub network of bluez/bluez, not yet in master)
adds the target side: obexd's `bip_avrcp` plugin finds the image a handle
names by asking every MPRIS player on the session bus for `mpris:artUrl`
(a local `file://` image, at most 1 MB, served read-only as it is), and
bluetoothd puts the handle in the track's metadata. The browser writes each
page's artwork as a 200x200 JPEG for it (overlay/mobile/browser).

Installed October 20: bluetoothd and obexd from f564a39
(5.87-129), built natively on the phone with Arch's configure options
(minus mesh, btpclient, manual pages and CUPS) and
`0001-obexd-without-libical.patch` (the phone has no libical; only the
phonebook plugins need it).

`0002-avrcp-addressed-player.patch` (October 21): a car selecting the
already addressed player lost its play status and track notifications
(the id went out byte-swapped and every notification was completed as
"addressed player changed"); its screen showed no play state, progress,
titles or art. bluetoothd rebuilt with it in the phone's tree
(`make src/bluetoothd`, stripped; the previous one is
`/root/op13-dev/bluez-obex/bluetoothd.before-avrcp`).

`0003-a2dp-sink-wake.patch` (October 21): bonded A2DP sinks (cars,
headphones) may wake the phone, so a car finds a sleeping phone and
connects by itself; `WakeAllowed` on the device turns it off (the
laptop, paired for tests, has it off).

`0004-bip-pixel-format.patch` (October 21): the image properties give
the pixel size as BIP writes it (`200*200`, not `200x200`); the car read
them and gave up before. obexd rebuilt in the phone's tree (`make
obexd/src/obexd`; previous binary `/root/op13-dev/bluez-obex/obexd.before-pixel`).

The car's audio link also needs the kernel to keep it through suspend:
`devices/oneplus13/kernel/bluetooth-suspend-keep-wake-acl.patch` (on top
of the LE one), in the module at `/opt/oneplus13-bluetooth/RELEASE/`
since October 21 (`out/car-audio-20261021`; Astra's LE-only module is
`/root/op13-dev/car-audio-update/backup/bluetooth.ko`).

## Build (on the phone, sources prepared on the laptop)

    git clone https://github.com/bluez/bluez && cd bluez
    git fetch origin f564a391812ee22092d379939d4d55ca74a44afa && git checkout FETCH_HEAD
    git apply .../0001-obexd-without-libical.patch .../0002-avrcp-addressed-player.patch \
        .../0003-a2dp-sink-wake.patch .../0004-bip-pixel-format.patch
    ./bootstrap   # autotools: laptop
    # on the phone, in the copied tree:
    ./configure --prefix=/usr --mandir=/usr/share/man --sysconfdir=/etc \
        --localstatedir=/var --libexecdir=/usr/lib --with-dbusconfdir=/usr/share \
        --with-dbussystembusdir=/usr/share/dbus-1/system-services --enable-sixaxis \
        --enable-hid2hci --enable-experimental --enable-datafiles --enable-library \
        --enable-deprecated --enable-midi --disable-manpages --disable-mesh \
        --disable-btpclient --disable-cups
    nice make -j6 && make install DESTDIR=/root/op13-dev/bluez-obex-stage

## Install and roll back

`install.sh` (here; on the phone in /root/op13-dev/bluez-obex) keeps Arch's bluetoothd in
`/root/op13-dev/bluez-arch-backup`, strips and swaps in the staged
bluetoothd and obexd, adds `org.bluez.obex.service`, and restarts bluetoothd
as `start-native-bluetooth.sh` starts it (the phone key's loop paused
meanwhile, so it reconnects afterwards). Back to Arch's: stop obexd, then

    cp -a /root/op13-dev/bluez-arch-backup/bluetoothd /usr/lib/bluetooth/bluetoothd
    rm /usr/lib/bluetooth/obexd

and restart bluetoothd the same way.

install.sh also sets BlueZ's device class to a phone (main.conf `Class =
0x00020c`, smartphone; Arch's default reads as "miscellaneous"), since car
head units list phones when they search (backup beside bluetoothd).
`restart-bluetoothd.sh` restarts bluetoothd after a change, the phone key's
loop paused meanwhile.

The session (overlay/mobile/start-mobile.sh) starts `mpris-proxy` (the AVRCP
target for the MPRIS players) and, when obexd has `bip_avrcp`,
`obexd -n -p bluetooth,bip_avrcp` (cover art alone: no file transfer,
messages or phonebook). The adapter then lists the Imaging Responder
(0x111b) beside the A/V Remote Control Target.
