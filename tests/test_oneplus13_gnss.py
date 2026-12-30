"""LOC wire protocol and engine-lock lifecycle, without device coordinates."""
import importlib.util
from pathlib import Path
import socket
import struct
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("op13_gnss", Path(__file__).resolve().parents[1] / "devices/oneplus13/adapter/gnss/op13-gnss.py")
gnss = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gnss)


class Modem:
    def __init__(self, lock=4, fail_start=False, indication_first=False):
        self.lock = lock
        self.fail_start = fail_start
        self.indication_first = indication_first
        self.queue = []
        self.commands = []
        self.closed = False

    def settimeout(self, _timeout):
        pass

    def sendto(self, data, _addr):
        _, txn, msg, _ = struct.unpack_from('<BHHH', data)
        fields = gnss.parse(data[7:])
        self.commands.append(msg)
        def packet(kind, body):
            return struct.pack('<BHHH', kind, txn, msg, len(body)) + body
        ack = packet(2, gnss.tlv(2, 'HH', 1 if msg == 0x22 and self.fail_start else 0,
                                 46 if msg == 0x22 and self.fail_start else 0))
        indications = []
        if msg == 0x3a:
            self.lock = struct.unpack('<I', fields[1])[0]
            indications = [packet(4, gnss.tlv(1, 'I', 0))]
        elif msg == 0x3b:
            indications = [packet(4, gnss.tlv(1, 'I', 0) + gnss.tlv(0x10, 'I', self.lock))]
        self.queue.extend(indications + [ack] if self.indication_first else [ack] + indications)

    def recvfrom(self, size):
        return self.recv(size), (1, 2)

    def recv(self, _size):
        if not self.queue:
            raise socket.timeout()
        return self.queue.pop(0)

    def close(self):
        self.closed = True


class LocTests(unittest.TestCase):
    def connect(self, modem):
        with patch.object(gnss.socket, 'socket', return_value=modem):
            return gnss.Loc((1, 2))

    def test_all_lock_preserves_remote_lock_then_restores(self):
        for first in (False, True):
            with self.subTest(indication_first=first):
                modem = Modem(indication_first=first)
                loc = self.connect(modem)
                self.assertEqual(modem.lock, 3)
                self.assertTrue(loc.started)
                loc.close()
                self.assertEqual(modem.lock, 4)
                self.assertTrue(modem.closed)
                self.assertIn(0x23, modem.commands)

    def test_mi_lock_temporarily_unlocked(self):
        modem = Modem(lock=2)
        loc = self.connect(modem)
        self.assertEqual(modem.lock, 1)
        loc.close()
        self.assertEqual(modem.lock, 2)

    def test_existing_local_access_is_unchanged(self):
        for lock in (1, 3):
            modem = Modem(lock=lock)
            loc = self.connect(modem)
            loc.close()
            self.assertEqual(modem.lock, lock)
            self.assertNotIn(0x3a, modem.commands)

    def test_failed_start_restores_original_lock(self):
        modem = Modem(fail_start=True)
        with self.assertRaises(OSError):
            self.connect(modem)
        self.assertEqual(modem.lock, 4)
        self.assertTrue(modem.closed)
        self.assertNotIn(0x23, modem.commands)

    def test_other_client_lock_change_is_preserved(self):
        modem = Modem()
        loc = self.connect(modem)
        modem.lock = 2
        loc.close()
        self.assertEqual(modem.lock, 2)


if __name__ == '__main__':
    unittest.main()
