"""Exercise the NCI daemon's power/discovery ordering and failure recovery."""
import importlib.util
from pathlib import Path
import unittest
from unittest.mock import patch


spec = importlib.util.spec_from_file_location(
    'oneplus13_nfc', Path(__file__).resolve().parents[1] /
    'devices/oneplus13/adapter/nfc.py')
nfc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(nfc)


class Controller:
    def __init__(self, powered=False, polling=False, fail_start=False):
        self.properties = {'Powered': powered, 'Polling': polling}
        self.fail_start = fail_start

    def bus(self, operation, service, path, interface, member, *args):
        if operation == 'get-property':
            return {'data': self.properties[member]}
        if operation == 'set-property':
            value = args[-1] == 'true'
            if not value and self.properties['Polling']:
                raise RuntimeError('Device or resource busy')
            self.properties[member] = value
        elif member == 'StartPollLoop':
            if self.fail_start:
                raise RuntimeError('Discovery failed')
            if not self.properties['Powered']:
                raise RuntimeError('Controller is off')
            self.properties['Polling'] = True
        elif member == 'StopPollLoop':
            self.properties['Polling'] = False


class OnePlusNfcTests(unittest.TestCase):
    def test_off_stops_discovery_before_power_down(self):
        controller = Controller(powered=True, polling=True)
        with patch.object(nfc, 'bus', side_effect=controller.bus):
            self.assertEqual(nfc.switch('/org/neard/nfc0', False),
                             {'supported': True, 'on': False, 'polling': False})

    def test_on_powers_controller_before_discovery(self):
        controller = Controller()
        with patch.object(nfc, 'bus', side_effect=controller.bus):
            self.assertEqual(nfc.switch('/org/neard/nfc0', True),
                             {'supported': True, 'on': True, 'polling': True})

    def test_failed_discovery_restores_original_power_state(self):
        for powered in (False, True):
            with self.subTest(powered=powered):
                controller = Controller(powered=powered, fail_start=True)
                with patch.object(nfc, 'bus', side_effect=controller.bus):
                    with self.assertRaisesRegex(RuntimeError, 'Discovery failed'):
                        nfc.switch('/org/neard/nfc0', True)
                self.assertEqual(controller.properties,
                                 {'Powered': powered, 'Polling': False})


if __name__ == '__main__':
    unittest.main()
