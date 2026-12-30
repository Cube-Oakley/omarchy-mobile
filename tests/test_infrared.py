import importlib.util
from pathlib import Path
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1] / 'overlay/mobile'


def load():
    spec = importlib.util.spec_from_file_location('infrared', ROOT / 'infrared.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def decode_pulse_distance(timings, leader):
    """Bits back out of NEC/Samsung timings (LSB first per byte)."""
    assert timings[:2] == leader
    bits = []
    for n in range(2, len(timings) - 1, 2):
        bits.append(1 if timings[n + 1] > 1000 else 0)
    value = 0
    for n, bit in enumerate(bits):
        value |= bit << n
    return len(bits), value


class InfraredTests(unittest.TestCase):
    def test_nec_matches_the_well_known_lg_power_code(self):
        ir = load()
        # LG's power is 0x20DF10EF as remotes list it (MSB first per byte).
        count, value = decode_pulse_distance(ir.nec(0x04, 0x08), [9000, 4500])
        self.assertEqual(count, 32)
        msb_first = int(''.join(f'{(value >> (8 * b)) & 0xFF:08b}'[::-1] for b in range(4)), 2)
        self.assertEqual(msb_first, 0x20DF10EF)

    def test_samsung_repeats_the_address_and_has_a_short_leader(self):
        ir = load()
        count, value = decode_pulse_distance(ir.samsung(0x07, 0x02), [4500, 4500])
        self.assertEqual(count, 32)
        self.assertEqual(value & 0xFFFF, 0x0707)
        self.assertEqual((value >> 16) & 0xFF, 0x02)
        self.assertEqual(value >> 24, 0xFD)

    def test_sony_sends_three_frames_45_ms_apart(self):
        ir = load()
        timings = ir.sony(1, 21)
        frame = 1 + 2 * 12
        self.assertEqual(len(timings), 3 * frame + 2)
        self.assertEqual(sum(timings[:frame + 1]), 45000)
        self.assertEqual(timings[0], 2400)
        # power is 21 = 0b0010101: first command bit 1 (1.2 ms mark)
        self.assertEqual(timings[2], 1200)

    def test_rc5_is_manchester_and_starts_and_ends_with_a_mark(self):
        ir = load()
        timings = ir.rc5(0, 12)
        self.assertEqual(len(timings) % 2, 1)
        self.assertEqual(sum(timings) % 889, 0)
        self.assertTrue(all(t in (889, 1778) for t in timings))
        # 14 bits of 1.778 ms, less the leading space of the first 1
        self.assertLessEqual(sum(timings), 14 * 1778 - 889)

    def test_every_remote_button_encodes(self):
        ir = load()
        for _name, protocol, address, buttons in ir.REMOTES.values():
            for command in buttons.values():
                timings = ir.ENCODERS[protocol](address, command)
                self.assertEqual(len(timings) % 2, 1)
                self.assertTrue(all(t > 0 for t in timings))

    def test_send_without_a_transmitter_says_so(self):
        ir = load()
        with mock.patch.object(ir, 'available', return_value=False):
            ok, message = ir.transmit('nec', 4, 8)
        self.assertFalse(ok)
        self.assertIn('no infrared', message)

    def test_send_writes_pulses_and_spaces_for_ir_ctl(self):
        ir = load()
        seen = {}

        def run(args, **kwargs):
            path = next(a for a in args if a.startswith('--send=')).split('=', 1)[1]
            seen['lines'] = Path(path).read_text().splitlines()
            seen['args'] = args
            return mock.Mock(returncode=0, stderr='')

        with mock.patch.object(ir, 'available', return_value=True), \
                mock.patch.object(ir.subprocess, 'run', side_effect=run):
            ok, _ = ir.transmit('samsung', 7, 2)
        self.assertTrue(ok)
        self.assertEqual(seen['lines'][:2], ['pulse 4500', 'space 4500'])
        self.assertTrue(seen['lines'][-1].startswith('pulse'))
        self.assertIn('--carrier=38000', seen['args'])


if __name__ == '__main__':
    unittest.main()
