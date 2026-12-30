# The desktop as an account (October 18)

The OnePlus 13's desktop (Hyprland, the Quickshell shell and its apps,
PipeWire) runs as `mobile` (uid 1001), by default. Set
`OP13_USER` to the same alternative name for each setup command if needed.
The system's services stay root's: the camera lab, the modem, the
fingerprint service, Waydroid's container, the charge and thermal guards.

## The switch and the rollback

One file decides: `/etc/omarchy-mobile/session` with `user=mobile`. Every
session script sources `scripts/session-user.sh`, which reads it; without
the file they start root's desktop exactly as before. A missing or invalid
account in an existing file stops startup. Correct the file from recovery
or remove it for the explicit rollback.

```
session/install.sh                      # from the laptop: entry point, rules, scripts
setup-user.sh prepare                   # on the phone, as root: account, data copy
setup-user.sh switch                    # the next boot starts mobile's desktop
setup-user.sh rollback                  # the next boot starts root's again
```

`prepare` copies root's `.config`, `.local`, `.cache` and `Pictures` into
`/home/mobile` (root's copies stay as the backup), rewrites `/root/` paths in
the copied settings and puts `root-entry.sh` in place of the device adapters
in `~/.config/omarchy-mobile/`. `install.sh` keeps every file it replaces
once, in `/root/op13-dev/before-user-session/`.

Arch Linux ARM's `alarm` (uid 1000) is locked and renamed `android-system`:
the fingerprint service's Android programs run as uid 1000, so no person's
account may ever have it.

## Root's work from the desktop

The account is in `wheel`; there is no logind, so polkit grants by group
(`session/50-omarchy-mobile.rules`): NetworkManager, ModemManager,
iio-sensor-proxy, and `pkexec` of one program, `/usr/local/sbin/oneplus13-root`.
That dispatcher takes a fixed list of commands and checks every argument:

| Command | What runs |
| --- | --- |
| `suspend [--check] [--keep-dark] [--wifi-back] [--wake-after N] [--minute-tick] [--purpose P] [--network N]` | `adapter/suspend.py` (pkexec clears the environment, so the sleep policy's settings go as flags) |
| `reboot --check\|restart\|bootloader` | `adapter/reboot.sh` |
| `display-hook`, `call-audio`, `nfc` | the adapters of those names |
| `camera-supervisor --env APS_…=… ARGS` | the stock camera's photo supervisor, from the root-owned ready file; values are switches, counts, the app's preview socket and size only |
| `waydroid start\|stop\|status` | `scripts/waydroid-container.sh` |

Device nodes the desktop uses directly get the `video` group
(`session/70-omarchy-mobile.rules`): the backlight, the torch, the IR
blaster, the system dma-buf heap.

## The camera

The camera app starts the supervisor through the launcher the ready file
names (`aps-ready.sh` writes it when the session is not root's) and does not
look at the supervisor itself: the camera package stays root's (0700).

Preview frames come over a socket the app makes in
`/run/cam-hal/data/local/omarchy-aps/sockets/`, a folder owned by the
account with group root, mode 2710. The collector runs as root without
capabilities (enter-android), so it reaches the socket through the group,
which the setgid folder passes on; the app makes the socket 0660 and checks
that its peer is root. Photos and Hi-Res files the supervisor shares get the
account's group.

## Checked as mobile (October 18–19)

- The desktop, keyboard, audio, Bluetooth, Wi-Fi, modem and sensors.
- The fingerprint service (its socket in the account's group).
- Restart and bootloader from the power menu.
- Camera: preview in 4 s, stock 12 MP photos (3.9 s), 50 MP at night
  (the seven-frame plan, 4.1 s), the basic fallback when stock fails.

Still to check by hand: the lock screen with the PIN, incoming calls, the
sleep and AOD cycle over a night, Waydroid apps.
