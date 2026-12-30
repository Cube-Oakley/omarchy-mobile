import importlib.util
from datetime import date
import io
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1] / 'overlay/mobile'


def module():
    spec = importlib.util.spec_from_file_location('data_usage', ROOT / 'data.py')
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


class DataUsageTests(unittest.TestCase):
    def setUp(self):
        self.m = module()
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.net = Path(self.dir.name) / 'net'
        self.state = Path(self.dir.name) / 'state.json'

    def counters(self, **values):
        for name, (rx, tx) in values.items():
            stats = self.net / name / 'statistics'
            stats.mkdir(parents=True, exist_ok=True)
            (stats / 'rx_bytes').write_text(f'{rx}\n')
            (stats / 'tx_bytes').write_text(f'{tx}\n')

    def test_interfaces_counted_once(self):
        self.assertEqual(self.m.kinds(['qmapmux0.0', 'rmnet_ipa0', 'wlp1s0', 'waydroid0', 'usb0', 'lo']),
                         {'qmapmux0.0': 'mobile', 'wlp1s0': 'wifi', 'waydroid0': 'android'})
        self.assertEqual(self.m.kinds(['rmnet0', 'wlan0']), {'rmnet0': 'mobile', 'wlan0': 'wifi'})
        self.assertEqual(self.m.kinds(['rmnet_ipa0']), {'rmnet_ipa0': 'mobile'})

    def test_growth_between_samples_reboots_and_resets(self):
        data = self.m.load(self.state)
        day = date(2026, 10, 21)
        self.counters(**{'qmapmux0.0': (1000, 200), 'wlp1s0': (5000, 500)})
        self.m.sample(data, self.m.read_counters(self.net), 'boot-a', day)
        self.assertEqual(data['days']['2026-10-21'], {'mobile': [1000, 200], 'wifi': [5000, 500]})
        self.counters(**{'qmapmux0.0': (1500, 300), 'wlp1s0': (5000, 500)})
        self.m.sample(data, self.m.read_counters(self.net), 'boot-a', day)
        self.assertEqual(data['days']['2026-10-21']['mobile'], [1500, 300])
        # The interface made again within the boot: its counter is all new.
        self.counters(**{'qmapmux0.0': (100, 10)})
        self.m.sample(data, self.m.read_counters(self.net), 'boot-a', day)
        self.assertEqual(data['days']['2026-10-21']['mobile'], [1600, 310])
        # A new boot: counters from zero, all of it counted.
        self.counters(**{'qmapmux0.0': (400, 40)})
        self.m.sample(data, self.m.read_counters(self.net), 'boot-b', date(2026, 10, 22))
        self.assertEqual(data['days']['2026-10-22']['mobile'], [400, 40])
        self.assertEqual(data['days']['2026-10-21']['wifi'], [5000, 500])

    def test_cycle_dates(self):
        self.assertEqual(self.m.cycle_start(date(2026, 10, 21), 15), date(2026, 10, 15))
        self.assertEqual(self.m.cycle_start(date(2026, 10, 10), 15), date(2026, 9, 15))
        self.assertEqual(self.m.cycle_start(date(2026, 3, 1), 31), date(2026, 2, 28))
        self.assertEqual(self.m.cycle_start(date(2026, 1, 5), 20), date(2025, 12, 20))
        self.assertEqual(self.m.next_start(date(2026, 1, 31), 31), date(2026, 2, 28))

    def test_status_totals_and_settings(self):
        data = self.m.load(self.state)
        data['cycleDay'] = 15
        data['days'] = {'2026-10-14': {'mobile': [100, 0]}, '2026-10-15': {'mobile': [300, 200], 'wifi': [9, 1]},
                        '2026-10-21': {'mobile': [50, 50], 'android': [20, 5]}, '2026-09-20': {'mobile': [7, 0]}}
        result = self.m.status(data, date(2026, 10, 21))
        self.assertEqual((result['cycleStart'], result['cycleEnd'], result['resetsIn']), ('2026-10-15', '2026-11-14', 25))
        self.assertEqual((result['mobile'], result['wifi'], result['android']), (600, 10, 25))
        self.assertEqual(result['lastCycle'], 107)
        self.assertEqual(len(result['days']), 31)
        self.assertEqual(result['today'], {'mobile': 100, 'wifi': 0})
        out = self.m.main(['set'], stdin=io.StringIO('{"cycleDay": 3, "warnGB": 20}'), path=self.state,
                          net=self.net, today=date(2026, 10, 21))
        self.assertEqual((out['cycleDay'], out['warnGB'], out['cycleStart']), (3, 20, '2026-10-03'))
        with self.assertRaises(ValueError):
            self.m.main(['set'], stdin=io.StringIO('{"cycleDay": 0}'), path=self.state, net=self.net)
        with self.assertRaises(ValueError):
            self.m.main(['set'], stdin=io.StringIO('{"warnGB": 7}'), path=self.state, net=self.net)


if __name__ == '__main__':
    unittest.main()
