#!/usr/bin/env python3
"""NFC on or off. A configured device adapter manages the native NFC stack.
Boards with only power control use their nfc_ven line. The choice is kept in
$XDG_STATE_HOME/omarchy-mobile/nfc.json and applied at boot; with none, NFC
stays off.

  status     JSON: supported, on, saved
  on | off   switch now and remember the choice
"""
import json
import os
from pathlib import Path
import subprocess
import sys

# The device's NFC enable line: the Pixel's pixel_gpio, the OnePlus 13's
# oneplus13_nfc (both nfc_ven, 1 on, 0 hard power-down).
PARAMS = (Path('/sys/module/pixel_gpio/parameters/nfc_ven'),
          Path('/sys/module/oneplus13_nfc/parameters/nfc_ven'))
PARAM = next((p for p in PARAMS if p.exists()), PARAMS[0])
ADAPTER = (Path(os.environ.get('XDG_CONFIG_HOME', Path.home() / '.config'))
           / 'omarchy-mobile/nfc')


def adapter_request(action):
    try:
        response = subprocess.run([str(ADAPTER), action], capture_output=True,
                                  text=True, timeout=35)
        result = json.loads(response.stdout)
        if not isinstance(result, dict) or any(type(result.get(key)) is not bool
                                              for key in ('supported', 'on')):
            raise ValueError('Invalid NFC adapter response')
        if response.returncode and 'error' not in result:
            result['error'] = 'NFC adapter request failed'
        return dict(result, saved=saved())
    except (OSError, ValueError, subprocess.TimeoutExpired) as error:
        return {'supported': False, 'on': False, 'saved': saved(), 'error': str(error)}


def state_path():
    base = os.environ.get('XDG_STATE_HOME')
    return (Path(base) if base else Path.home() / '.local/state') / 'omarchy-mobile/nfc.json'


def saved():
    try:
        return json.loads(state_path().read_text()).get('on') is True
    except (OSError, ValueError, AttributeError):
        return False


def status(param=PARAM):
    if param == PARAM and ADAPTER.is_file():
        return adapter_request('status')
    # The line cannot be read while its power domain is down, nor without
    # the provider: then NFC is not switchable here.
    try:
        on = param.read_text().strip() == '1'
    except OSError:
        return {'supported': False, 'on': False, 'saved': saved()}
    return {'supported': True, 'on': on, 'saved': saved()}


def switch(on, param=PARAM):
    path = state_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps({'on': on}) + '\n')
    if param == PARAM and ADAPTER.is_file():
        return adapter_request('on' if on else 'off')
    try:
        param.write_text('1\n' if on else '0\n')
    except OSError as error:
        return dict(status(param), error=str(error))
    return status(param)


def main(args):
    if args in ([], ['status']):
        print(json.dumps(status()))
        return 0
    if args in (['on'], ['off']):
        result = switch(args[0] == 'on')
        print(json.dumps(result))
        return 1 if 'error' in result else 0
    print(__doc__.strip(), file=sys.stderr)
    return 2


if __name__ == '__main__':
    raise SystemExit(main(sys.argv[1:]))
