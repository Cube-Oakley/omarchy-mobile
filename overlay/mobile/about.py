#!/usr/bin/env python3
"""Portable device identity for Settings → About.

The page also shows the phone's IMEIs and serial number: from
$XDG_CONFIG_HOME/omarchy-mobile/identity.json ({"imei": [...], "serial": ...},
written on the phone from its box label, never kept in this repository) or
the modem's own IMEI when it reports one. The copyable report leaves them
out, with serials and USB addresses.
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys

STATE = Path(os.environ.get('XDG_STATE_HOME', str(Path.home() / '.local/state'))) / 'omarchy-mobile'
IDENTITY = (Path(os.environ.get('XDG_CONFIG_HOME') or Path.home() / '.config')
            / 'omarchy-mobile/identity.json')


def os_name(text):
    pretty = None
    name = None
    for line in text.splitlines():
        if line.startswith('PRETTY_NAME='):
            pretty = line.split('=', 1)[1].strip().strip('"')
        elif line.startswith('NAME='):
            name = line.split('=', 1)[1].strip().strip('"')
    return pretty or name or 'Linux'


def slot_from_cmdline(text):
    match = re.search(r'(?:androidboot\.)?slot(?:_suffix)?[=_](_?[ab])\b', text)
    if not match:
        return ''
    return match.group(1).lstrip('_')


def latest_backup(root):
    backups = root / 'backups'
    if not backups.is_dir():
        return '', 0
    names = sorted(path.name for path in backups.iterdir()
                   if path.is_dir() and re.fullmatch(r'\d{8}-\d{6}', path.name))
    if not names:
        return '', 0
    return str((backups / names[-1]).resolve()), len(names)


def imei_valid(text):
    """15 digits with the Luhn check digit."""
    if not isinstance(text, str) or not re.fullmatch(r'\d{15}', text):
        return False
    total = 0
    for index, digit in enumerate(int(c) for c in reversed(text)):
        if index % 2:
            digit = digit * 2 - 9 if digit > 4 else digit * 2
        total += digit
    return total % 10 == 0


def modem_imei():
    try:
        out = subprocess.run(['mmcli', '-m', 'any', '-J'], capture_output=True, text=True, timeout=3).stdout
        value = json.loads(out)['modem']['generic']['equipment-identifier']
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError):
        return ''
    return value if imei_valid(value) else ''


def identity(path=IDENTITY, modem=modem_imei):
    try:
        data = json.loads(path.read_text())
    except (OSError, ValueError):
        data = {}
    if not isinstance(data, dict):
        data = {}
    imeis = [value for value in data.get('imei', []) if imei_valid(value)][:2] if isinstance(data.get('imei'), list) else []
    if not imeis:
        imeis = [value for value in [modem()] if value]
    serial = data.get('serial')
    serial = serial if isinstance(serial, str) and re.fullmatch(r'[A-Za-z0-9-]{4,32}', serial) else ''
    return {'imei': imeis, 'serial': serial}


def snapshot(proc=Path('/proc'), etc=Path('/etc'), state=STATE, uname=None):
    kernel = uname or os.uname().release
    try:
        hostname = (proc / 'sys/kernel/hostname').read_text().strip()
    except OSError:
        hostname = os.uname().nodename
    try:
        slot = slot_from_cmdline((proc / 'cmdline').read_text().replace('\0', ' '))
    except OSError:
        slot = ''
    try:
        distro = os_name((etc / 'os-release').read_text())
    except OSError:
        distro = 'Linux'
    model = ''
    try:
        model = (Path('/sys/firmware/devicetree/base/model')).read_text().strip('\0').strip()
    except OSError:
        pass
    backup, count = latest_backup(state)
    return {
        'available': True,
        'hostname': hostname,
        'os': distro,
        'kernel': kernel,
        'slot': slot,
        'model': model,
        'backup': backup,
        'backups': count,
    }


def report(data):
    lines = [
        f"Host: {data.get('hostname') or '—'}",
        f"OS: {data.get('os') or '—'}",
        f"Kernel: {data.get('kernel') or '—'}",
        f"Slot: {data.get('slot') or '—'}",
        f"Model: {data.get('model') or '—'}",
        f"Latest backup: {data.get('backup') or '—'}",
    ]
    return '\n'.join(lines)


def main(argv=None, proc=Path('/proc'), etc=Path('/etc'), state=STATE, uname=None):
    argv = sys.argv[1:] if argv is None else argv
    data = snapshot(proc=proc, etc=etc, state=state, uname=uname)
    if argv[:1] == ['report']:
        return {'available': True, 'text': report(data)}
    return dict(data, **identity())


if __name__ == '__main__':
    print(json.dumps(main()))
