#!/usr/bin/env python3
"""Settings adapter for the native NCI controller managed by neard."""
import json
from pathlib import Path
import subprocess
import sys

SERVICE = 'org.neard'
INTERFACE = 'org.neard.Adapter'


def bus(*args):
    result = subprocess.run(['busctl', '--system', '--timeout=10', '--json=short', *args],
                            capture_output=True, text=True, timeout=12)
    if result.returncode:
        raise RuntimeError(result.stderr.strip() or 'NFC service request failed')
    return json.loads(result.stdout) if result.stdout.strip() else None


def adapter():
    # The board has one NFC controller. Avoid accidentally operating a USB reader.
    for device in sorted(Path('/sys/class/nfc').glob('nfc*')):
        if '/a80000.i2c/' in str(device.resolve()) and device.name[3:].isdigit():
            return '/org/neard/' + device.name
    raise RuntimeError('The built-in NFC controller is unavailable')


def property_value(path, name):
    return bus('get-property', SERVICE, path, INTERFACE, name)['data']


def status(path):
    return {'supported': True, 'on': property_value(path, 'Powered'),
            'polling': property_value(path, 'Polling')}


def switch(path, on):
    was_on = property_value(path, 'Powered')
    if on:
        if not was_on:
            bus('set-property', SERVICE, path, INTERFACE, 'Powered', 'b', 'true')
        try:
            if not property_value(path, 'Polling'):
                bus('call', SERVICE, path, INTERFACE, 'StartPollLoop', 's', 'Initiator')
        except Exception:
            if not was_on:
                bus('set-property', SERVICE, path, INTERFACE, 'Powered', 'b', 'false')
            raise
    else:
        # The NFC core refuses power-down while this daemon owns a poll loop.
        if property_value(path, 'Polling'):
            bus('call', SERVICE, path, INTERFACE, 'StopPollLoop')
        if was_on:
            bus('set-property', SERVICE, path, INTERFACE, 'Powered', 'b', 'false')
    return status(path)


def main():
    action = sys.argv[1:]
    if action not in (['status'], ['on'], ['off']):
        raise ValueError('Usage: nfc status|on|off')
    # Retain the power-only switch when booting the previous recovery image.
    legacy = Path('/sys/module/oneplus13_nfc/parameters/nfc_ven')
    if legacy.is_file() and not any(Path('/sys/class/nfc').glob('nfc*')):
        if action != ['status']:
            legacy.write_text('1\n' if action == ['on'] else '0\n')
        return {'supported': True, 'on': legacy.read_text().strip() == '1',
                'polling': False, 'transport': 'power-only'}
    path = adapter()
    return status(path) if action == ['status'] else switch(path, action == ['on'])


if __name__ == '__main__':
    try:
        print(json.dumps(main()))
    except Exception as error:
        print(json.dumps({'supported': False, 'on': False, 'error': str(error)}))
        sys.exit(1)
