#!/usr/bin/env python3
"""Exercise bounds rejection and calibration preservation without stock assets."""
import importlib.util
from pathlib import Path
import struct
import tempfile
import unittest
import zlib
from collections import defaultdict
spec = importlib.util.spec_from_file_location('voice_bundle', Path(__file__).with_name('voice-bundle.py'))
v = importlib.util.module_from_spec(spec)
spec.loader.exec_module(v)

class VoiceBundleTests(unittest.TestCase):
    def test_array_bounds(self):
        for pid in (v.SG, v.CONTAINER, v.MODULES, v.PROPS, v.CONNECT, v.CONTROL, v.VOICE):
            for data in (b'', v.words(4097), v.words(1), v.words(0, 99)):
                with self.subTest(pid=pid, data=data), self.assertRaises(ValueError):
                    v.records(pid, data)
        with self.assertRaises(ValueError):
            v.records(v.SG, v.words(1, 100, 1, 55, 0xfffffffc))
        with self.assertRaises(ValueError):
            v.records(v.SG, v.words(1, 100, 1, 55, 3) + b'abc')
        with self.assertRaises(ValueError):
            v.records(v.MODULES, v.words(1, 100, 200, 0xffffffff))

    def test_known_arrays(self):
        entries = {
            v.SG: v.words(100, 1, 20, 4, 1),
            v.CONTAINER: v.words(200, 0),
            v.MODULES: v.words(100, 200, 1, 300, 400),
            v.PROPS: v.words(400, 0),
            v.VOICE: v.words(100, 0),
            v.CONNECT: v.words(400, 1, 401, 2),
            v.CONTROL: v.ctrl(400, 0x80000000, 401, 0x80000001),
        }
        for pid, entry in entries.items():
            self.assertEqual(v.records(pid, v.words(1) + entry), [entry])
            for end in range(len(entry)):
                with self.assertRaises(ValueError):
                    v.records(pid, v.words(1) + entry[:end])

    def test_conflicting_shared_container(self):
        self.assertEqual(v.unique([b'a', b'a']), [b'a'])
        with self.assertRaises(ValueError):
            v.unique([v.words(1, 2), v.words(1, 3)], lambda x: v.u32(x, 0))

    def test_echo_splitter_preserves_formatted_rx_boundary(self):
        arrays = defaultdict(list)
        arrays[v.MODULES] = [v.words(0xB00001BC, 200, 1, 0x07001015, 0x4432)]
        modules = {0x4432: 0x07001015}
        setup = []
        dump = (arrays, modules, [], setup, {})
        v.add_echo_splitter(dump)
        self.assertEqual(v.u32(arrays[v.MODULES][0], 8), 2)
        self.assertEqual(modules[0x4614], 0x07001011)
        self.assertEqual(arrays[v.CONNECT], [v.words(0x4432, 1, 0x4614, 2)])
        self.assertEqual(arrays[v.PROPS], [v.words(0x4614, 1, 0x08001015, 8, 1, 2)])
        self.assertEqual(setup, [(0x4614, v.param(0x4614, 0x0800103C, v.words(1, 3, 0)))])
        with self.assertRaises(ValueError):
            v.add_echo_splitter(dump)

    def test_echo_connection_deferred_until_peer_exists(self):
        arrays = defaultdict(list)
        dump = (arrays, {0x4614: 0x07001011}, [], [], {})
        echo = v.words(0x4614, 3, 0x4448, 4)
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory) / 'rx.bin'
            v.write_bundle(out, 4, 0, (100,), dump, [], [echo])
            blob = out.read_bytes()
            h = v.HEADER.unpack_from(blob)
            self.assertEqual(h[5:8], (0, 0, 0))
            self.assertEqual(blob[56:], v.array_param(1, v.CONNECT, [echo]))

    def rx_fixture(self, speaker=False):
        sg = 0xB0000042 if speaker else 0xB0000044
        first, last = (0x41BD, 0x41C7) if speaker else (0x43F6, 0x41DC)
        core = (defaultdict(list, {
            v.SG: [v.words(0xB0000041, 0), v.words(0xB00001BC, 0)],
            v.CONNECT: [v.words(0x41B8, 1, 0x4432, 2)]}),
            {0x41B8: 1, 0x4432: 0x07001015}, [(0xB0000041, b'corecal')], [], {'same': 'core'})
        device = (defaultdict(list, {
            v.SG: [v.words(sg, 0)], v.CONNECT: [v.words(first, 1, last, 2)]}),
            {first: 0x10001132, last: 0x0700101A}, [(sg, b'devicecal')], [], {'same': 'device'})
        return core, device, first, last

    def test_rx_processing_splices_chain_and_preserves_calibration(self):
        for speaker in (False, True):
            core, device, first, last = self.rx_fixture(speaker)
            merged = v.add_rx_postprocess(core, device, speaker)
            self.assertCountEqual(merged[0][v.CONNECT], [
                v.words(0x41B8, 1, first, 2), v.words(first, 1, last, 2),
                v.words(last, 1, 0x4432, 2)])
            self.assertEqual(merged[2], core[2] + device[2])
            self.assertEqual(merged[4], {'same': 'core', 'rx-device/same': 'device'})
            self.assertEqual(core[0][v.CONNECT], [v.words(0x41B8, 1, 0x4432, 2)])
            self.assertEqual(set(merged[1]), set(core[1]) | set(device[1]))

    def test_rx_processing_rejects_mismatched_or_ambiguous_graphs(self):
        for problem in ('wrong_profile', 'wrong_module', 'duplicate_edge',
                        'absent_edge', 'bypass', 'overlap', 'input_edge', 'container'):
            with self.subTest(problem=problem):
                core, device, first, last = self.rx_fixture()
                if problem == 'wrong_module': device[1][first] = 123
                if problem == 'duplicate_edge': core[0][v.CONNECT] *= 2
                if problem == 'absent_edge': core[0][v.CONNECT].clear()
                if problem == 'bypass': core[0][v.CONNECT].append(v.words(0x41B8, 1, 99, 2))
                if problem == 'overlap': device[1][0x41B8] = 1
                if problem == 'input_edge': device[0][v.CONNECT].append(v.words(last, 1, first, 2))
                if problem == 'container':
                    core[0][v.CONTAINER] = [v.words(200, 0)]
                    device[0][v.CONTAINER] = [v.words(200, 1)]
                with self.assertRaises(ValueError):
                    v.add_rx_postprocess(core, device, problem == 'wrong_profile')

    def test_calibrated_tx_boundary_is_explicit_and_restricted(self):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory) / 'tx.bin'
            dump = (defaultdict(list), {0x4423: 0x0700105A}, [], [], {})
            v.write_bundle(out, 5, 1, (100,), dump, [], tx_input=0x4423)
            header = v.HEADER.unpack_from(out.read_bytes())
            self.assertEqual((header[1], header[10]), (2, 0x4423))
            for direction, boundary in ((0, 0x4423), (1, 0x4448), (1, 0x1234)):
                with self.assertRaises(ValueError):
                    v.write_bundle(out, 5, direction, (100,), dump, [], tx_input=boundary)

    def test_tx_boundaries_match_their_module_types(self):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory) / 'tx.bin'
            for boundary, module in ((0x4448, 0x0700105A), (0x4423, 0x0700105A),
                                     (0x47B8, 0x0700101A), (0x42E0, 0x07001041),
                                     (v.NO_JOIN, None)):
                with self.subTest(boundary=boundary):
                    modules = {} if module is None else {boundary: module}
                    dump = (defaultdict(list), modules, [], [], {})
                    v.write_bundle(out, 5, 1, (100,), dump, [], tx_input=boundary)
                    self.assertEqual(v.HEADER.unpack_from(out.read_bytes())[10], boundary)
                    if module is not None:
                        modules[boundary] ^= 1
                        with self.assertRaises(ValueError):
                            v.write_bundle(out, 5, 1, (100,), dump, [], tx_input=boundary)

    def test_bundle_preserves_independent_calibrations(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for sg, iid in ((100, 400), (101, 401)):
                records = {v.SG: v.words(sg, 0), v.CONTAINER: v.words(200, 0),
                           v.MODULES: v.words(sg, 200, 1, 300, iid),
                           v.PROPS: v.words(iid, 0)}
                for pid, entry in records.items():
                    (root / f'sg-{sg:08x}-00000000-00000001-{pid:08x}.bin').write_bytes(v.words(1) + entry)
                (root / f'pcal-{sg:08x}-00000000-00000004-{v.CAL_TABLE:08x}.bin').write_bytes(v.words(sg, 0x1234))
            dump = v.read_dump(root, (100, 101))
            out = root / 'result.bin'
            v.write_bundle(out, 4, 0, (100, 101), dump, [])
            blob = out.read_bytes()
            h = v.HEADER.unpack_from(blob)
            self.assertEqual(h[:6], (b'ARVOICE1', 1, 4, 0, 2, h[5]))
            self.assertEqual(h[9], zlib.crc32(blob[48:]))
            cal = blob[48 + 8 + h[5]:48 + 8 + h[5] + h[6]]
            self.assertEqual(cal, v.param(4, v.CAL_TABLE, v.words(100, 0x1234)) +
                             v.param(4, v.CAL_TABLE, v.words(101, 0x1234)))
            (root / f'pcal-{101:08x}-00000000-00000004-{v.CAL_TABLE:08x}.bin').unlink()
            with self.assertRaises(ValueError):
                v.read_dump(root, (100, 101))

if __name__ == '__main__':
    unittest.main()
