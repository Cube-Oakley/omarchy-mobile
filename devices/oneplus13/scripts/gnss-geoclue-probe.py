#!/usr/bin/env python3
"""Bounded GeoClue acceptance probe; never print or store coordinates.

Temporarily authorize desktop ID org.omarchy.GnssProbe for the invoking UID
in GeoClue before running. Remove that test authorization afterward.
"""
import argparse
import json
import math
import time

from gi.repository import Gio, GLib

SERVICE = 'org.freedesktop.GeoClue2'
MANAGER = '/org/freedesktop/GeoClue2/Manager'
CLIENT = SERVICE + '.Client'
PROPERTIES = 'org.freedesktop.DBus.Properties'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--timeout', type=int, default=60, choices=range(1, 121))
    args = parser.parse_args()
    bus = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)

    def call(path, interface, method, params=None):
        return bus.call_sync(SERVICE, path, interface, method, params, None,
                             Gio.DBusCallFlags.NONE, 10000, None).unpack()

    path, = call(MANAGER, SERVICE + '.Manager', 'GetClient')
    started = False
    try:
        for name, value in [('DesktopId', GLib.Variant('s', 'org.omarchy.GnssProbe')),
                            ('RequestedAccuracyLevel', GLib.Variant('u', 8))]:
            call(path, PROPERTIES, 'Set', GLib.Variant('(ssv)', (CLIENT, name, value)))
        call(path, CLIENT, 'Start')
        started = True
        end = time.monotonic() + args.timeout
        while time.monotonic() < end:
            location, = call(path, PROPERTIES, 'Get',
                             GLib.Variant('(ss)', (CLIENT, 'Location')))
            if location != '/':
                data, = call(location, PROPERTIES, 'GetAll',
                             GLib.Variant('(s)', (SERVICE + '.Location',)))
                lat, lon, accuracy = (data.get(k, float('nan'))
                                      for k in ('Latitude', 'Longitude', 'Accuracy'))
                valid = (all(math.isfinite(x) for x in (lat, lon, accuracy)) and
                         -90 <= lat <= 90 and -180 <= lon <= 180 and accuracy >= 0)
                print(json.dumps({'fix': valid, 'accuracy_m': accuracy if valid else None,
                                  'timestamp_present': bool(data.get('Timestamp'))}))
                return 0 if valid else 1
            time.sleep(.5)
        print(json.dumps({'fix': False, 'error': 'Timed out waiting for a GNSS fix'}))
        return 1
    finally:
        try:
            if started:
                call(path, CLIENT, 'Stop')
        finally:
            call(MANAGER, SERVICE + '.Manager', 'DeleteClient', GLib.Variant('(o)', (path,)))


if __name__ == '__main__':
    raise SystemExit(main())
