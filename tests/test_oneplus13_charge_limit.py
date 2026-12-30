"""The OnePlus 13 charge-limit hold outlasts an unplug (the firmware keeps the trickle)."""
import importlib.util
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location(
    'op13_usbtemp', Path(__file__).resolve().parents[1] / 'devices/oneplus13/adapter/thermal/oneplus13-usbtemp-guard.py')
guard = importlib.util.module_from_spec(spec)
spec.loader.exec_module(guard)


class Firmware:
    """The battery manager's sysfs: the input limit is kept across cables."""

    def __init__(self, capacity, limit, port='SDP'):
        self.capacity, self.input, self.port = capacity, limit, port
        self.writes = []

    def read(self, path):
        if path.endswith('/capacity'):
            return str(self.capacity)
        if path.endswith('/input_current_limit'):
            return str(self.input)
        if path.endswith('/usb_type'):
            return f'Unknown [{self.port}] DCP CDP'
        return None

    def set_input(self, microamps):
        self.input = microamps
        self.writes.append(microamps)
        return True


class ChargeLimitTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.hold_state = os.path.join(self.dir.name, 'hold')
        self.limit_file = os.path.join(self.dir.name, 'limit')
        with open(self.limit_file, 'w') as f:
            f.write('80\n')

    def guard(self, firmware):
        def read(path):
            if path in (self.hold_state, self.limit_file):
                return Path(path).read_text().strip() if os.path.exists(path) else None
            return firmware.read(path)
        stack = [
            patch.object(guard, 'HOLD_STATE', self.hold_state),
            patch.object(guard, 'LIMIT_FILE', self.limit_file),
            patch.object(guard, 'LIMIT_DIR', self.dir.name),
            patch.object(guard, 'read', read),
            patch.object(guard, 'set_input', firmware.set_input),
            patch.object(guard, 'writable', lambda: True),
            patch.object(guard, 'session_account', lambda: guard.pwd.getpwuid(os.getuid())),
        ]
        for p in stack:
            p.start()
            self.addCleanup(p.stop)
        return guard.ChargeLimit()

    def test_holds_at_the_limit_and_resumes_below(self):
        fw = Firmware(capacity=80, limit=1500000)
        limit = self.guard(fw)
        limit.check()
        self.assertEqual(fw.input, guard.TRICKLE)
        fw.capacity = 78
        limit.check()
        self.assertEqual(fw.input, 1500000)
        self.assertFalse(os.path.exists(self.hold_state))

    def test_replugged_below_the_limit_charges_again(self):
        # October 21: held at 100 % on the laptop, unplugged, back on the
        # laptop at 73 %: the firmware still had the trickle.
        fw = Firmware(capacity=100, limit=1500000)
        limit = self.guard(fw)
        limit.check()
        fw.capacity = 73                  # unplugged a while; the trickle stays
        limit = guard.ChargeLimit()       # (a restarted guard too)
        limit.check()
        self.assertEqual(fw.input, 1500000)

    def test_replugged_at_the_limit_keeps_holding(self):
        fw = Firmware(capacity=85, limit=1500000)
        limit = self.guard(fw)
        limit.check()
        fw.capacity = 79
        limit.check()
        self.assertEqual(fw.writes, [guard.TRICKLE])

    def test_computer_port_after_a_hold_elsewhere_gets_its_own_500_ma(self):
        fw = Firmware(capacity=90, limit=3000000, port='PD')
        limit = self.guard(fw)
        limit.check()
        fw.port, fw.capacity = 'SDP', 60
        limit.check()
        self.assertEqual(fw.input, guard.SDP_DEFAULT)

    def test_hold_state_from_an_older_guard(self):
        with open(self.hold_state, 'w') as f:
            f.write('1500000\n')
        fw = Firmware(capacity=70, limit=guard.TRICKLE, port='DCP')
        limit = self.guard(fw)
        limit.check()
        self.assertEqual(fw.input, 1500000)


if __name__ == '__main__':
    unittest.main()
