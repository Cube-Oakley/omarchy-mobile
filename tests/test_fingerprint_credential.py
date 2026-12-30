"""Exercise the shared client's real credential-file code without a HAL."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest


SOURCE = Path(__file__).resolve().parents[1] / 'devices/pixel7pro/fingerprint/fp-client.c'


class CredentialFileTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory()
        source = SOURCE.read_text()
        # Compile the actual I/O section, isolating Bionic/Binder startup.
        section = source.split('#define STATE_DIR', 1)[1].split(
            '/* The secret gatekeeper holds:', 1)[0]
        section = '#define STATE_DIR' + section
        section = re.sub(r'^#define STATE_DIR.*$', '#define STATE_DIR "."', section, flags=re.M)
        section = re.sub(r'^#define LAB_HANDLE.*$', '#define LAB_HANDLE "./legacy"', section, flags=re.M)
        byte_type = re.search(r'struct bytes \{.*?\n\};', source, re.S)[0]
        harness = r'''
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static int *__errno(void) { return &errno; }
static void say(const char *s) { fprintf(stderr, "%s\n", s); }
'''
        harness += byte_type + '\n' + section
        harness += r'''
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "save")) {
        struct bytes handle = { .length = 256 };
        memset(handle.data, 0xa5, sizeof(handle.data));
        if (!save_credential("pin", 64, &handle)) return 2;
    } else {
        load_credential();
    }
    printf("%s %d %d\n", credential_kind, credential_length, credential_handle.length);
    return 0;
}
'''
        base = Path(cls.build.name)
        (base / 'probe.c').write_text(harness)
        cls.program = base / 'probe'
        subprocess.run(['cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                        str(base / 'probe.c'), '-o', str(cls.program)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def setUp(self):
        self.files = tempfile.TemporaryDirectory()
        self.root = Path(self.files.name)

    def tearDown(self):
        self.files.cleanup()

    def run_client(self, *args):
        return subprocess.run([str(self.program), *args], cwd=self.root,
                              capture_output=True, text=True, timeout=3)

    def test_fresh_install_and_legacy_migration(self):
        result = self.run_client()
        self.assertEqual((result.returncode, result.stdout), (0, 'none 0 -1\n'))
        (self.root / 'legacy').write_bytes(b'legacy-handle')
        result = self.run_client()
        self.assertEqual((result.returncode, result.stdout), (0, 'none 0 13\n'))

    def test_valid_credential_kinds(self):
        for kind, length in [('none', 0), ('pin', 4), ('pin', 64), ('password', 0)]:
            with self.subTest(kind=kind, length=length):
                (self.root / 'credential').write_text(f'{kind} {length} 0123456789abcdef\n')
                result = self.run_client()
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, f'{kind} {length} 8\n')

    def test_corruption_never_falls_back_to_unprotected_legacy(self):
        (self.root / 'legacy').write_bytes(b'valid-old-handle')
        invalid = [b'', b'pin', b'pin 6', b'pin 6 zz', b'pin 6 abc', b'other 0 ab',
                   b'pin 0 ab', b'pin 65 ab', b'pin nonsense ab', b'none 6 ab',
                   b'password 6 ab', b'pin 6 ab trailing', b'none 0 ab\0pin 6 cd',
                   b'pin 6 ' + b'ab' * 257, b'pin 6 ' + b'a' * 1000]
        for data in invalid:
            with self.subTest(data=data[:30]):
                (self.root / 'credential').write_bytes(data)
                result = self.run_client()
                self.assertEqual(result.returncode, 1)
                self.assertEqual(result.stdout, '')
                self.assertIn('refusing', result.stderr)

    def test_read_failure_never_falls_back(self):
        (self.root / 'legacy').write_bytes(b'valid-old-handle')
        (self.root / 'credential').mkdir()
        result = self.run_client()
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, '')

    def test_credential_symlink_never_falls_back(self):
        (self.root / 'legacy').write_bytes(b'valid-old-handle')
        (self.root / 'credential').symlink_to('missing')
        result = self.run_client()
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, '')

    def test_corrupt_legacy_handle_is_rejected(self):
        for data in (b'', b'a' * 257):
            (self.root / 'legacy').write_bytes(data)
            self.assertEqual(self.run_client().returncode, 1)

    def test_atomic_save_round_trip(self):
        result = self.run_client('save')
        self.assertEqual((result.returncode, result.stdout), (0, 'pin 64 256\n'))
        self.assertEqual(self.run_client().stdout, 'pin 64 256\n')
        self.assertEqual((self.root / 'credential').stat().st_mode & 0o777, 0o600)
        self.assertFalse((self.root / 'credential.new').exists())


if __name__ == '__main__':
    unittest.main()
