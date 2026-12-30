"""The OnePlus 13's Settings Wi-Fi adapter: the radio switch boots a parked
chip, known places and private scanning (October 21)."""
import importlib.util
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ADAPTER = Path(__file__).resolve().parents[1] / 'devices/oneplus13/adapter'


def load():
    sys.path.insert(0, str(ADAPTER))
    try:
        sys.modules.pop('suspend', None)
        spec = importlib.util.spec_from_file_location('op13_wifi', ADAPTER / 'wifi.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
    finally:
        sys.path.remove(str(ADAPTER))
    return module


class WifiAdapterTests(unittest.TestCase):
    def setUp(self):
        self.wifi = load()
        self.suspend = self.wifi.suspend
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.root = Path(root.name)
        self.park = self.root / 'peach_park'
        self.park.write_text('N\n')
        self.calls = []
        self.link = ('none', '')
        patches = [
            mock.patch.object(self.wifi, 'PRIVACY', self.root / '25-privacy.conf'),
            mock.patch.object(self.wifi, 'nmcli', lambda *a: self.calls.append(('nmcli',) + a) or True),
            mock.patch.object(self.suspend, 'WIFI_PARK', self.park),
            mock.patch.object(self.suspend, 'WIFI_PARKED', self.root / 'parked'),
            mock.patch.object(self.suspend, 'WIFI_PARK_LOCK', self.root / 'lock'),
            mock.patch.object(self.suspend, 'WIFI_SETTINGS', self.root / 'wifi.json'),
            mock.patch.object(self.suspend, 'WIFI_PLACES', self.root / 'places.json'),
            mock.patch.object(self.suspend, 'serving_sites', lambda: frozenset({'p:nr:7'})),
            mock.patch.object(self.suspend, 'wifi_link', lambda ssid=False: self.link),
            mock.patch.object(self.suspend, 'unpark_wifi', lambda: self.calls.append(('unpark',))),
            mock.patch.object(self.suspend, 'park_wifi', lambda link: self.calls.append(('park', link))),
            mock.patch.object(self.suspend, 'wait_for', lambda check, seconds: True),
        ]
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)

    def request(self, *args):
        out = io.StringIO()
        with mock.patch.object(sys, 'argv', ['wifi.py', *args]), mock.patch.object(sys, 'stdout', out):
            code = self.wifi.main()
        return code, json.loads(out.getvalue())

    def test_status_starts_with_both_off(self):
        code, result = self.request('status')
        self.assertEqual(code, 0)
        self.assertEqual(result, {'supported': True, 'known_places_only': False, 'scan_privacy': False,
                                  'places': 0, 'here': None, 'parked': None})

    def test_on_boots_a_parked_chip_before_the_radio(self):
        self.park.write_text('Y\n')
        self.request('on')
        self.assertEqual(self.calls, [('unpark',), ('nmcli', 'radio', 'wifi', 'on')])

    def test_off_parks_at_once(self):
        self.request('off')
        self.assertEqual(self.calls, [('nmcli', 'radio', 'wifi', 'off'), ('park', 'none')])

    def test_private_scanning_is_a_drop_in_applied_live(self):
        code, result = self.request('scan-privacy', 'on')
        self.assertTrue(result['scan_privacy'])
        self.assertIn('wifi.scan-rand-mac-address=yes', self.wifi.PRIVACY.read_text())
        self.assertEqual(self.calls, [('nmcli', 'general', 'reload', 'conf')])
        code, result = self.request('scan-privacy', 'off')
        self.assertFalse(result['scan_privacy'])
        self.assertFalse(self.wifi.PRIVACY.exists())

    def test_known_places_learns_the_network_it_is_on(self):
        self.link = (-60, 'Home')
        code, result = self.request('known-places', 'on')
        self.assertEqual((result['known_places_only'], result['places'], result['here']), (True, 1, True))
        code, result = self.request('forget-places')
        self.assertEqual((result['places'], result['here']), (0, False))
        code, result = self.request('known-places', 'off')
        self.assertEqual((result['known_places_only'], result['here']), (False, None))

    def test_refuses_anything_else(self):
        for args in (['known-places'], ['scan-privacy', 'maybe'], ['rm', '-rf'], []):
            code, result = self.request(*args)
            self.assertEqual(code, 2)
            self.assertFalse(result['supported'])


if __name__ == '__main__':
    unittest.main()
