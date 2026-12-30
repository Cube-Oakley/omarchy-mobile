#!/usr/bin/env python3
"""The OnePlus 13's own Wi-Fi switches, for Settings (as root, through
oneplus13-root wifi). Prints one JSON object.

  status                  supported, known_places_only, scan_privacy,
                          places (towers learned), here (at one now), parked
  on | off                the Wi-Fi radio: on boots a parked chip first (the
                          sleep code parks it off a network, suspend.py), off
                          parks it at once
  known-places on|off     Wi-Fi only at known places: the sleep code learns
                          the cell towers the phone is on while on a saved
                          network and keeps Wi-Fi off, with no scanning, away
                          from them until it is turned on again
  forget-places           drops the learned towers
  scan-privacy on|off     a random MAC address in scans (privacy from the
                          networks around, about 7 s more to join: the
                          address changes back to join, docs/wireless.md)

The choices are kept in suspend.WIFI_SETTINGS, the towers in
suspend.WIFI_PLACES (root's, 0600, never sent anywhere).
"""
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import suspend  # noqa: E402

PRIVACY = Path('/etc/NetworkManager/conf.d/25-oneplus13-scan-privacy.conf')
PRIVACY_TEXT = """\
# Written by Settings (oneplus13 wifi.py scan-privacy on): random MAC
# addresses in scans; 10-oneplus13.conf turns them off for a faster join.
[device-oneplus13-scan]
match-device=interface-name:wlp1s0
wifi.scan-rand-mac-address=yes
"""


def nmcli(*args):
    return subprocess.run(['nmcli', '--wait', '10', *args], capture_output=True,
                          text=True, timeout=20).returncode == 0


def status():
    settings = suspend.wifi_settings()
    here = None
    if settings['known_places_only']:
        here = suspend.known_site_here() is not None
    return {'supported': suspend.WIFI_PARK.exists(), **settings,
            'places': len(suspend.known_sites()), 'here': here,
            'parked': suspend.park_reason()}


def save(key, value):
    data = suspend.wifi_settings()
    data[key] = value
    suspend.write_root_json(suspend.WIFI_SETTINGS, data)


def radio(on):
    with suspend.park_lock():
        if on:
            if suspend.wifi_parked():
                suspend.unpark_wifi()
            ok = nmcli('radio', 'wifi', 'on')
        else:
            ok = nmcli('radio', 'wifi', 'off')
            if ok:
                # Parks at once (reason "off") once the radio is down.
                suspend.wait_for(lambda: suspend.nm_wifi_state()[0] == 'disabled', 5)
                suspend.park_wifi('none')
    return ok


def scan_privacy(on):
    if on:
        PRIVACY.write_text(PRIVACY_TEXT)
    else:
        PRIVACY.unlink(missing_ok=True)
    save('scan_privacy', on)
    # Device settings apply at once, to the next scan.
    return nmcli('general', 'reload', 'conf')


def known_places(on):
    save('known_places_only', on)
    if on:
        # The network the phone is on now is the first known place.
        link, ssid = suspend.wifi_link(ssid=True)
        if isinstance(link, int):
            suspend.learn_place(ssid, suspend.serving_sites())
    return True


def main():
    args = sys.argv[1:]
    if args == ['status']:
        ok = True
    elif args in (['on'], ['off']):
        ok = radio(args[0] == 'on')
    elif len(args) == 2 and args[0] == 'known-places' and args[1] in ('on', 'off'):
        ok = known_places(args[1] == 'on')
    elif len(args) == 2 and args[0] == 'scan-privacy' and args[1] in ('on', 'off'):
        ok = scan_privacy(args[1] == 'on')
    elif args == ['forget-places']:
        suspend.WIFI_PLACES.unlink(missing_ok=True)
        ok = True
    else:
        print(json.dumps({'supported': False, 'error': 'unknown request'}))
        return 2
    result = status()
    if not ok:
        result['error'] = 'NetworkManager refused'
    print(json.dumps(result))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
