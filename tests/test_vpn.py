import importlib.util
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1] / 'overlay/mobile'


def module():
    spec = importlib.util.spec_from_file_location('vpn', ROOT / 'vpn.py')
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


class VpnConnection:
    def __init__(self, uuid, iface):
        self.uuid, self.iface = uuid, iface

    def get_uuid(self):
        return self.uuid

    def get_vpn_state(self):
        return 'activated'

    def get_state(self):
        return 'activated'

    def get_connection_type(self):
        return 'vpn'

    def get_devices(self):
        return [SimpleNamespace(get_iface=lambda: self.iface)]


NM = SimpleNamespace(
    VpnConnection=VpnConnection,
    VpnConnectionState=SimpleNamespace(ACTIVATED='activated', FAILED='failed', DISCONNECTED='disconnected'),
    ActiveConnectionState=SimpleNamespace(ACTIVATED='activated', ACTIVATING='activating'),
    utils_ssid_to_utf8=lambda data: data.decode())


def network(kind, iface, ssid=None, mode='infrastructure', name='Network'):
    wireless = None
    if ssid is not None:
        wireless = SimpleNamespace(get_mode=lambda: mode, get_ssid=lambda: SimpleNamespace(get_data=lambda: ssid.encode()))
    connection = SimpleNamespace(get_setting_wireless=lambda: wireless)
    return SimpleNamespace(get_connection_type=lambda: kind, get_connection=lambda: connection, get_id=lambda: name,
                           get_devices=lambda: [SimpleNamespace(get_iface=lambda: iface)],
                           get_state=lambda: 'activated', get_uuid=lambda: 'net-' + iface)


class VpnSetting:
    """NetworkManager's VPN setting: the plugin and its data."""
    def __init__(self, service, data=None):
        self.service, self.data = service, dict(data or {})

    def get_service_type(self):
        return self.service

    def get_data_item(self, key):
        return self.data.get(key)

    def get_data_keys(self):
        return list(self.data)


def vpn(always=True, home=(), service='org.freedesktop.NetworkManager.vpnc', data=None, name='Home VPN'):
    """A VPN NetworkManager runs (vpnc), unless an OpenVPN is asked for."""
    values = {'omarchy-mobile.always-on': 'yes' if always else None, 'omarchy-mobile.home-wifi': json.dumps(list(home))}
    user = SimpleNamespace(get_data=values.get)
    setting = VpnSetting(service, data)
    return SimpleNamespace(get_uuid=lambda: 'vpn-uuid', get_connection_type=lambda: 'vpn', get_id=lambda: name,
                           get_setting_vpn=lambda: setting,
                           get_setting_by_name=lambda name: user if name == 'user' else None)


def client(primary, connections, active=()):
    return SimpleNamespace(get_primary_connection=lambda: primary, get_connections=lambda: list(connections),
                           get_active_connections=lambda: list(active))


class VpnTests(unittest.TestCase):
    def setUp(self):
        self.m = module()
        self.calls = []
        patcher = patch.object(self.m, 'nmcli', lambda *args, **kw: self.calls.append(args[:2]))
        patcher.start()
        self.addCleanup(patcher.stop)
        saved = patch.object(self.m, 'saved', lambda NM, c: self.ready)
        saved.start()
        self.addCleanup(saved.stop)
        self.ready = True

    def test_comes_on_away_from_home(self):
        nm = client(network('gsm', 'qmapmux0'), [vpn(home=['Home'])])
        self.assertEqual(self.m.apply(NM, nm), 'turned on')
        self.assertEqual(self.calls, [('connection', 'up')])
        # Another Wi-Fi is away too.
        self.calls.clear()
        nm = client(network('802-11-wireless', 'wlan0', 'Cafe'), [vpn(home=['Home'])])
        self.assertEqual(self.m.apply(NM, nm), 'turned on')

    def test_goes_off_on_home_wifi_and_stays_off(self):
        connection = vpn(home=['Home'])
        nm = client(network('802-11-wireless', 'wlan0', 'Home'), [connection], [VpnConnection('vpn-uuid', 'qmapmux0')])
        self.assertEqual(self.m.apply(NM, nm), 'turned off at home')
        self.assertEqual(self.calls, [('connection', 'down')])
        self.calls.clear()
        nm = client(network('802-11-wireless', 'wlan0', 'Home'), [connection])
        self.assertEqual(self.m.apply(NM, nm), 'off at home')
        self.assertEqual(self.calls, [])

    def test_reconnects_over_the_network_the_phone_moved_to(self):
        running = VpnConnection('vpn-uuid', 'qmapmux0')
        nm = client(network('802-11-wireless', 'wlan0', 'Cafe', name='Cafe'), [vpn(home=['Home'])], [running])
        self.assertEqual(self.m.apply(NM, nm), 'reconnected over Cafe')
        self.assertEqual(self.calls, [('connection', 'down'), ('connection', 'up')])
        self.calls.clear()
        nm = client(network('gsm', 'qmapmux0'), [vpn(home=['Home'])], [running])
        self.assertEqual(self.m.apply(NM, nm), 'on')
        self.assertEqual(self.calls, [])

    def test_waits_for_a_network_and_a_sign_in(self):
        self.assertEqual(self.m.apply(NM, client(None, [vpn()])), 'offline')
        self.ready = False
        self.assertEqual(self.m.apply(NM, client(network('gsm', 'qmapmux0'), [vpn()])), 'needs its username and password')
        self.assertEqual(self.m.apply(NM, client(network('gsm', 'qmapmux0'), [vpn(always=False)])), 'no always-on VPN')
        self.assertEqual(self.calls, [])

    def test_dispatcher_tries_three_times(self):
        nm = client(network('gsm', 'qmapmux0'), [vpn()])

        def refused(*args, **kw):
            self.calls.append(args[:2])
            raise RuntimeError('Connection activation failed')
        with patch.object(self.m, 'client', lambda: (NM, nm)), patch.object(self.m, 'nmcli', refused), \
                patch.object(self.m.time, 'sleep', lambda s: None):
            result = self.m.auto('up wlan0')
        self.assertEqual(result, {'ok': False, 'done': 'failed: Connection activation failed'})
        self.assertEqual(len(self.calls), 3)

    def test_home_wifi_counts_before_it_is_primary(self):
        # Woken from sleep: Wi-Fi is up on the home network, mobile data still primary.
        home_wifi = network('802-11-wireless', 'wlan0', 'Home')
        nm = client(network('gsm', 'qmapmux0'), [vpn(home=['Home'])], [home_wifi])
        self.assertEqual(self.m.apply(NM, nm), 'off at home')
        self.assertEqual(self.calls, [])

    def test_own_hotspot_is_not_a_home_wifi(self):
        self.assertEqual(self.m.wifi_ssid(NM, network('802-11-wireless', 'wlan0', 'Home', mode='ap')), '')

    def test_profiles_found_and_made_importable(self):
        with tempfile.TemporaryDirectory() as d:
            home = Path(d)
            (home / 'Downloads').mkdir()
            (home / 'Downloads/work.ovpn').write_text('client\nremote vpn.example.invalid 1194\ncompress stub\n')
            (home / 'Downloads/wg.conf').write_text('[Interface]\nPrivateKey = x\n[Peer]\nPublicKey = y\n')
            (home / 'Downloads/notes.conf').write_text('nothing here\n')
            with patch.object(Path, 'home', lambda: home):
                found = self.m.profiles()['profiles']
            self.assertEqual([(p['name'], p['kind'], p['folder']) for p in found],
                             [('wg.conf', 'wireguard', 'Downloads'), ('work.ovpn', 'openvpn', 'Downloads')])
        text = 'client\ncompress stub\ncompress stub-v2\n'
        self.assertEqual(self.m.importable('openvpn', text), 'client\ncompress\ncompress stub-v2\n')
        self.assertEqual(self.m.importable('wireguard', text), text)



class TunnelTests(unittest.TestCase):
    def setUp(self):
        self.m = module()

    def openvpn(self, **data):
        base = {'remote': 'vpn.example:443:udp', 'connection-type': 'password-tls', 'username': 'me',
                'ca': '/k/ca.pem', 'cert': '/k/cert.pem', 'key': '/k/key.pem', 'tls-crypt': '/k/tc.pem',
                'verify-x509-name': 'subject:C=US', 'remote-cert-tls': 'server', 'compress': 'yes',
                'auth': 'SHA512', 'data-ciphers-fallback': 'AES-256-GCM'}
        base.update(data)
        return VpnSetting('org.freedesktop.NetworkManager.openvpn', base)

    def test_openvpn_is_the_phones_own_and_left_alone_by_the_dispatcher(self):
        connection = vpn(service='org.freedesktop.NetworkManager.openvpn')
        self.assertEqual(self.m.apply(NM, client(network('gsm', 'rmnet0'), [connection])),
                         'kept up while the phone is in use')

    def test_command_line_from_the_profile(self):
        with tempfile.TemporaryDirectory() as run:
            with patch.object(self.m, 'RUN', Path(run)):
                args = self.m.openvpn_args(self.openvpn(), 'secret')
                self.assertEqual((Path(run) / 'auth').read_text(), 'me\nsecret\n')
                self.assertEqual(oct((Path(run) / 'auth').stat().st_mode & 0o777), '0o600')
        joined = ' '.join(args)
        self.assertIn('--remote vpn.example 443 udp', joined)
        self.assertIn('--explicit-exit-notify 1', joined)
        self.assertIn('--mssfix 1400 mtu', joined)
        self.assertIn('--verify-x509-name C=US subject', joined)
        # A server certificate with no common name: the field it has.
        self.assertIn('--x509-username-field C', joined)
        self.assertIn('--route-noexec', joined)
        self.assertIn('--compress', joined)
        tcp = ' '.join(self.m.openvpn_args(self.openvpn(**{'remote': 'vpn.example', 'proto-tcp': 'yes',
                                                             'port': '443', 'verify-x509-name': 'name:server',
                                                             'connection-type': 'tls'}), ''))
        self.assertIn('--remote vpn.example 443 tcp-client', tcp)
        self.assertNotIn('x509-username-field', tcp)
        self.assertNotIn('explicit-exit-notify', tcp)
        self.assertNotIn('mssfix', tcp)

    def test_routes_below_wifi_and_web_app_hosts_above(self):
        calls = []
        env = {'dev': 'tun0', 'route_vpn_gateway': '203.0.113.1', 'ifconfig_local': '203.0.113.2',
               'route_network_1': '192.0.2.0', 'route_netmask_1': '255.255.255.0'}
        with tempfile.TemporaryDirectory() as run, patch.dict(self.m.os.environ, env), \
                patch.object(self.m, 'RUN', Path(run)), patch.object(self.m, 'TUNNEL', Path(run) / 'state'), \
                patch.object(self.m, 'kept_hosts', lambda: ['192.0.2.10', '198.51.100.5']), \
                patch.object(self.m.subprocess, 'run', lambda args, **kw: calls.append(args)):
            state = self.m.tunnel_route_up()
        self.assertIn(['ip', 'route', 'replace', '192.0.2.0/24', 'via', '203.0.113.1', 'dev', 'tun0', 'metric', '1000'], calls)
        self.assertIn(['ip', 'route', 'replace', '192.0.2.10/32', 'via', '203.0.113.1', 'dev', 'tun0', 'metric', '50'], calls)
        self.assertEqual(len(calls), 2)
        self.assertEqual((state['state'], state['address'], state['hosts']), ('on', '203.0.113.2', ['192.0.2.10']))


class TunnelStartTests(unittest.TestCase):
    """The always-on tunnel asked for before NetworkManager runs."""

    def test_waiting_not_none_while_networkmanager_is_away(self):
        m = module()
        written = []
        fake = SimpleNamespace(get_nm_running=lambda: False, get_startup=lambda: False,
                               get_connections=lambda: [])
        with patch.object(m, 'client', lambda: (None, fake)), \
                patch.object(m, 'tunnel_state', lambda: dict(written[-1]) if written else {}), \
                patch.object(m, 'write_tunnel', lambda **kw: written.append(kw)):
            result = m.tunnel_up()
        self.assertEqual(written[-1]['state'], 'waiting')
        self.assertFalse(result['ok'])

    def test_none_once_networkmanager_runs_without_one(self):
        # Its Startup flag can stay set for good (the OnePlus 13): running
        # is enough.
        m = module()
        written = []
        fake = SimpleNamespace(get_nm_running=lambda: True, get_startup=lambda: True,
                               get_connections=lambda: [])
        with patch.object(m, 'client', lambda: (None, fake)), \
                patch.object(m, 'tunnel_state', lambda: {}), \
                patch.object(m, 'write_tunnel', lambda **kw: written.append(kw)):
            self.assertEqual(m.tunnel_up(), {'ok': True, 'state': 'none'})
        self.assertEqual(written, [{'state': 'none'}])


if __name__ == '__main__':
    unittest.main()
