"""Voice route failure recovery without a phone, DSP or real audio servers."""
import importlib.util
import fcntl
import multiprocessing
from pathlib import Path
import tempfile
import time
import unittest
from unittest.mock import patch

SOURCE = Path(__file__).resolve().parents[1] / 'devices/oneplus13/adapter/call-audio.py'
spec = importlib.util.spec_from_file_location('op13_voice', SOURCE)
voice = importlib.util.module_from_spec(spec)
spec.loader.exec_module(voice)


class Holder:
    stdout = None
    stopped = False

    def poll(self):
        return 0 if self.stopped else None

    def terminate(self):
        self.stopped = True

    kill = terminate

    def wait(self, timeout=None):
        return 0


def worker(root, failures, slow_restore=False):
    voice.RUN = Path(root)
    voice.SOCKET = voice.RUN / 'control.sock'
    voice.PARAMS = voice.RUN / 'params'
    voice.ECNS_MARKER = voice.RUN / 'ecns'
    # The DSP back ends' graph-less switches (aa96cfe) and the stock-shape
    # markers, private to the test as the rest.
    voice.DAIS = voice.RUN / 'dais'
    voice.DAIS.mkdir(exist_ok=True)
    for name in voice.GRAPHLESS:
        (voice.DAIS / name).write_text('-1')
    voice.STOCK_SHAPE_MARKER = voice.RUN / 'stock-shape'
    voice.SPEAKER_STOCK_SHAPE_MARKER = voice.RUN / 'stock-shape-speaker'
    voice.mixer = lambda name, value=None: '0'
    voice.audio_servers = lambda: []
    def restore(kinds):
        if slow_restore:
            (voice.RUN / 'restoring').touch()
            time.sleep(.25)
            (voice.RUN / 'restored').touch()
    voice.restore_servers = restore
    calls = 0

    def start(stereo):
        nonlocal calls
        assert stereo
        calls += 1
        if calls in failures:
            raise RuntimeError('simulated DSP graph rejection')
        return Holder()

    voice.start_holder = start
    voice.worker(True)


class VoiceRecoveryTests(unittest.TestCase):
    def test_stop_does_not_report_success_when_teardown_remains_locked(self):
        with tempfile.TemporaryDirectory() as root, patch.object(voice, 'RUN', Path(root)):
            with open(Path(root) / 'worker.lock', 'a') as held:
                fcntl.flock(held, fcntl.LOCK_EX | fcntl.LOCK_NB)
                with patch.object(voice, 'request', side_effect=FileNotFoundError), \
                        patch.object(voice.time, 'monotonic', side_effect=(0, 19)):
                    with self.assertRaisesRegex(TimeoutError, 'restoring audio'):
                        voice.stop_and_wait()

    def test_stop_waits_for_restoration_even_after_socket_disappears(self):
        for socket_gone in (False, True):
            with self.subTest(socket_gone=socket_gone), tempfile.TemporaryDirectory() as root:
                path = Path(root)
                (path / 'ecns').touch()
                (path / 'params').mkdir()
                for name in ('voice_vsid', 'voice_mute', 'voice_volume', 'voice_speaker'):
                    (path / 'params' / name).write_text('0')
                old_run, old_socket = voice.RUN, voice.SOCKET
                voice.RUN, voice.SOCKET = path, path / 'control.sock'
                proc = multiprocessing.get_context('fork').Process(target=worker, args=(root, set(), True))
                proc.start()
                try:
                    deadline = time.monotonic() + 3
                    while not voice.SOCKET.exists() and time.monotonic() < deadline:
                        time.sleep(.01)
                    self.assertTrue(voice.request('status')['ready'])
                    if socket_gone:
                        voice.request('stop')
                        while not (path / 'restoring').exists() and time.monotonic() < deadline:
                            time.sleep(.01)
                        self.assertFalse(voice.SOCKET.exists())
                    self.assertEqual(voice.stop_and_wait(), {'ok': True, 'ready': False})
                    self.assertTrue((path / 'restored').exists())
                    proc.join(3)
                    self.assertEqual(proc.exitcode, 0)
                finally:
                    if proc.is_alive(): proc.terminate(); proc.join(3)
                    voice.RUN, voice.SOCKET = old_run, old_socket

    def run_recovery(self, failures):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root)
            (path / 'ecns').touch()
            (path / 'params').mkdir()
            for name in ('voice_vsid', 'voice_mute', 'voice_volume', 'voice_speaker'):
                (path / 'params' / name).write_text('0')
            old_socket = voice.SOCKET
            voice.SOCKET = path / 'control.sock'
            proc = multiprocessing.get_context('fork').Process(target=worker, args=(root, failures))
            proc.start()
            try:
                deadline = time.monotonic() + 3
                while True:
                    try:
                        state = voice.request('status')
                        break
                    except (FileNotFoundError, ConnectionRefusedError):
                        if time.monotonic() > deadline:
                            self.fail('worker did not start')
                        time.sleep(.02)
                self.assertTrue(state['ready'])
                with self.assertRaisesRegex(RuntimeError, 'rejection'):
                    voice.request('speaker', 'on')
                if failures == {2}:
                    restored = voice.request('status')
                    self.assertTrue(restored['ready'])
                    self.assertFalse(restored['speaker'])
                    # A subsequent switch can still succeed after rollback.
                    self.assertTrue(voice.request('speaker', 'on')['speaker'])
                    voice.request('stop')
                proc.join(3)
                self.assertEqual(proc.exitcode, 0)
                self.assertFalse(voice.SOCKET.exists())
                self.assertTrue(all(p.read_text() == '0' for p in (path / 'params').iterdir()))
            finally:
                if proc.is_alive():
                    proc.terminate()
                    proc.join(3)
                voice.SOCKET = old_socket

    def test_failed_route_restores_previous_graph(self):
        self.run_recovery({2})

    def test_failed_rollback_releases_worker_and_parameters(self):
        self.run_recovery({2, 3})


if __name__ == '__main__':
    unittest.main()
