#!/usr/bin/env python3
"""VPN connections: NetworkManager's (OpenVPN, WireGuard and others), on and
off, added from a file, and one kept on whenever the phone is away from home.

  status                 {vpns: [{name, kind, state, saved, login, username,
                         address, always, home}], wifi}
  on NAME | off NAME
  login NAME             keep the username and password read from stdin, one
                         line each (an empty password keeps the kept one)
  password NAME          keep the password read from stdin
  forget NAME            drop the kept password
  always NAME on|off     on by itself whenever the phone is off its home Wi-Fi
                         (one VPN at a time; off on home Wi-Fi)
  home NAME add [SSID]   a Wi-Fi network it stays off on (the current one
  home NAME remove SSID  without an SSID)
  profiles               {profiles: [{path, name, folder, kind}]}: OpenVPN
                         profiles and WireGuard files in Downloads, Documents
                         and the home folder
  import PATH            add a VPN from one of those
  discard PATH           delete such a file once its VPN is added
  remove NAME            delete the VPN, and the keys its import kept here
  auto [REASON]          bring the always-on VPN up or down as its home
                         networks say: NetworkManager's dispatcher runs a
                         root copy of this file at network changes
                         (vpn-dispatcher.sh)
  tunnel up [NAME] | tunnel down | tunnel status
                         an OpenVPN run by the phone itself (root: through
                         the device's vpn-tunnel adapter otherwise): NAME, or
                         the always-on one; the sleep policy keeps the
                         always-on one up while the phone is in use
  tunnel route-up        (openvpn's route-up hook)

OpenVPNs run as the phone's own openvpn, not NetworkManager's: its plugin
cannot pass every option a server needs (a server certificate without a
common name needs --x509-username-field, which OpenVPN 2.7 insists on), and
it takes a VPN down whenever the network under it goes, where openvpn over
UDP carries on from the new network (the server knows it by its peer-id) and
connections through it never break. The profile, keys and password stay
NetworkManager's. Its routes go in below a Wi-Fi's own (metric 1000), so a
home network stays direct at home; the web apps' hosts behind it go through
it always (metric 50), so leaving home under a stream is seamless. The
sleep policy (sleep.py) brings it down before sleeping (the server's
keepalives would wake the phone every few seconds) and up while the screen
is on or audio plays; a car's connection brings it up before music resumes
(CarResume.qml).

A VPN comes from importing its file through NetworkManager (nmcli connection
import), which keeps its keys in the importing account's home (root's for one
imported as root), readable by that account only, and the connection in
/etc/NetworkManager, readable by root only. The password is kept the same way
(password-flags 0), given through libnm rather than on a command line. The
always-on choice and the home networks are kept with the connection too (its
user data). Nothing about anyone's VPN belongs in this repository.
Prints one JSON object.
"""
import ipaddress
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import warnings
from pathlib import Path

# libnm's commit_changes is deprecated in name only; its replacement is async.
warnings.filterwarnings('ignore', category=DeprecationWarning)

KINDS = ('vpn', 'wireguard')
ALWAYS = 'omarchy-mobile.always-on'
HOME = 'omarchy-mobile.home-wifi'
# The folders profiles is looked for in, under the home folder.
PROFILE_FOLDERS = ('Downloads', 'Documents', '')
# The keys an OpenVPN import copies out of its profile.
KEY_FILES = ('ca', 'cert', 'key', 'tls-auth', 'tls-crypt', 'tls-crypt-v2')


def client():
    import gi
    gi.require_version('NM', '1.0')
    from gi.repository import NM
    return NM, NM.Client.new(None)


def vpn_connections(nm):
    return [c for c in nm.get_connections() if c.get_connection_type() in KINDS]


def kind_of(connection):
    if connection.get_connection_type() == 'wireguard':
        return 'wireguard'
    setting = connection.get_setting_vpn()
    service = setting.get_service_type() if setting else ''
    return service.rsplit('.', 1)[-1] or 'vpn'


def needs_login(setting):
    """An OpenVPN that signs in with a username and password (with
    certificates or without)."""
    return setting is not None and setting.get_data_item('connection-type') in ('password', 'password-tls')


def secrets_of(connection, name):
    try:
        secrets = connection.get_secrets(name, None)
    except Exception:
        return {}
    return secrets.unpack().get(name, {}) if secrets is not None else {}


def kept_password(connection):
    setting = connection.get_setting_vpn()
    if setting is None or setting.get_data_item('password-flags') not in (None, '0'):
        return False
    return bool(secrets_of(connection, 'vpn').get('secrets', {}).get('password'))


def saved(NM, connection):
    """Whether the connection can start without asking: WireGuard keeps its
    key; a VPN that signs in needs its username and password kept."""
    setting = connection.get_setting_vpn()
    if not needs_login(setting):
        return True
    return bool(setting.get_data_item('username')) and kept_password(connection)


def user_data(connection, key):
    setting = connection.get_setting_by_name('user')
    return setting.get_data(key) if setting is not None else None


def homes(connection):
    try:
        found = json.loads(user_data(connection, HOME) or '[]')
    except ValueError:
        return []
    return [ssid for ssid in found if isinstance(ssid, str)] if isinstance(found, list) else []


def commit(NM, connection, change):
    """Change the connection and save it with its kept secrets: an update
    that carries some secrets replaces them all."""
    name = 'wireguard' if connection.get_connection_type() == 'wireguard' else 'vpn'
    try:
        secrets = connection.get_secrets(name, None)
    except Exception:
        secrets = None
    if secrets is not None:
        connection.update_secrets(name, secrets)
    change()
    connection.commit_changes(True, None)


def set_user_data(NM, connection, key, value):
    setting = connection.get_setting_by_name('user')
    if setting is None:
        setting = NM.SettingUser.new()
        connection.add_setting(setting)
    setting.set_data(key, value)


def state_of(NM, active):
    if active is None:
        return 'off'
    if isinstance(active, NM.VpnConnection):
        state = active.get_vpn_state()
        if state == NM.VpnConnectionState.ACTIVATED:
            return 'on'
        if state in (NM.VpnConnectionState.FAILED, NM.VpnConnectionState.DISCONNECTED):
            return 'off'
        return 'connecting'
    state = active.get_state()
    if state == NM.ActiveConnectionState.ACTIVATED:
        return 'on'
    if state in (NM.ActiveConnectionState.ACTIVATING,):
        return 'connecting'
    return 'off'


def address(active):
    if active is None:
        return ''
    config = active.get_ip4_config()
    addresses = config.get_addresses() if config else []
    return addresses[0].get_address() if addresses else ''


def wifi_ssid(NM, active):
    """The network an active Wi-Fi connection joined ('' for anything else,
    the phone's own hotspot included)."""
    if active is None or active.get_connection_type() != '802-11-wireless':
        return ''
    connection = active.get_connection()
    setting = connection.get_setting_wireless() if connection else None
    if setting is None or setting.get_mode() == 'ap' or setting.get_ssid() is None:
        return ''
    return NM.utils_ssid_to_utf8(setting.get_ssid().get_data())


def current_wifi(NM, nm):
    for active in nm.get_active_connections():
        if active.get_state() == NM.ActiveConnectionState.ACTIVATED and wifi_ssid(NM, active):
            return wifi_ssid(NM, active)
    return ''


def status():
    NM, nm = client()
    active = {a.get_uuid(): a for a in nm.get_active_connections()}
    vpns = []
    own = tunnel_state()
    for connection in vpn_connections(nm):
        running = active.get(connection.get_uuid())
        setting = connection.get_setting_vpn()
        state, where = state_of(NM, running), address(running)
        if kind_of(connection) == 'openvpn':
            mine = own.get('name') == connection.get_id()
            state = {'on': 'on', 'connecting': 'connecting'}.get(own.get('state'), 'off') if mine else 'off'
            where = own.get('address', '') if mine and state == 'on' else ''
        vpns.append({'name': connection.get_id(), 'kind': kind_of(connection), 'state': state,
                     'saved': saved(NM, connection), 'login': needs_login(setting),
                     'username': (setting.get_data_item('username') or '') if setting else '',
                     'address': where, 'always': user_data(connection, ALWAYS) == 'yes',
                     'home': homes(connection)})
    vpns.sort(key=lambda v: v['name'].casefold())
    return {'ok': True, 'vpns': vpns, 'wifi': current_wifi(NM, nm)}


def find(nm, name):
    for connection in vpn_connections(nm):
        if connection.get_id() == name:
            return connection
    raise ValueError('There is no VPN of that name')


def nmcli(*args, wait=45):
    result = subprocess.run(['nmcli', '--wait', str(wait), *args], capture_output=True, text=True, timeout=wait + 15)
    if result.returncode != 0:
        lines = (result.stderr or result.stdout).strip().splitlines()
        raise RuntimeError(lines[-1].removeprefix('Error: ') if lines else 'NetworkManager refused')


def turn(name, on):
    NM, nm = client()
    connection = find(nm, name)
    if kind_of(connection) == 'openvpn':
        result = tunnel(['up', name] if on else ['down'])
        if on and not result.get('ok'):
            raise RuntimeError(result.get('error') or 'The VPN did not connect')
        return status()
    if on:
        if not saved(NM, connection):
            raise ValueError('Enter the VPN username and password first')
        nmcli('connection', 'up', 'uuid', connection.get_uuid())
    else:
        nmcli('connection', 'down', 'uuid', connection.get_uuid(), wait=15)
    return status()


def keep_login(name, username, password):
    NM, nm = client()
    connection = find(nm, name)
    setting = connection.get_setting_vpn()
    if not needs_login(setting):
        raise ValueError('This VPN takes no username and password')
    if not username:
        raise ValueError('The username is empty')
    if not password and not kept_password(connection):
        raise ValueError('The password is empty')

    def change():
        setting.add_data_item('username', username)
        if password:
            setting.add_secret('password', password)
            setting.add_data_item('password-flags', '0')
    commit(NM, connection, change)
    return status()


def keep_password(name, password):
    NM, nm = client()
    connection = find(nm, name)
    setting = connection.get_setting_vpn()
    if setting is None:
        raise ValueError('This VPN takes no password')

    def change():
        if password:
            setting.add_secret('password', password)
            setting.add_data_item('password-flags', '0')
        else:
            setting.remove_secret('password')
            setting.add_data_item('password-flags', '2')
    commit(NM, connection, change)
    return status()


def apply(NM, nm, chosen=None):
    """Bring the always-on VPN up away from home and down on a home Wi-Fi.
    One already up stays up, unless it runs over a network the phone has
    since left for another (mobile data on joining a Wi-Fi), when it
    reconnects over the new one. Says what it did."""
    if chosen is None:
        chosen = next(((c, homes(c)) for c in vpn_connections(nm) if user_data(c, ALWAYS) == 'yes'), None)
        if chosen is None:
            return 'no always-on VPN'
    connection, home = chosen
    if kind_of(connection) == 'openvpn':
        # The phone's own tunnel, which the sleep policy keeps up while the
        # phone is in use, wherever it is: the network changing is not a
        # reason to touch it.
        return 'kept up while the phone is in use'
    primary = nm.get_primary_connection()
    if primary is None or primary.get_connection_type() in KINDS:
        return 'offline'
    running = next((a for a in nm.get_active_connections() if a.get_uuid() == connection.get_uuid()), None)
    state = state_of(NM, running)
    # On a home Wi-Fi is home, whichever connection is primary just then:
    # waking from sleep, Wi-Fi comes up while mobile data still is.
    joined = [wifi_ssid(NM, primary)] + [wifi_ssid(NM, a) for a in nm.get_active_connections()
                                         if a.get_state() == NM.ActiveConnectionState.ACTIVATED]
    if any(ssid and ssid in home for ssid in joined):
        if state == 'off':
            return 'off at home'
        nmcli('connection', 'down', 'uuid', connection.get_uuid(), wait=15)
        return 'turned off at home'
    if state == 'connecting':
        return 'connecting'
    if state == 'on':
        over = [d.get_iface() for d in running.get_devices()]
        base = [d.get_iface() for d in primary.get_devices()]
        if not over or not base or over[0] == base[0]:
            return 'on'
        nmcli('connection', 'down', 'uuid', connection.get_uuid(), wait=15)
    if not saved(NM, connection):
        return 'needs its username and password'
    nmcli('connection', 'up', 'uuid', connection.get_uuid())
    return 'turned on' if state == 'off' else 'reconnected over ' + (primary.get_id() or 'the new network')


def attempt(NM, nm, chosen=None):
    """apply, a failure to connect told rather than raised: the choice that
    led to it is kept either way."""
    try:
        return apply(NM, nm, chosen)
    except Exception as error:      # libnm's GLib errors included
        return 'failed: ' + (str(error) or 'no answer')


def set_always(name, on):
    NM, nm = client()
    target = find(nm, name)
    for connection in vpn_connections(nm):
        want = on and connection.get_uuid() == target.get_uuid()
        if (user_data(connection, ALWAYS) == 'yes') == want:
            continue

        def change(connection=connection, want=want):
            set_user_data(NM, connection, ALWAYS, 'yes' if want else None)
            # NetworkManager retries one that drops instead of leaving it off.
            setting = connection.get_setting_vpn()
            if want and setting is not None and kind_of(connection) != 'openvpn':
                setting.set_property('persistent', True)
        commit(NM, connection, change)
    if kind_of(target) == 'openvpn':
        # Up at the sleep policy's next look while the phone is in use; off
        # at once.
        if not on and tunnel_state().get('name') == target.get_id():
            tunnel(['down'])
        if on:
            tunnel(['up'])
        return dict(status(), done='kept up while the phone is in use' if on else 'off')
    done = attempt(NM, nm, (target, homes(target))) if on else ''
    return dict(status(), done=done)


def set_home(name, action, ssid):
    NM, nm = client()
    connection = find(nm, name)
    home = homes(connection)
    if action == 'add':
        ssid = ssid or current_wifi(NM, nm)
        if not ssid:
            raise ValueError('The phone is on no Wi-Fi network')
        if ssid not in home:
            home.append(ssid)
    else:
        home = [s for s in home if s != ssid]
    commit(NM, connection, lambda: set_user_data(NM, connection, HOME, json.dumps(home) if home else None))
    done = attempt(NM, nm, (connection, home)) if user_data(connection, ALWAYS) == 'yes' else ''
    return dict(status(), done=done)


def profile_kind(path):
    try:
        if not path.is_file() or path.stat().st_size > 1 << 20:
            return ''
        text = path.read_text(errors='replace')
    except OSError:
        return ''
    if re.search(r'^\s*\[Interface\]', text, re.M) and re.search(r'^\s*\[Peer\]', text, re.M):
        return 'wireguard'
    if re.search(r'^\s*remote\s+\S', text, re.M):
        return 'openvpn'
    return ''


def profiles():
    found = []
    for folder in PROFILE_FOLDERS:
        try:
            paths = sorted((Path.home() / folder).iterdir())
        except OSError:
            continue
        for path in paths:
            kind = profile_kind(path) if path.suffix.lower() in ('.ovpn', '.conf') else ''
            if kind:
                found.append({'path': str(path), 'name': path.name, 'folder': folder or 'Home', 'kind': kind})
    return {'ok': True, 'profiles': found}


def importable(kind, text):
    """The file as NetworkManager's importer takes it. It refuses OpenVPN's
    "compress stub"; a bare "compress" gives the same framing, compressing
    nothing."""
    if kind != 'openvpn':
        return text
    return re.sub(r'^([ \t]*compress)[ \t]+stub[ \t]*$', r'\1', text, flags=re.M)


def import_profile(path):
    path = Path(path).expanduser()
    kind = profile_kind(path)
    if not kind:
        raise ValueError('That file is no OpenVPN profile or WireGuard configuration')
    text = path.read_text(errors='replace')
    stem = re.sub(r'[^A-Za-z0-9_.-]+', '-', path.stem).strip('-.') or 'vpn'
    text = importable(kind, text)
    # A WireGuard import names its interface after the file: 15 characters.
    stem, suffix = (stem[:15], '.conf') if kind == 'wireguard' else (stem, '.ovpn')
    NM, nm = client()
    before = {c.get_uuid() for c in nm.get_connections()}
    taken = {c.get_id() for c in nm.get_connections()}
    # The copy goes in the account's private runtime folder, gone after.
    with tempfile.TemporaryDirectory(dir=os.environ.get('XDG_RUNTIME_DIR') or None) as folder:
        copy = Path(folder) / (stem + suffix)
        with os.fdopen(os.open(copy, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'w') as out:
            out.write(text)
        nmcli('connection', 'import', 'type', kind, 'file', str(copy), wait=30)
    NM, nm = client()
    added = [c for c in vpn_connections(nm) if c.get_uuid() not in before]
    if not added:
        raise RuntimeError('NetworkManager added no VPN')
    name = path.stem
    for n in range(2, 100):
        if name not in taken:
            break
        name = f'{path.stem} {n}'
    # On by itself only through always (WireGuard's import says yes).
    nmcli('connection', 'modify', 'uuid', added[0].get_uuid(), 'connection.id', name,
          'connection.autoconnect', 'no', wait=15)
    return dict(status(), added=name)


def discard(path):
    path = Path(path).expanduser()
    if not profile_kind(path):
        raise ValueError('That file is no VPN profile')
    path.unlink()
    return dict(profiles(), vpns=status()['vpns'])


def remove(name):
    NM, nm = client()
    connection = find(nm, name)
    setting = connection.get_setting_vpn()
    data = Path(os.environ.get('XDG_DATA_HOME') or Path.home() / '.local/share')
    mine = (data / 'networkmanagement/certificates').resolve()
    keys = []
    for key in KEY_FILES if setting is not None else ():
        value = setting.get_data_item(key)
        # tls-auth may carry a direction after the path.
        path = Path(value.split(' ')[0]).resolve() if value else None
        if path is not None and path.is_relative_to(mine):
            keys.append(path)
    nmcli('connection', 'delete', 'uuid', connection.get_uuid(), wait=15)
    for path in keys:
        path.unlink(missing_ok=True)
    return status()


def auto(reason):
    """For the dispatcher: a VPN that fails to come up is tried twice more,
    20 s apart, each time from the network's state then."""
    for tries in range(1, 4):
        NM, nm = client()
        done = attempt(NM, nm)
        print(json.dumps({'time': time.strftime('%F %T'), 'reason': reason, 'done': done}), file=sys.stderr)
        if not done.startswith('failed') or tries == 3:
            return {'ok': not done.startswith('failed'), 'done': done}
        time.sleep(20)


# The phone's own OpenVPN (tunnel up|down|status).
RUN = Path('/run/omarchy-mobile-vpn')
TUNNEL = RUN / 'state'
ADAPTER = Path(os.environ.get('XDG_CONFIG_HOME') or Path.home() / '.config') / 'omarchy-mobile/vpn-tunnel'
SELF = Path(__file__).resolve()


def tunnel_state():
    """What the tunnel is doing: off, connecting, on (address, dev), failed
    (error) or none (no always-on OpenVPN). Readable by anyone."""
    try:
        state = json.loads(TUNNEL.read_text())
    except (OSError, ValueError):
        return {'state': 'off'}
    pid = state.get('pid')
    if state.get('state') in ('on', 'connecting') and not (pid and Path(f'/proc/{pid}').exists()):
        state['state'] = 'off'
    return state


def write_tunnel(**values):
    RUN.mkdir(mode=0o755, exist_ok=True)
    temp = TUNNEL.with_suffix('.tmp')
    temp.write_text(json.dumps(values))
    temp.chmod(0o644)
    temp.replace(TUNNEL)


def openvpn_args(setting, password):
    """openvpn's command line from NetworkManager's OpenVPN settings."""
    data = {key: setting.get_data_item(key) for key in setting.get_data_keys()}
    args = [shutil.which('openvpn') or '/usr/sbin/openvpn', '--client', '--nobind',
            '--dev', data.get('dev') or 'tun', '--persist-tun', '--resolv-retry', 'infinite',
            '--connect-retry', '2', '10', '--script-security', '2', '--route-noexec',
            '--route-up', f'{SELF} tunnel route-up', '--writepid', str(RUN / 'pid'),
            '--log', str(RUN / 'log'), '--verb', '3', '--daemon', 'omarchy-mobile-vpn']
    tcp = data.get('proto-tcp') == 'yes'
    port = data.get('port') or '1194'
    udp = False
    for remote in (data.get('remote') or '').split(','):
        parts = remote.strip().split(':')
        if not parts[0]:
            continue
        proto = parts[2] if len(parts) > 2 and parts[2] else ('tcp' if tcp else 'udp')
        udp = udp or proto.startswith('udp')
        args += ['--remote', parts[0], parts[1] if len(parts) > 1 and parts[1] else port,
                 'tcp-client' if proto.startswith('tcp') else proto]
    if udp:
        args += ['--explicit-exit-notify', '1']
        # Every packet on the wire at most 1400 bytes (TCP through the
        # tunnel sends segments to fit): mobile data takes 1472, and the
        # server's 1500-byte tunnel made 1550-byte packets the network
        # dropped once fragmented. Pings went through, a page's few
        # packets too, but a stream stalled after 4 KB (October 21).
        if not data.get('mssfix'):
            args += ['--mssfix', '1400', 'mtu']
    for key in ('ca', 'cert', 'key', 'tls-crypt', 'tls-crypt-v2', 'auth', 'cipher', 'data-ciphers',
                'data-ciphers-fallback', 'remote-cert-tls', 'tls-version-min', 'tun-mtu', 'mssfix',
                'fragment', 'ping', 'ping-exit', 'ping-restart'):
        if data.get(key):
            args += ['--' + key, data[key]]
    if data.get('reneg-seconds'):
        args += ['--reneg-sec', data['reneg-seconds']]
    if data.get('ta'):
        args += ['--tls-auth', data['ta']] + ([data['ta-dir']] if data.get('ta-dir') else [])
    compress = data.get('compress')
    if compress == 'yes':
        args.append('--compress')
    elif compress and compress != 'no':
        args += ['--compress', compress]
    if data.get('comp-lzo') and data['comp-lzo'] != 'no-by-default':
        args += ['--comp-lzo', data['comp-lzo']]
    verify = data.get('verify-x509-name')
    if verify:
        kind, _, name = verify.partition(':')
        args += ['--verify-x509-name', name, kind]
        # A server certificate without a common name: OpenVPN 2.7 refuses
        # it unless told which field names the peer (October 21).
        if kind == 'subject' and 'CN=' not in name:
            args += ['--x509-username-field', name.split('=', 1)[0].split(',')[0].strip()]
    if needs_login(setting):
        auth = RUN / 'auth'
        auth.touch(mode=0o600)
        auth.chmod(0o600)
        auth.write_text(f"{data.get('username') or ''}\n{password}\n")
        args += ['--auth-user-pass', str(auth)]
    return args


def tunnel_down():
    state = tunnel_state()
    pid = state.get('pid')
    if pid and Path(f'/proc/{pid}').exists():
        try:
            os.kill(pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        for _ in range(30):
            if not Path(f'/proc/{pid}').exists():
                break
            time.sleep(0.1)
        else:
            try:
                os.kill(pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
    (RUN / 'auth').unlink(missing_ok=True)
    write_tunnel(state='off', name=state.get('name', ''))
    return {'ok': True, **tunnel_state()}


def tunnel_up(name=None, wait=20.0):
    current = tunnel_state()
    if current.get('state') in ('on', 'connecting') and (not name or current.get('name') == name):
        return {'ok': True, **current}
    if current.get('state') in ('on', 'connecting'):
        tunnel_down()
    NM, nm = client()
    # NetworkManager not up yet: the session's sleep policy asks as the
    # desktop starts, and on October 22 NetworkManager came 12 s after it;
    # "no always-on VPN" then stuck, and the drive away from home had none.
    # (Running is the test: its Startup flag never clears on this phone.)
    if not name and not nm.get_nm_running():
        write_tunnel(state='waiting', error='NetworkManager is not running yet')
        return {'ok': False, **tunnel_state()}
    if name:
        connection = find(nm, name)
    else:
        connection = next((c for c in vpn_connections(nm)
                           if user_data(c, ALWAYS) == 'yes' and kind_of(c) == 'openvpn'), None)
        if connection is None:
            write_tunnel(state='none')
            return {'ok': True, 'state': 'none'}
    if kind_of(connection) != 'openvpn':
        raise ValueError('Only an OpenVPN runs as the phone\'s own tunnel')
    vpn_name = connection.get_id()
    if not saved(NM, connection):
        write_tunnel(state='failed', name=vpn_name, error='Enter the VPN username and password first')
        return {'ok': False, **tunnel_state()}
    password = secrets_of(connection, 'vpn').get('secrets', {}).get('password', '')
    RUN.mkdir(mode=0o755, exist_ok=True)
    for stale in ('log', 'pid'):
        (RUN / stale).unlink(missing_ok=True)
    result = subprocess.run(openvpn_args(connection.get_setting_vpn(), password),
                            capture_output=True, text=True, timeout=15)
    if result.returncode != 0:
        write_tunnel(state='failed', name=vpn_name, error=(result.stderr or result.stdout).strip()[-200:])
        return {'ok': False, **tunnel_state()}
    pid = 0
    for _ in range(50):
        try:
            pid = int((RUN / 'pid').read_text())
            break
        except (OSError, ValueError):
            time.sleep(0.05)
    write_tunnel(state='connecting', name=vpn_name, pid=pid, since=time.time())
    deadline = time.time() + wait
    while time.time() < deadline:
        state = tunnel_state()
        if state.get('state') != 'connecting':
            break
        try:
            log = (RUN / 'log').read_text(errors='replace')
        except OSError:
            log = ''
        failure = next((line for line in ('AUTH_FAILED', 'VERIFY ERROR', 'Exiting due to fatal error',
                                          'Options error') if line in log), None)
        if failure:
            tunnel_down()
            write_tunnel(state='failed', name=vpn_name, error=failure)
            break
        time.sleep(0.2)
    state = tunnel_state()
    return {'ok': state.get('state') in ('on', 'connecting'), **state}


def kept_hosts():
    """The web apps' hosts, by address (a web app on the home network)."""
    hosts = set()
    for entry in Path('/home').glob('*/.local/share/applications/omarchy-mobile-webapp-*.desktop'):
        try:
            text = entry.read_text(errors='replace')
        except OSError:
            continue
        hosts.update(re.findall(r'https?://(\d{1,3}(?:\.\d{1,3}){3})', text))
    return sorted(hosts)


def tunnel_route_up():
    """openvpn's route-up hook (root): its routes below a Wi-Fi's own, the
    web apps' hosts behind it above everything."""
    env = os.environ
    dev, gateway = env.get('dev', ''), env.get('route_vpn_gateway', '')
    networks = []
    index = 1
    while f'route_network_{index}' in env:
        network = ipaddress.IPv4Network(f"{env[f'route_network_{index}']}/{env[f'route_netmask_{index}']}", strict=False)
        via = env.get(f'route_gateway_{index}') or gateway
        subprocess.run(['ip', 'route', 'replace', str(network), 'via', via, 'dev', dev, 'metric', '1000'], check=False)
        networks.append((network, via))
        index += 1
    through = []
    for host in kept_hosts():
        address = ipaddress.IPv4Address(host)
        via = next((v for n, v in networks if address in n), None)
        if via:
            subprocess.run(['ip', 'route', 'replace', f'{host}/32', 'via', via, 'dev', dev, 'metric', '50'], check=False)
            through.append(host)
    state = tunnel_state()
    state.update(state='on', address=env.get('ifconfig_local', ''), dev=dev, hosts=through, up=time.time())
    write_tunnel(**state)
    return {'ok': True, **state}


def tunnel(argv):
    if os.geteuid() != 0:
        if not ADAPTER.exists():
            raise ValueError('This phone has no VPN tunnel adapter')
        result = subprocess.run([str(ADAPTER), *argv], capture_output=True, text=True, timeout=60)
        try:
            return json.loads(result.stdout.strip().splitlines()[-1])
        except (ValueError, IndexError):
            raise RuntimeError((result.stderr or 'The VPN tunnel did not answer').strip()[-200:])
    if argv[:1] == ['up']:
        return tunnel_up(argv[1] if len(argv) > 1 else None)
    if argv == ['down']:
        return tunnel_down()
    if argv == ['status']:
        return {'ok': True, **tunnel_state()}
    if argv == ['route-up']:
        return tunnel_route_up()
    raise ValueError('tunnel up [NAME] | down | status')


def main(argv):
    try:
        if argv in ([], ['status']):
            result = status()
        elif len(argv) == 2 and argv[0] in ('on', 'off'):
            result = turn(argv[1], argv[0] == 'on')
        elif len(argv) == 2 and argv[0] == 'login':
            username = sys.stdin.readline().rstrip('\n').strip()
            result = keep_login(argv[1], username, sys.stdin.readline().rstrip('\n'))
        elif len(argv) == 2 and argv[0] == 'password':
            password = sys.stdin.readline().rstrip('\n')
            if not password:
                raise ValueError('The password is empty')
            result = keep_password(argv[1], password)
        elif len(argv) == 2 and argv[0] == 'forget':
            result = keep_password(argv[1], '')
        elif len(argv) == 3 and argv[0] == 'always' and argv[2] in ('on', 'off'):
            result = set_always(argv[1], argv[2] == 'on')
        elif len(argv) in (3, 4) and argv[0] == 'home' and argv[2] in ('add', 'remove'):
            if argv[2] == 'remove' and len(argv) == 3:
                raise ValueError('Say which network')
            result = set_home(argv[1], argv[2], argv[3] if len(argv) == 4 else '')
        elif argv == ['profiles']:
            result = profiles()
        elif len(argv) == 2 and argv[0] == 'import':
            result = import_profile(argv[1])
        elif len(argv) == 2 and argv[0] == 'discard':
            result = discard(argv[1])
        elif len(argv) == 2 and argv[0] == 'remove':
            result = remove(argv[1])
        elif argv[:1] == ['tunnel'] and len(argv) in (2, 3):
            result = tunnel(argv[1:])
        elif len(argv) in (1, 2) and argv[0] == 'auto':
            result = auto(argv[1] if len(argv) == 2 else '')
        else:
            print(__doc__.strip(), file=sys.stderr)
            return 2
    except Exception as error:      # libnm's GLib errors included
        result = {'ok': False, 'error': str(error) or 'The VPN did not answer'}
    print(json.dumps(result))
    return 0 if result.get('ok') else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
