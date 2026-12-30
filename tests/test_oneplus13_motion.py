"""The OnePlus 13's motion service: the detector's words into its state file."""
import importlib.util
import os
from pathlib import Path
import stat
import tempfile
import unittest
from unittest import mock

spec = importlib.util.spec_from_file_location(
    'op13_motion', Path(__file__).resolve().parents[1] / 'devices/oneplus13/adapter/sensors/oneplus13-motion.py')
motion = importlib.util.module_from_spec(spec)
spec.loader.exec_module(motion)


class MotionTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.reader = os.path.join(self.dir.name, 'reader')

    def fake(self, script):
        with open(self.reader, 'w') as f:
            f.write('#!/bin/sh\n' + script)
        os.chmod(self.reader, stat.S_IRWXU)

    def run_reader(self):
        states, holds = [], []
        with mock.patch.object(motion, 'READER', self.reader), \
                mock.patch.object(motion, 'write_state', lambda moving, since, moved=0: states.append(moving)), \
                mock.patch.object(motion, 'clear_state', lambda: states.append('cleared')), \
                mock.patch.object(motion, 'hold', holds.append), \
                mock.patch.object(motion, 'MOVE_HOLD', 0.05):
            reported = motion.run_reader()
        return reported, states, holds

    def test_changes_only_and_a_hold_when_movement_starts(self):
        # Two lines in one write, a repeat, a word it does not know.
        self.fake("printf 'still\\nmoving\\n'; sleep 0.2; echo moving; echo 'state 7'; echo still\n")
        reported, states, holds = self.run_reader()
        self.assertTrue(reported)
        self.assertEqual(states, [False, True, False, 'cleared'])
        # Held as it began to move, let go after MOVE_HOLD, and at the end.
        self.assertEqual(holds, [True, False, False])

    def test_a_reader_that_never_opens(self):
        self.fake('echo "op13-motion: no motion detector" >&2; exit 1\n')
        reported, states, holds = self.run_reader()
        self.assertFalse(reported)
        self.assertEqual(states, ['cleared'])

    def test_state_file(self):
        with mock.patch.object(motion, 'STATE_DIR', self.dir.name), \
                mock.patch.object(motion, 'STATE', os.path.join(self.dir.name, 'motion.json')):
            motion.write_state(True, 12.34, 12.34)
            self.assertEqual(Path(motion.STATE).read_text(), '{"moving": true, "since": 12.3, "moved": 12.3}')
            self.assertEqual(stat.S_IMODE(os.stat(motion.STATE).st_mode), 0o644)


if __name__ == '__main__':
    unittest.main()
