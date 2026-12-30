import importlib.util
import json
import os
from pathlib import Path
import stat
import tempfile
import unittest
from unittest import mock

SOURCE = Path(__file__).resolve().parents[1] / 'overlay/mobile/app.py'


def load():
    spec = importlib.util.spec_from_file_location('omarchy_app', SOURCE)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class LaunchHelperTests(unittest.TestCase):
    def setUp(self):
        self.app = load()
        self.home = tempfile.TemporaryDirectory()
        self.config = Path(self.home.name) / 'config'
        (self.config / 'omarchy-mobile').mkdir(parents=True)
        self.env = mock.patch.dict(os.environ, {'XDG_CONFIG_HOME': str(self.config)})
        self.env.start()

    def tearDown(self):
        self.env.stop()
        self.home.cleanup()

    def device(self, profile):
        (self.config / 'omarchy-mobile/device.json').write_text(json.dumps(profile))

    def test_no_helper_without_a_profile_entry(self):
        self.device({'scale': 3})
        with mock.patch.object(self.app.subprocess, 'Popen') as popen:
            self.assertIsNone(self.app.start_launch_helper())
        popen.assert_not_called()

    def test_a_missing_helper_is_skipped(self):
        self.device({'launchGpuPulse': '/nonexistent/gpu-pulse'})
        with mock.patch.object(self.app.subprocess, 'Popen') as popen:
            self.assertIsNone(self.app.start_launch_helper())
        popen.assert_not_called()

    def test_the_helper_runs_detached(self):
        helper = Path(self.home.name) / 'gpu-pulse'
        helper.write_text('#!/bin/sh\n')
        helper.chmod(helper.stat().st_mode | stat.S_IXUSR)
        self.device({'launchGpuPulse': str(helper)})
        with mock.patch.object(self.app.subprocess, 'Popen') as popen:
            self.app.start_launch_helper()
        args, kwargs = popen.call_args
        self.assertEqual(args[0], [str(helper)])
        self.assertTrue(kwargs['start_new_session'])


if __name__ == '__main__':
    unittest.main()
