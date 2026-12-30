#!/usr/bin/env python3
"""The SIM's carrier settings, after start-native-cellular.sh opens its USIM:
the mobile data profile's APN (NetworkManager's "Mobile") and the MMS
settings Messages uses (~/.config/omarchy-mobile/telephony.json of the
desktop's account), by the SIM's network (MCC+MNC) and name. A SIM moved in
from another carrier then works after a restart, with nothing typed.

Run as root, in the background (it waits for ModemManager to read the SIM).
Only a carrier it knows changes anything, and only when the settings differ;
an APN that does not come up within a minute gives way to the carrier's
next one."""
import json
import os
import pwd
import re
import subprocess
import sys
import time

PROFILE = 'Mobile'
# (test, APNs in order of preference, MMSC). Xfinity Mobile is Verizon's
# network (311480); its own APN first, Verizon's generic one if that fails.
CARRIERS = [
    ('Xfinity Mobile', lambda op, name: 'xfinity' in name or 'comcast' in name,
     ['COMCAST.RSLR.VZWENTP', 'VZWINTERNET'], 'http://mms.vtext.com/servlets/mms'),
    ('Verizon', lambda op, name: op.startswith('311480') or op in ('310004', '310012', '311270'),
     ['VZWINTERNET'], 'http://mms.vtext.com/servlets/mms'),
    ('Tello', lambda op, name: 'tello' in name,
     ['wholesale'], 'http://wholesale.mmsmvno.com/mms/wapenc'),
]


def log(text):
    print(f'{time.strftime("%H:%M:%S")} cellular-carrier: {text}', flush=True)


def run(*args, timeout=30):
    return subprocess.run(args, capture_output=True, text=True, timeout=timeout)


def sim():
    """The SIM's network code and name, once ModemManager has read it."""
    for _ in range(60):
        out = run('mmcli', '-i', 'any').stdout
        op = re.search(r'operator id:\s*(\d+)', out)
        name = re.search(r'operator name:\s*(.+)', out)
        if op:
            return op.group(1), (name.group(1).strip() if name else '')
        time.sleep(3)
    return None, ''


def session_home():
    user = 'root'
    try:
        with open('/etc/omarchy-mobile/session') as f:
            m = re.search(r'^user=([a-z_][a-z0-9_-]*)$', f.read(), re.M)
            user = m.group(1) if m else user
    except OSError:
        pass
    try:
        p = pwd.getpwnam(user)
    except KeyError:
        p = pwd.getpwnam('root')
    return p.pw_dir, p.pw_uid, p.pw_gid


def set_mms(mmsc):
    home, uid, gid = session_home()
    path = os.path.join(home, '.config/omarchy-mobile/telephony.json')
    try:
        with open(path) as f:
            data = json.load(f)
    except (OSError, ValueError):
        data = {}
    mms = data.setdefault('mms', {})
    if mms.get('mmsc') == mmsc and mms.get('proxy', '') == '':
        return False
    mms.update(mmsc=mmsc, proxy='')
    mms.setdefault('interface', 'qmapmux0.0')
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + '.new'
    with open(tmp, 'w') as f:
        json.dump(data, f)
        f.write('\n')
    os.chown(tmp, uid, gid)
    os.chmod(tmp, 0o644)
    os.replace(tmp, path)
    return True


def apn():
    return run('nmcli', '-g', 'gsm.apn', 'con', 'show', PROFILE).stdout.strip()


def data_up():
    out = run('nmcli', '-g', 'GENERAL.STATE', 'con', 'show', PROFILE).stdout
    return 'activated' in out


def try_apn(name):
    run('nmcli', 'con', 'modify', PROFILE, 'gsm.apn', name)
    run('nmcli', 'con', 'down', PROFILE)
    run('nmcli', 'con', 'up', PROFILE, timeout=90)
    for _ in range(20):
        if data_up():
            return True
        time.sleep(3)
    return False


def main():
    op, name = sim()
    if not op:
        log('no SIM network read; settings left as they are')
        return 0
    lowered = name.lower()
    for carrier, test, apns, mmsc in CARRIERS:
        if test(op, lowered):
            break
    else:
        log(f'SIM network {op} ({name or "no name"}) is not one this knows; settings left as they are')
        return 0
    log(f'SIM: {carrier} ({op})')
    if set_mms(mmsc):
        log(f'MMS settings now {carrier}\'s')
    if run('nmcli', '-g', 'connection.id', 'con', 'show', PROFILE).returncode != 0:
        log(f'no "{PROFILE}" data profile')
        return 0
    current = apn()
    if current in apns and (current == apns[0] or data_up()):
        return 0
    for candidate in apns:
        log(f'mobile data on APN {candidate}')
        if try_apn(candidate):
            log('mobile data up')
            return 0
    log(f'mobile data did not come up on {", ".join(apns)}; kept {apns[0]}')
    run('nmcli', 'con', 'modify', PROFILE, 'gsm.apn', apns[0])
    return 0


if __name__ == '__main__':
    sys.exit(main())
