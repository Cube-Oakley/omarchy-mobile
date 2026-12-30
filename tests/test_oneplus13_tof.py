"""Reject corrupt/out-of-RAM firmware before touching the ToF bootloader."""
import importlib.util
from pathlib import Path
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('op13_tof', Path(__file__).resolve().parents[1] / 'devices/oneplus13/scripts/tof-identify.py')
tof = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tof)


def record(kind, address=0, payload=b''):
    body = bytes([len(payload)]) + address.to_bytes(2, 'big') + bytes([kind]) + payload
    return ':' + (body + bytes([-sum(body) & 255])).hex() + '\n'


def firmware(*data):
    return (record(4, payload=b'\x20\x00') + ''.join(data) + record(1)).encode()


class ToFTests(unittest.TestCase):
    def test_contiguous_ram_records(self):
        blob = firmware(record(0, 0, b'abc'), record(0, 3, b'def'))
        self.assertEqual(tof.firmware_records(blob), [(0, b'abc'), (3, b'def')])

    def test_checksum_rejected(self):
        blob = firmware(record(0, 0, b'abc')).replace(b'616263', b'616264')
        with self.assertRaises(ValueError):
            tof.firmware_records(blob)

    def test_overlap_rejected(self):
        with self.assertRaises(ValueError):
            tof.firmware_records(firmware(record(0, 0, b'abc'), record(0, 2, b'def')))

    def test_other_memory_rejected(self):
        blob = (record(4, payload=b'\x10\x00') + record(0, payload=b'abc') + record(1)).encode()
        with self.assertRaises(ValueError):
            tof.firmware_records(blob)

    def test_missing_eof_rejected(self):
        with self.assertRaises(ValueError):
            tof.firmware_records(firmware(record(0, payload=b'abc'))[:-12])

    def test_bootloader_error_and_corrupt_response_rejected(self):
        for responses in ([b'\x02\x00'], [b'\0\0', b'\0\0\0']):
            with patch.object(tof, 'write_register'), patch.object(tof, 'read_register', side_effect=responses):
                with self.assertRaises(OSError):
                    tof.boot_command(1, 0x14, b'\x29')

    def test_ranging_stops_on_application_error(self):
        with patch.object(tof, 'write_register') as write, patch.object(tof, 'read_register', side_effect=[bytes([0xc0, 3]), bytes([0x27])]):
            with self.assertRaises(OSError):
                tof.range_samples(1, 1)
            self.assertEqual(write.call_args_list[-2].args, (1, 0x41, 0x10, bytes([0xff])))
            self.assertEqual(write.call_args_list[-1].args, (1, 0x41, 0xe2, bytes([0])))

    def test_command_allowlist(self):
        with patch.object(tof, 'write_register') as write:
            with self.assertRaises(ValueError):
                tof.boot_command(1, 0x12)
            write.assert_not_called()


if __name__ == '__main__':
    unittest.main()
