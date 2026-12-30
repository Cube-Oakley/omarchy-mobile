# SPDX-License-Identifier: MIT
"""Offline regression tests for the stock camera's processing and handoff checks."""
import hashlib
import importlib.util
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts' / 'camera-stock'


def load(name):
    spec = importlib.util.spec_from_file_location(name, SCRIPTS / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


check = load('aps_result_check')
with patch.dict(sys.modules, aps_result_check=check):
    controller = load('aps-session-control')


READY = 'APS_TIMING\tphoto-capture-ready\t100\n'
NIGHT = 'RawNightHDR_RGB_Run, nRet = 0\n'
AI = """APS_AIHD_SHOT
RAW beforeCapture=1
VaeEncoder execute time 1.1
Unet execute time 2
VaeDecoder execute time 1
Blender process
multiblend SD
faceNum:0, pedestrianNum:0, qrCodeNum:0, textNum:0
postSr execute time 1
AI SR process cost 10 ms
"""
BLEND = 'multiBlending process\nmultiBlending done\n'


class Processing(unittest.TestCase):
    def test_model_order_and_result_barrier(self):
        proof = check.check_processing(AI + READY, aihd=True, ready=True)
        self.assertIn('zero-region', proof[0])
        for invalid in (AI, READY + AI, AI.replace('Unet', 'VaeEncoder') + READY,
                        AI + READY + 'encoder init error\n'):
            with self.subTest(log=invalid), self.assertRaises(ValueError):
                check.check_processing(invalid, aihd=True, ready=True)

    def test_regions_require_completed_blend(self):
        region = AI.replace('textNum:0', 'textNum:1')
        with self.assertRaises(ValueError):
            check.check_processing(region + READY, aihd=True, ready=True)
        region = region.replace('postSr', BLEND + 'postSr')
        proof = check.check_processing(region + READY, aihd=True, ready=True)
        self.assertIn('region blending', proof[0])

    def test_pipelined_future_mark_does_not_change_previous_result(self):
        first = 'RAW beforeCapture=0\n' + READY
        processing = first + 'APS_AIHD_SHOT\nRAW beforeCapture=1\n'
        self.assertEqual([], check.check_processing(processing, aihd='marked', ready=True))
        with self.assertRaises(ValueError):
            check.check_processing(processing + READY, shots=2, aihd='marked', ready=True)
        self.assertEqual(1, len(check.check_processing(first + AI + READY, shots=2,
                                                      aihd='marked', ready=True)))

    def test_night_success_per_shot(self):
        check.check_processing((NIGHT + READY) * 2, night=True, ready=True, shots=2)
        for invalid in (NIGHT + READY * 2, (NIGHT + READY) * 2 + READY, NIGHT * 2):
            with self.subTest(log=invalid), self.assertRaises(ValueError):
                check.check_processing(invalid, night=True, ready=True, shots=2)

    def test_fatal_and_gpu_failures_take_precedence(self):
        for failure in ('Fatal signal 11', 'FORTIFY: failure', 'GSLDRM unscoped wait',
                        'IMPORT fatal:', 'Framebuffer not complete', 'unsubmitted timestamp'):
            with self.subTest(failure=failure), self.assertRaises(ValueError):
                check.check_processing(AI + READY + failure, aihd=True, ready=True, gpu=True)


class Session(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.base = Path(temp.name)
        self.output = self.base / 'result'
        self.output.mkdir()
        self.jpeg = self.output / 'output-1.jpg'
        self.refs = self.output / 'input-wrapper-refs.tsv'
        self.header = 'added\tstock_refs_after\tclosed\n'
        self.refs.write_text(self.header + '0\t0\t1\n')
        (self.base / 'process.log').write_text(NIGHT + READY)
        # The controller checks just the JPEG envelope. No real image data.
        self.jpeg.write_bytes(b'\xff\xd8\xff\xd9')

    def result(self):
        options = SimpleNamespace(mode='night', aihd=0)
        return controller.checked_result(options, self.base, 1, self.output)

    def test_result_requires_released_inputs(self):
        result = self.result()
        self.assertEqual(result['sha256'], hashlib.sha256(self.jpeg.read_bytes()).hexdigest())
        self.assertEqual(result['shot'], 1)
        for row in ('', '1\t0\t1\n', '0\t1\t1\n', '0\t0\t0\n'):
            self.refs.write_text(self.header + row)
            with self.subTest(row=row), self.assertRaises(RuntimeError):
                self.result()

    def test_invalid_or_linked_result_is_rejected(self):
        for data in (b'', b'xxxx', b'\xff\xd8'):
            self.jpeg.write_bytes(data)
            with self.subTest(data=data), self.assertRaises(ValueError):
                self.result()
        other = self.jpeg.rename(self.base / 'other')
        other.write_bytes(b'\xff\xd8\xff\xd9')
        self.jpeg.symlink_to(other)
        with self.assertRaises(ValueError):
            self.result()

    def test_session_marker_is_single_use_and_cannot_be_a_link(self):
        ready = self.base / 'capture-2'
        controller.publish(ready)
        controller.require_marker(ready)
        with self.assertRaises(ValueError):
            controller.publish(ready)
        alias = self.base / 'capture-3'
        alias.symlink_to(ready)
        with self.assertRaises(ValueError):
            controller.require_marker(alias)
        ready.write_bytes(b'version=0\n')
        with self.assertRaises(ValueError):
            controller.require_marker(ready)
