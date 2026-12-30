#!/usr/bin/env python3
"""Portable NetworkManager status and explicit user-requested Wi-Fi actions.

A device adapter (~/.config/omarchy-mobile/wifi) may own the radio switch
("on" and "off": the OnePlus 13 powers its parked chip up first) and add
switches of its own: "device" prints its status, "device-set" sends one of
its requests ({"args": [...]}, checked by the adapter).
"""
import ipaddress
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

DEVICE = Path(os.environ.get('XDG_CONFIG_HOME') or Path.home() / '.config') / 'omarchy-mobile/wifi'
# In the car, mobile data (the owner, October 23): home Wi-Fi fading as the
# car drives off kept the phone on a link that passed nothing for up to a
# minute before NetworkManager let go, and music streamed from home over the
# VPN stalled; joining it again at the kerb stalled a song change. While a car
# kit is connected Wi-Fi is off, and once it disconnects it comes back, only
# if this turned it off. The note (the car's BlueZ path) is kept in the state
# folder, as NetworkManager keeps the radio off across a restart.
CAR = Path(os.environ.get('XDG_STATE_HOME') or Path.home() / '.local/state') / 'omarchy-mobile/car-wifi'


def nmcli(*args, password=None, wait=3):
    return subprocess.run(['nmcli', '--wait', str(wait), '-t', *args],
                          input=None if password is None else password + '\n',
                          check=True, capture_output=True, text=True, timeout=wait + 5,
                          env=dict(os.environ, LC_ALL='C')).stdout


def split_fields(line):
    fields, word, escaped = [], '', False
    for ch in line:
        if escaped:
            word += ch
            escaped = False
        elif ch == '\\': escaped = True
        elif ch == ':': fields.append(word); word = ''
        else: word += ch
    fields.append(word)
    return fields


def interfaces():
    found = [r[0] for r in (split_fields(l) for l in nmcli('-f', 'DEVICE,TYPE', 'device').splitlines())
             if len(r) == 2 and r[1] == 'wifi']
    # The hotspot's own interface (omarchy-mobile-hotspot; on the Pixel a
    # virtual one, ap0) is not a Wi-Fi connection to show, scan or join.
    hotspot = hotspot_interface()
    others = [name for name in found if name != hotspot]
    return others or found


def hotspot_interface():
    try:
        return nmcli('-g', 'connection.interface-name', 'connection', 'show', 'omarchy-hotspot').strip()
    except (OSError, ValueError, subprocess.SubprocessError):
        return ''


def detail(interface):
    text = nmcli('-f', 'GENERAL,IP4,IP6', 'device', 'show', interface)
    result = {}
    for line in text.splitlines():
        row = split_fields(line)
        if len(row) >= 2: result[row[0]] = ':'.join(row[1:])
    return result


def networks(interface):
    rows = []
    for line in nmcli('-f', 'IN-USE,BSSID,SSID,SIGNAL,SECURITY', 'device', 'wifi', 'list',
                      'ifname', interface, '--rescan', 'no').splitlines():
        r = split_fields(line)
        if len(r) != 5 or not r[2]: continue
        rows.append(dict(active=r[0] == '*', bssid=r[1], ssid=r[2],
                         signal=int(r[3]), security=r[4]))
    # Multiple APs for one SSID remain NetworkManager's choice after connection.
    unique = {}
    for row in sorted(rows, key=lambda r: (r['active'], r['signal']), reverse=True):
        unique.setdefault((row['ssid'], row['security']), row)
    return list(unique.values())


def radio_enabled(text=None):
    value = (nmcli('radio', 'wifi') if text is None else text).strip().split(':')[-1].strip().lower()
    if value not in ('enabled', 'disabled'):
        raise ValueError('Wi-Fi radio state unavailable')
    return value == 'enabled'


def empty_status(radio):
    return dict(available=True, radio=radio, interface='', connected=False, connection='', uuid='',
                ssid='', signal=None, ipv4=[], ipv6=[], gateway='', dns=[], dns_static=[],
                dns_auto=True, ipv4_method='', ipv4_static={})


def parse_dns(servers):
    if servers is None:
        return []
    if isinstance(servers, str):
        servers = servers.replace(',', ' ').split()
    if not isinstance(servers, list):
        raise ValueError('DNS servers must be a list')
    cleaned = []
    for value in servers:
        if not isinstance(value, str):
            raise ValueError('DNS server is not an address')
        text = value.strip()
        if not text:
            continue
        try:
            ipaddress.ip_address(text)
        except ValueError as error:
            raise ValueError('DNS server is not an address') from error
        cleaned.append(text)
        if len(cleaned) > 4:
            raise ValueError('At most four DNS servers')
    return cleaned


def static_ipv4(address, gateway):
    """A fixed address (a.b.c.d or a.b.c.d/prefix, /24 if none) and its gateway."""
    if not isinstance(address, str) or not isinstance(gateway, str):
        raise ValueError('Enter an address and a gateway')
    text = address.strip()
    try:
        interface = ipaddress.ip_interface(text if '/' in text else text + '/24')
        router = ipaddress.ip_address(gateway.strip())
    except ValueError as error:
        raise ValueError('That is not an IPv4 address') from error
    if interface.version != 4 or router.version != 4:
        raise ValueError('Static addresses are IPv4 here')
    network = interface.network
    if not 8 <= network.prefixlen <= 30:
        raise ValueError('The prefix must be between /8 and /30')
    if interface.ip in (network.network_address, network.broadcast_address):
        raise ValueError('That address is reserved in its network')
    if router not in network or router == interface.ip:
        raise ValueError('The gateway must be another address in the same network')
    return str(interface), str(router)


def connection_profile(name):
    if not name:
        return {}
    text = nmcli('-f', 'connection.uuid,ipv4.method,ipv4.addresses,ipv4.gateway,ipv4.dns,'
                 'ipv4.ignore-auto-dns,ipv6.method', 'connection', 'show', name)
    result = {}
    for line in text.splitlines():
        row = split_fields(line)
        if len(row) >= 2:
            result[row[0]] = ':'.join(row[1:])
    dns = [part for part in result.get('ipv4.dns', '').replace(',', ' ').split() if part]
    ignore = result.get('ipv4.ignore-auto-dns', '').lower() in ('yes', 'true', '1')
    addresses = [part for part in result.get('ipv4.addresses', '').replace(',', ' ').split() if part]
    return {
        'uuid': result.get('connection.uuid', ''),
        'ipv4_method': result.get('ipv4.method', ''),
        'ipv4_static': {'address': addresses[0] if addresses else '',
                        'gateway': result.get('ipv4.gateway', '').strip(), 'dns': dns},
        'dns_static': dns,
        'dns_auto': not ignore,
    }


def wifi_uuids():
    rows = []
    for line in nmcli('-f', 'UUID,TYPE,NAME', 'connection', 'show').splitlines():
        row = split_fields(line)
        if len(row) >= 2 and row[1] == '802-11-wireless':
            rows.append(row[0])
    return rows


def status():
    try:
        radio = radio_enabled()
    except (OSError, ValueError, subprocess.SubprocessError):
        radio = True
    devices = interfaces()
    if not devices:
        status = empty_status(radio)
        if not radio:
            return status
        status['available'] = False
        return status
    states = [(i, detail(i)) for i in devices]
    interface, info = next(((i, d) for i, d in states if d.get('GENERAL.STATE', '').startswith('100')),
                           states[0])
    connected = info.get('GENERAL.STATE', '').startswith('100')
    active = next((r for r in networks(interface) if r['active']), {}) if connected else {}
    values = lambda prefix: [v for k,v in info.items() if k.startswith(prefix) and v]
    connection = info.get('GENERAL.CONNECTION', '')
    profile = connection_profile(connection) if connected else {}
    return dict(available=True, radio=radio, interface=interface, connected=connected,
                connection=connection, uuid=profile.get('uuid', ''),
                ssid=active.get('ssid', ''), signal=active.get('signal'),
                ipv4=values('IP4.ADDRESS'), ipv6=values('IP6.ADDRESS'),
                gateway=info.get('IP4.GATEWAY', ''), dns=values('IP4.DNS') + values('IP6.DNS'),
                dns_static=profile.get('dns_static', []), dns_auto=profile.get('dns_auto', True),
                ipv4_method=profile.get('ipv4_method', ''), ipv4_static=profile.get('ipv4_static', {}))


def device(*args):
    """The device adapter's answer: {'supported': False} without one."""
    if not os.access(DEVICE, os.X_OK):
        return {'supported': False}
    result = subprocess.run([str(DEVICE), *args], capture_output=True, text=True, timeout=45)
    try:
        answer = json.loads(result.stdout)
    except ValueError:
        answer = None
    if not isinstance(answer, dict):
        raise OSError('Wi-Fi device adapter failed')
    if result.returncode and 'error' not in answer:
        answer['error'] = 'Wi-Fi device request failed'
    return answer


def car(request):
    """{'state': 'on', 'device': PATH} as a car kit connects, 'off' as it
    disconnects, 'status' for the note."""
    state = request.get('state')
    if state == 'status':
        try:
            return {'ok': True, **json.loads(CAR.read_text())}
        except (OSError, ValueError):
            return {'ok': True, 'device': ''}
    if state == 'on':
        if CAR.exists():
            return {'ok': True, 'wifi': 'off already, for the car'}
        if not radio_enabled():
            return {'ok': True, 'wifi': 'off already'}
        # Sharing mobile data with the car's passengers: the hotspot is Wi-Fi.
        if 'omarchy-hotspot' in nmcli('-f', 'NAME', 'connection', 'show', '--active').split('\n'):
            return {'ok': True, 'wifi': 'hotspot on, left alone'}
        CAR.parent.mkdir(parents=True, exist_ok=True)
        CAR.write_text(json.dumps({'device': str(request.get('device', ''))[:200], 'since': time.time()}))
        return {**action('radio', {'enabled': False}), 'wifi': 'off for the car'}
    if state == 'off':
        if not CAR.exists():
            return {'ok': True, 'wifi': 'not turned off for a car'}
        CAR.unlink()
        return {**action('radio', {'enabled': True}), 'wifi': 'back on'}
    raise ValueError('Car request invalid')


def action(name, request):
    if name == 'car':
        return car(request)
    if name == 'radio':
        if request.get('enabled') not in (True, False):
            raise ValueError('Wi-Fi radio request invalid')
        if os.access(DEVICE, os.X_OK):
            answer = device('on' if request['enabled'] else 'off')
            return {'ok': 'error' not in answer, **({'error': answer['error']} if 'error' in answer else {})}
        nmcli('radio', 'wifi', 'on' if request['enabled'] else 'off', wait=10)
        return {'ok': True}
    if name == 'device':
        return device('status')
    if name == 'device-set':
        args = request.get('args')
        if not isinstance(args, list) or not 1 <= len(args) <= 2 or not all(
                isinstance(a, str) and re.fullmatch(r'[a-z-]{1,20}', a) for a in args):
            raise ValueError('Wi-Fi device request invalid')
        return device(*args)
    if name in ('dns', 'forget', 'ipv4'):
        uuid = request.get('uuid', '')
        if uuid not in wifi_uuids():
            raise ValueError('Wi-Fi connection unavailable')
        if name == 'ipv4':
            # Automatic is DHCP; Static fixes the address, gateway and DNS.
            if request.get('auto') is True:
                nmcli('connection', 'modify', uuid, 'ipv4.method', 'auto', 'ipv4.addresses', '',
                      'ipv4.gateway', '', wait=10)
            elif request.get('auto') is False:
                address, gateway = static_ipv4(request.get('address'), request.get('gateway'))
                servers = parse_dns(request.get('dns'))
                if not servers:
                    raise ValueError('Enter at least one DNS server')
                nmcli('connection', 'modify', uuid, 'ipv4.method', 'manual', 'ipv4.addresses', address,
                      'ipv4.gateway', gateway, 'ipv4.dns', ' '.join(servers),
                      'ipv4.ignore-auto-dns', 'yes', wait=10)
            else:
                raise ValueError('IP settings request invalid')
            nmcli('connection', 'up', uuid, wait=30)
            return {'ok': True}
        if name == 'forget':
            nmcli('connection', 'delete', uuid, wait=10)
            return {'ok': True}
        auto = request.get('auto')
        if auto is True:
            nmcli('connection', 'modify', uuid, 'ipv4.dns', '', 'ipv4.ignore-auto-dns', 'no', wait=10)
        elif auto is False:
            servers = parse_dns(request.get('servers'))
            if not servers:
                raise ValueError('Enter at least one DNS server')
            nmcli('connection', 'modify', uuid, 'ipv4.dns', ' '.join(servers),
                  'ipv4.ignore-auto-dns', 'yes', wait=10)
        else:
            raise ValueError('DNS request invalid')
        nmcli('connection', 'up', uuid, wait=20)
        return {'ok': True}
    interface = request.get('interface', '')
    if interface not in interfaces(): raise ValueError('Wi-Fi interface unavailable')
    if name in ('scan', 'list'):
        if name == 'scan': nmcli('device', 'wifi', 'rescan', 'ifname', interface, wait=10)
        return dict(ok=True, networks=networks(interface))
    if name == 'disconnect':
        nmcli('device', 'disconnect', interface, wait=10)
        return {'ok': True}
    if name == 'connect':
        bssid = request.get('bssid', '')
        if not re.fullmatch(r'(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}', bssid):
            raise ValueError('Choose a nearby network again')
        password = request.get('password', '')
        if not isinstance(password, str) or any(c in password for c in '\r\n\0'):
            raise ValueError('Password must be a single line')
        # --ask reads stdin: credentials never appear in argv, shell text or logs.
        nmcli('--ask', 'device', 'wifi', 'connect', bssid, 'ifname', interface,
              password=password, wait=35)
        return {'ok': True}
    raise ValueError('Unknown network action')


if __name__ == '__main__':
    try:
        result = (status() if len(sys.argv) == 1 else
                  action(sys.argv[1], {} if sys.argv[1] == 'device' else json.load(sys.stdin)))
    except ValueError as error:
        # Our own checks explain themselves; a failed connect stays generic.
        result = {'available': False} if len(sys.argv) == 1 else {'ok': False, 'error': (
            str(error) if sys.argv[1] in ('ipv4', 'dns', 'radio', 'device-set', 'car') else
            'Network request failed. Check the password or try scanning again.')}
    except (OSError, subprocess.SubprocessError):
        result = {'available': False} if len(sys.argv) == 1 else {
            'ok': False, 'error': 'Wi-Fi did not answer' if sys.argv[1] in ('radio', 'device', 'device-set') else
            'Network request failed. Check the password or try scanning again.'}
        if len(sys.argv) > 1 and sys.argv[1] == 'device':
            result['supported'] = False
    print(json.dumps(result))
