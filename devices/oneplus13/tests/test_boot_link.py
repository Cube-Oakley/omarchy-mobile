# SPDX-License-Identifier: MIT
"""Exercise the local boot helper's guardrails without accessing a device."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch

script = Path(__file__).resolve().parents[1] / 'scripts' / 'op13-boot.py'
spec = importlib.util.spec_from_file_location('op13_boot', script)
boot = importlib.util.module_from_spec(spec)
spec.loader.exec_module(boot)
UUID = '11111111-1111-4111-8111-111111111111'


class Link(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.enterContext(patch.dict(os.environ, clear=True))
        self.enterContext(patch.object(boot, 'ROOT', self.root))
        self.enterContext(patch.object(boot, 'SESSION', self.root / 'session.json'))
        self.enterContext(patch.object(boot, 'SSH', self.root / 'ssh'))
        self.cmd = self.enterContext(patch.object(boot.subprocess, 'run',
                                                 side_effect=AssertionError('unexpected device action')))

    def test_load_session_and_override(self):
        boot.SESSION.write_text(json.dumps({'network_profile_uuid': UUID, 'interface': 'usb0'}))
        self.assertEqual(boot.host_link(), (UUID, 'usb0'))
        os.environ['OP13_HOST_IFACE'] = 'en-test'
        self.assertEqual(boot.host_link(), (UUID, 'en-test'))
        boot.SESSION.unlink()
        os.environ['OP13_NM_PROFILE'] = UUID
        self.assertEqual(boot.host_link(), (UUID, 'en-test'))

    def test_reject_bad_link(self):
        for entry in ('{}', '[]', 'broken', '{"network_profile_uuid": []}'):
            boot.SESSION.write_text(entry)
            with self.subTest(entry=entry), self.assertRaises(SystemExit):
                boot.host_link()
        for iface in ('-options', 'x' * 16, '../eth0', 'usb0\n', '', None):
            boot.SESSION.write_text(json.dumps({'network_profile_uuid': UUID, 'interface': iface}))
            with self.subTest(iface=iface), self.assertRaises(SystemExit):
                boot.host_link()

    def test_no_restart_if_session_or_ssh_is_missing(self):
        with patch.object(boot.sys, 'argv', ['op13-boot.py', 'linux']):
            with self.assertRaisesRegex(SystemExit, 'OP13_NM_PROFILE'):
                boot.main()
            os.environ.update(OP13_NM_PROFILE=UUID, OP13_HOST_IFACE='usb0')
            with patch('sys.stderr'), self.assertRaises(SystemExit):
                boot.main()
        self.cmd.assert_not_called()

    def test_no_reboot_without_an_explicit_serial(self):
        with patch.object(boot.sys, 'argv', ['op13-boot.py', 'fastboot']):
            for value in ('', 'invalid serial', 'serial/with/slash'):
                os.environ['PHONE_SERIAL'] = value
                with self.subTest(value=value), self.assertRaisesRegex(SystemExit, 'PHONE_SERIAL'):
                    boot.main()
        self.cmd.assert_not_called()

    def test_status_never_requests_a_reboot(self):
        with patch.object(boot.sys, 'argv', ['op13-boot.py', 'status']), \
                patch.object(boot, 'in_fastboot', return_value=True), \
                patch.object(boot, 'check_identity', return_value={}), \
                patch.object(boot, 'to_fastboot') as reboot, patch('builtins.print'):
            boot.main()
        reboot.assert_not_called()
        self.cmd.assert_not_called()

    def test_only_the_gadget_address_matches(self):
        for address, expected in ((boot.HOST_MAC.upper() + '\n', True),
                                  ('02:00:00:00:00:01', False)):
            with patch.object(Path, 'read_text', return_value=address):
                self.assertEqual(boot.gadget_present('usb0'), expected)
        with patch.object(Path, 'read_text', side_effect=FileNotFoundError):
            self.assertFalse(boot.gadget_present('usb0'))

    def test_hash_header_and_size_are_checked_before_use(self):
        path = self.root / 'synthetic.img'
        data = bytearray(64)
        data[:8] = b'ANDROID!'
        struct.pack_into('<I', data, 40, 4)
        path.write_bytes(data)
        digest = hashlib.sha256(data).hexdigest()
        with self.assertRaisesRegex(SystemExit, '96 MiB'):
            boot.checked_image(path, digest)
        with patch.object(boot, 'BOOT_SIZE', len(data)):
            self.assertEqual(boot.checked_image(path, digest), path.resolve())
            with self.assertRaisesRegex(SystemExit, 'hash mismatch'):
                boot.checked_image(path, '0' * 64)
            for offset in (0, 40):
                changed = data.copy()
                changed[offset] = 0
                path.write_bytes(changed)
                with self.assertRaisesRegex(SystemExit, 'Android v4'):
                    boot.checked_image(path, hashlib.sha256(changed).hexdigest())
        self.cmd.assert_not_called()

    def test_identity_requires_sun_unlocked_and_slot_a(self):
        good = {'product': 'sun', 'unlocked': 'yes', 'current-slot': 'a'}
        for key, value in (('product', 'other'), ('unlocked', 'no'), ('current-slot', 'b')):
            with patch.object(boot, 'getvar', side_effect={**good, key: value}.get):
                with self.assertRaisesRegex(SystemExit, 'Unexpected fastboot identity'):
                    boot.check_identity()
        self.cmd.assert_not_called()
