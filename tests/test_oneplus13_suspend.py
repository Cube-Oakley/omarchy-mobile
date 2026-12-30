import importlib.util
import json
from pathlib import Path
import tempfile
import time
import unittest
from unittest import mock

SOURCE = Path(__file__).resolve().parents[1] / 'devices/oneplus13/adapter/suspend.py'


def load():
    spec = importlib.util.spec_from_file_location('op13_suspend', SOURCE)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class Clock:
    """Wall time that sleeps advance: a suspend takes its seconds."""

    def __init__(self, now):
        self.now = now

    def time(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


class MinuteTickTests(unittest.TestCase):
    def setUp(self):
        self.suspend = load()
        self.dir = tempfile.TemporaryDirectory()
        self.tick = Path(self.dir.name) / 'tick'
        self.clock = Clock(1_000_000_030.0)  # 30 s past a minute
        self.screen = 'ambient'
        self.wakes = []  # what each sleep returns after its alarm ('alarm' if empty)
        patches = [
            mock.patch.object(self.suspend.time, 'time', self.clock.time),
            mock.patch.object(self.suspend.time, 'sleep', self.clock.sleep),
            mock.patch.object(self.suspend, 'screen_state', lambda: self.screen),
            mock.patch.object(self.suspend, 'panel_holds', lambda: True),
            mock.patch.object(self.suspend, 'sleep', self.fake_sleep),
            mock.patch.object(self.suspend, 'wait_redraw', lambda before: (0.2, 0.5)),
            mock.patch.object(self.suspend, 'irq_counts', lambda: {}),
        ]
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)

    def tearDown(self):
        self.dir.cleanup()

    def fake_sleep(self, seconds):
        woke = self.wakes.pop(0) if self.wakes else 'alarm'
        slept = seconds if woke == 'alarm' else 3
        self.clock.now += slept
        return {'slept': slept, 'woke': woke}

    def test_seconds_to_minute(self):
        self.assertEqual(self.suspend.seconds_to_minute(60 * 100 + 30), 31)
        self.assertEqual(self.suspend.seconds_to_minute(60 * 100 + 58), 63)

    def test_ticks_each_minute_until_the_end(self):
        result = self.suspend.sleep_loop(200, str(self.tick))
        # 31 s to the first minute, then two more; the end comes 200 s on.
        self.assertEqual(result['minute_ticks'], 3)
        self.assertEqual(result['woke'], 'alarm')
        self.assertTrue(self.tick.read_text().strip().isdigit())

    def test_an_aborted_suspend_is_tried_again(self):
        busy = {'slept': 0.2, 'woke': 'error', 'error': '[Errno 16] Device or resource busy'}
        calls = []

        def sleep(seconds):
            calls.append(seconds)
            if len(calls) == 1:
                return dict(busy)
            return self.fake_sleep(seconds) if len(calls) < 3 else {'slept': 3, 'woke': 'power-key'}
        with mock.patch.object(self.suspend, 'sleep', sleep):
            result = self.suspend.sleep_loop(0, str(self.tick))
        self.assertEqual(len(calls), 3)
        self.assertEqual(result['woke'], 'power-key')
        self.assertEqual(result['minute_ticks'], 1)

    def test_another_wake_ends_the_call(self):
        self.wakes = ['alarm', 'power-key']
        result = self.suspend.sleep_loop(0, str(self.tick))
        self.assertEqual(result['minute_ticks'], 1)
        self.assertEqual(result['woke'], 'power-key')

    def test_a_wifi_firmware_crash_ends_the_call(self):
        with mock.patch.object(self.suspend, 'wifi_dead', lambda: True):
            result = self.suspend.sleep_loop(0, str(self.tick))
        self.assertEqual(result['woke'], 'alarm')
        self.assertEqual(result['minute_ticks'], 0)

    def test_a_lit_screen_ends_the_call(self):
        def lit_after_tick(seconds):
            result = self.fake_sleep(seconds)
            self.screen = 'on'
            return result
        with mock.patch.object(self.suspend, 'sleep', lit_after_tick):
            result = self.suspend.sleep_loop(0, str(self.tick))
        self.assertEqual(result['minute_ticks'], 1)


class DarkUnderClockTests(unittest.TestCase):
    """Face down or in a pocket the clock goes dark: its sensors are let go
    through the sleep (their samples ended every suspend at once, October 20)
    and come back each minute for a moment, so a pick-up brings it back."""

    def setUp(self):
        self.suspend = load()
        self.dir = tempfile.TemporaryDirectory()
        self.run_dir = Path(self.dir.name)
        (self.run_dir / 'omarchy-mobile').mkdir()
        self.clock = Clock(1_000_000_000.0)
        self.screen = 'off'
        self.monitors = False
        self.looked = []
        patches = [
            mock.patch.dict(self.suspend.os.environ, {'XDG_RUNTIME_DIR': str(self.run_dir)}),
            mock.patch.object(self.suspend.time, 'time', self.clock.time),
            mock.patch.object(self.suspend.time, 'monotonic', self.clock.time),
            mock.patch.object(self.suspend.time, 'sleep', self.clock.sleep),
            mock.patch.object(self.suspend, 'screen_state', lambda: self.screen),
            mock.patch.object(self.suspend, 'sleep', self.fake_sleep),
            mock.patch.object(self.suspend, 'sensor_clients', lambda: self.monitors),
            mock.patch.object(self.suspend, 'MOTION', self.run_dir / 'motion.json'),
        ]
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)
        (self.run_dir / 'omarchy-mobile-ambient-asleep').write_text('')

    def motion(self, moving):
        (self.run_dir / 'motion.json').write_text(json.dumps({'moving': moving, 'since': 1.0}))

    def tearDown(self):
        self.dir.cleanup()

    @property
    def paused(self):
        return (self.run_dir / 'omarchy-mobile-sensors-paused').exists()

    def fake_sleep(self, seconds):
        self.looked.append(self.paused)
        self.clock.now += seconds
        return {'slept': seconds, 'woke': 'alarm'}

    def test_paused_through_each_sleep_with_a_look_each_minute(self):
        self.suspend.pause_sensors(True)  # as main() does first
        result = self.suspend.sleep_loop(200)
        self.assertEqual(result['woke'], 'alarm')
        # A look at 60, 120 and 180 s, every sleep with the sensors let go.
        self.assertEqual(result['pickup_looks'], 3)
        self.assertTrue(all(self.looked))

    def test_a_pickup_seen_in_a_look_ends_the_call(self):
        def wake_clock(seconds):
            if not self.paused:
                self.screen = 'ambient'
        with mock.patch.object(self.suspend.time, 'sleep', lambda s: (wake_clock(s), self.clock.sleep(s))):
            result = self.suspend.sleep_loop(0)
        self.assertEqual(result['woke'], 'pickup')
        self.assertEqual(result['pickup_looks'], 1)
        self.assertFalse(self.paused)

    def test_lying_still_it_does_not_look(self):
        self.motion(False)
        result = self.suspend.sleep_loop(200)
        self.assertNotIn('pickup_looks', result)

    def test_moving_it_looks_each_minute(self):
        # In a pocket on a walk: it may come out while it keeps moving.
        self.motion(True)
        result = self.suspend.sleep_loop(200)
        self.assertEqual(result['pickup_looks'], 3)

    def test_a_move_looks_at_once(self):
        self.motion(False)
        def moved(seconds):
            # Picked up: still again before anyone looks.
            self.motion(False)
            return {'slept': seconds, 'woke': 'motion', 'moved': True}
        with mock.patch.object(self.suspend, 'sleep', moved):
            result = self.suspend.sleep_loop(0)
        self.assertEqual(result['woke'], 'motion')
        self.assertEqual(result['pickup_looks'], 1)

    def test_no_looks_when_the_clock_is_not_dark(self):
        (self.run_dir / 'omarchy-mobile-ambient-asleep').unlink()
        result = self.suspend.sleep_loop(200)
        self.assertNotIn('pickup_looks', result)

    def test_no_settle_without_sensor_clients(self):
        start = self.clock.now
        self.suspend.pause_sensors(True)
        self.assertTrue(self.paused)
        self.assertEqual(self.clock.now, start)
        self.monitors = True
        self.suspend.pause_sensors(True)
        self.assertGreater(self.clock.now, start)


class PushTests(unittest.TestCase):
    """Android's connections ride mobile data through a sleep."""

    def setUp(self):
        self.suspend = load()
        self.dir = tempfile.TemporaryDirectory()
        self.clock = Clock(1_000_000_030.0)
        self.calls = []
        self.route = 'wlp1s0'
        self.packets = 100
        patches = [
            mock.patch.object(self.suspend, 'WIFI_SLEPT', Path(self.dir.name) / 'wifi-slept'),
            mock.patch.object(self.suspend.time, 'time', self.clock.time),
            mock.patch.object(self.suspend.time, 'sleep', self.clock.sleep),
            mock.patch.object(self.suspend.time, 'monotonic', self.clock.time),
            mock.patch.object(self.suspend, 'run', self.fake_run),
            mock.patch.object(self.suspend, 'uplink', lambda: self.route),
            mock.patch.object(self.suspend, 'hotspot_on', lambda: False),
            mock.patch.object(self.suspend, 'android_pid', lambda: '4242'),
            mock.patch.object(self.suspend, 'data_packets', lambda: self.packets),
            mock.patch.object(self.suspend, 'screen_state', lambda: 'off'),
        ]
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)

    def tearDown(self):
        self.dir.cleanup()

    def fake_run(self, *args, timeout=15):
        self.calls.append(args)
        if args[:3] == ('nmcli', 'radio', 'wifi'):
            self.route = 'qmapmux0.0' if args[3] == 'off' else 'wlp1s0'
        if args[:6] == ('ip', '-4', 'route', 'show', 'default', 'dev'):
            return 'default via 192.0.0.1 proto static metric 20700' if self.data_up else ''
        return ''

    data_up = True

    def test_wifi_stays_on_and_only_android_moves(self):
        self.assertTrue(self.suspend.wifi_off())
        self.assertEqual(self.route, 'wlp1s0')  # the phone itself stays on Wi-Fi
        self.assertNotIn(('nmcli', 'radio', 'wifi', 'off'), self.calls)
        self.assertIn(('ip', 'route', 'replace', 'default', 'via', '192.0.0.1', 'dev', 'qmapmux0.0',
                       'table', '7701'), self.calls)
        self.assertIn(('ip', 'rule', 'add', 'from', '192.168.240.0/24', 'lookup', '7701',
                       'priority', '7701'), self.calls)
        moved = []
        with mock.patch.object(self.suspend, 'move_android', lambda pid: moved.append(pid) or 'moved'):
            self.assertTrue(self.suspend.wifi_on())
        self.assertEqual(moved, ['4242'])
        self.assertEqual(self.calls[-1], ('ip', 'route', 'flush', 'table', '7701'))
        self.assertNotIn(('nmcli', 'radio', 'wifi', 'on'), self.calls)
        self.assertFalse(self.suspend.wifi_on())  # nothing to undo

    def test_a_second_sleep_finds_android_on_data_already(self):
        self.assertTrue(self.suspend.wifi_off())
        before = len(self.calls)
        self.assertFalse(self.suspend.wifi_off())  # still routed: nothing to move
        self.assertEqual(len(self.calls), before)
        self.assertEqual(self.suspend.push_over_data(False), 'data')

    def test_without_mobile_data_nothing_moves(self):
        self.data_up = False
        self.assertFalse(self.suspend.wifi_off())
        self.assertFalse(self.suspend.wifi_on())

    def test_an_old_radio_off_comes_back_on(self):
        self.route = 'qmapmux0.0'
        self.suspend.WIFI_SLEPT.write_text('1000000000\n')
        with mock.patch.object(self.suspend, 'move_android', lambda pid: 'moved'):
            self.assertTrue(self.suspend.wifi_on())
        self.assertIn(('nmcli', 'radio', 'wifi', 'on'), self.calls)

    def test_a_user_turned_off_wifi_stays_off(self):
        self.route = 'qmapmux0.0'
        self.assertFalse(self.suspend.wifi_off())
        self.assertFalse(self.suspend.wifi_on())
        self.assertNotIn(('nmcli', 'radio', 'wifi', 'on'), self.calls)

    def test_connections_move_only_when_android_just_went(self):
        with mock.patch.object(self.suspend, 'move_android', lambda pid: 'moved'), \
                mock.patch.object(self.suspend, 'data_settle', lambda: None):
            self.assertEqual(self.suspend.push_over_data(True), 'moved')
            self.assertIsNone(self.suspend.push_over_data(False))  # on Wi-Fi, not moved
            self.route = 'qmapmux0.0'
            self.assertEqual(self.suspend.push_over_data(False), 'data')

    def test_keepalive_wakes_and_a_packet_reads_network(self):
        wakes = iter(['alarm', 'unknown'])

        def sleep(seconds):
            woke = next(wakes)
            if woke == 'unknown':
                self.packets += 3  # a push arrived over mobile data
            self.clock.now += seconds if woke == 'alarm' else 10
            return {'slept': seconds, 'woke': woke}
        with mock.patch.object(self.suspend, 'sleep', sleep), \
                mock.patch.object(self.suspend, 'push_ports', lambda pid: {'40000'}):
            result = self.suspend.sleep_loop(0, None, 'moved')
        self.assertEqual(result['woke'], 'network')
        self.assertEqual(result['push_keepalives'], 1)

    def test_no_push_connection_leaves_wifi_alone(self):
        with mock.patch.object(self.suspend, 'push_ports', lambda pid: set()), \
                mock.patch.object(self.suspend, 'check', lambda: None), \
                mock.patch.object(self.suspend, 'sleep_loop', lambda *a: {'woke': 'alarm', 'slept': 1}), \
                mock.patch.object(self.suspend.sys, 'argv', ['suspend', '--keep-dark', '--wake-after', '60']), \
                mock.patch('builtins.print'):
            self.suspend.main()
        self.assertNotIn(('nmcli', 'radio', 'wifi', 'off'), self.calls)

    def test_wifi_back_for_the_lit_screen_and_wifi_checks_only(self):
        due = self.suspend.wifi_back_due
        self.assertTrue(due({'woke': 'power-key'}))
        self.assertTrue(due({'woke': 'alarm'}))
        self.assertFalse(due({'woke': 'network'}))
        with mock.patch.dict(self.suspend.os.environ, {'OMARCHY_MOBILE_WAKE_PURPOSE': 'ambient'}):
            self.assertFalse(due({'woke': 'alarm'}))
        with mock.patch.dict(self.suspend.os.environ, {'OMARCHY_MOBILE_CHECK_NETWORK': 'data'}):
            self.assertFalse(due({'woke': 'alarm'}))


class RedrawTests(unittest.TestCase):
    def setUp(self):
        self.suspend = load()

    def test_interrupt_counts_by_name(self):
        with tempfile.NamedTemporaryFile('w', suffix='interrupts') as f:
            f.write('           CPU0       CPU1\n'
                    '184:         10          5     GICv3 332 Level     gpu-irq\n'
                    '208:          7          0     msm_mdss   0 Edge      msm-kms\n'
                    '220:          1          1     GICv3 505 Level     9a4000.i2c\n')
            f.flush()
            self.assertEqual(self.suspend.irq_counts(path=f.name), {'gpu-irq': 15, 'msm-kms': 7})

    def test_the_frame_counts_once_sent_after_drawing(self):
        # Resume shows the old frame (display interrupts, no GPU) first; then
        # the GPU draws the new minute; then the TE read pointer and frame done.
        # A second draw (the compositor after the clock) restarts the wait.
        clock = Clock(0.0)
        steps = iter([{'gpu-irq': 0, 'msm-kms': 3}, {'gpu-irq': 2, 'msm-kms': 3},
                      {'gpu-irq': 4, 'msm-kms': 4}, {'gpu-irq': 4, 'msm-kms': 5},
                      {'gpu-irq': 4, 'msm-kms': 6}, {'gpu-irq': 4, 'msm-kms': 6},
                      {'gpu-irq': 4, 'msm-kms': 6}, {'gpu-irq': 4, 'msm-kms': 6}])
        with mock.patch.object(self.suspend, 'irq_counts', lambda: next(steps)), \
                mock.patch.object(self.suspend.time, 'sleep', clock.sleep), \
                mock.patch.object(self.suspend.time, 'monotonic', clock.time):
            drawn, sent = self.suspend.wait_redraw({'gpu-irq': 0, 'msm-kms': 0})
        self.assertAlmostEqual(drawn, 0.15)
        self.assertGreaterEqual(sent - drawn, self.suspend.GPU_QUIET)

    def test_no_frame_gives_up(self):
        with mock.patch.object(self.suspend, 'irq_counts', lambda: {'gpu-irq': 0, 'msm-kms': 9}), \
                mock.patch.object(self.suspend, 'REDRAW_WAIT', 0.2):
            self.assertEqual(self.suspend.wait_redraw({'gpu-irq': 0, 'msm-kms': 0}), (None, None))


class WakeKindTests(unittest.TestCase):
    def test_handler_names(self):
        kind_of = load().kind_of
        # /sys/kernel/irq/N: actions, chip_name, name (kernel #163).
        self.assertEqual(kind_of('pm8xxx_rtc_alarm pmic_arb'), 'alarm')
        self.assertEqual(kind_of('pm8941_pwrkey pmic_arb'), 'power-key')
        self.assertIsNone(kind_of('sdam0 pmic_arb'))


class HandshakeTests(unittest.TestCase):
    """The kernel's wakeup_count handshake around each sleep."""

    def setUp(self):
        self.suspend = load()
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        power = Path(self.dir.name)
        for name, text in (('wakeup_count', '42\n'), ('mem_sleep', 's2idle [deep]'), ('state', 'mem'),
                           ('pm_wakeup_irq', '')):
            (power / name).write_text(text)
        self.power = power
        for patch in (mock.patch.object(self.suspend, 'POWER', power),
                      mock.patch.object(self.suspend, 'wifi_scanning', lambda: False)):
            patch.start()
            self.addCleanup(patch.stop)

    def counts(self, *steps):
        return mock.patch.object(self.suspend, 'wakeup_counts', side_effect=list(steps))

    def test_claimed_sleeps_and_names_an_unnamed_wake_by_its_source(self):
        with self.counts({'898000.serial': 5, 'alarmtimer': 1}, {'898000.serial': 7, 'alarmtimer': 1}):
            result = self.suspend.sleep(0)
        self.assertEqual((self.power / 'state').read_text(), 'mem')
        self.assertEqual(result['woke'], 'bluetooth')
        self.assertEqual(result['wakeups'], ['898000.serial'])

    def test_an_event_in_between_skips_the_sleep(self):
        (self.power / 'state').write_text('untouched')
        with self.counts({}, {'898000.serial': 1}), \
                mock.patch.object(self.suspend, 'claim_sleep', return_value='event'):
            result = self.suspend.sleep(0)
        self.assertEqual(result['woke'], 'event')
        self.assertEqual((self.power / 'state').read_text(), 'untouched')

    def test_a_source_held_on_sleeps_anyway_and_says_which(self):
        with self.counts({}, {}), mock.patch.object(self.suspend, 'claim_sleep', return_value='held'), \
                mock.patch.object(self.suspend, 'held_sources', return_value=['battery']):
            result = self.suspend.sleep(0)
        self.assertEqual((self.power / 'state').read_text(), 'mem')
        self.assertEqual(result['held_by'], ['battery'])

    def test_the_handshake_writes_the_count_back(self):
        self.assertEqual(self.suspend.claim_sleep(), 'claimed')
        self.assertEqual((self.power / 'wakeup_count').read_text(), '42')

    def test_an_unrecorded_wake_is_put_down_to_its_interrupt(self):
        irq_wake = self.suspend.irq_wake
        before = {'pmic_pwrkey': 80, 'ipcc_0': 1000, 'oneplus13-touch': 5}
        self.assertEqual(irq_wake(before, {'pmic_pwrkey': 81, 'ipcc_0': 1300, 'oneplus13-touch': 5})[0], 'power-key')
        kind, leads = irq_wake(before, {'pmic_pwrkey': 80, 'ipcc_0': 1300, 'oneplus13-touch': 6})
        self.assertIsNone(kind)
        self.assertEqual(leads, ['oneplus13-touch'])

    def test_a_wake_through_the_sensor_dsp_with_news_of_a_move(self):
        motion = Path(self.dir.name) / 'motion.json'
        irqs = iter([{'smp2p-adsp': 10}, {'smp2p-adsp': 12}, {'smp2p-adsp': 12}])
        def counts(names=None):
            value = next(irqs)
            return value if names is None else {n: value.get(n, 0) for n in names}
        # The service's news, from after the sleep began: picked up, and
        # still again already.
        motion.write_text('{"moving": false, "since": 1e12, "moved": 1e12}')
        with self.counts({}, {}), mock.patch.object(self.suspend, 'irq_counts', counts), \
                mock.patch.object(self.suspend, 'MOTION', motion):
            result = self.suspend.sleep(0)
        self.assertEqual(result['woke'], 'motion')
        self.assertTrue(result['moved'])

    def test_a_wake_as_it_came_to_rest_is_no_move(self):
        motion = Path(self.dir.name) / 'motion.json'
        irqs = iter([{'smp2p-adsp': 10}, {'smp2p-adsp': 12}, {'smp2p-adsp': 12}])
        def counts(names=None):
            value = next(irqs)
            return value if names is None else {n: value.get(n, 0) for n in names}
        motion.write_text('{"moving": false, "since": 1e12, "moved": 5.0}')
        with self.counts({}, {}), mock.patch.object(self.suspend, 'irq_counts', counts), \
                mock.patch.object(self.suspend, 'MOTION', motion):
            result = self.suspend.sleep(0)
        self.assertEqual(result['woke'], 'motion')
        self.assertNotIn('moved', result)

    def test_a_sleep_waits_for_a_wifi_scan_to_end(self):
        scans = iter([True, True, False])
        clock = Clock(100.0)
        with self.counts({}, {}), mock.patch.object(self.suspend, 'wifi_scanning', lambda: next(scans)), \
                mock.patch.object(self.suspend.time, 'monotonic', clock.time), \
                mock.patch.object(self.suspend.time, 'sleep', clock.sleep):
            result = self.suspend.sleep(0)
        self.assertEqual(result['scan_wait'], 0.5)
        self.assertEqual((self.power / 'state').read_text(), 'mem')

    def test_a_scan_that_runs_on_is_waited_for_only_so_long(self):
        clock = Clock(100.0)
        with mock.patch.object(self.suspend, 'wifi_scanning', lambda: True), \
                mock.patch.object(self.suspend.time, 'monotonic', clock.time), \
                mock.patch.object(self.suspend.time, 'sleep', clock.sleep):
            self.assertAlmostEqual(self.suspend.wait_scan(), self.suspend.SCAN_WAIT, delta=0.25)

    def test_risen_puts_the_busiest_first(self):
        self.assertEqual(self.suspend.risen({'a': 1, 'b': 1}, {'a': 2, 'b': 5, 'c': 1}), ['b', 'a', 'c'])


class CheckTests(unittest.TestCase):
    def setUp(self):
        self.suspend = load()

    def test_refuses_an_always_on_display_the_panel_cannot_hold(self):
        with mock.patch.object(self.suspend, 'read', lambda path, default='': {
                'mem_sleep': 's2idle [deep]', 'state': 'freeze mem'}.get(Path(path).name, default)), \
                mock.patch.object(self.suspend, 'kernel_build', lambda: 200), \
                mock.patch.object(self.suspend, 'charging', lambda: None), \
                mock.patch.object(self.suspend, 'screen_state', lambda: 'ambient'), \
                mock.patch.object(self.suspend, 'panel_holds', lambda: False), \
                mock.patch.object(self.suspend.os.path, 'exists', lambda path: False):
            self.assertIn('always-on', self.suspend.check())

    def regulators(self, states):
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        for n, (name, state) in enumerate(states):
            reg = Path(root.name) / f'regulator.{n}'
            reg.mkdir()
            (reg / 'name').write_text(name + '\n')
            (reg / 'state').write_text(state + '\n')
        return Path(root.name)

    def test_the_camera_block_powered_means_running(self):
        on = self.regulators([('vreg_l3g_1p2', 'enabled'), ('cam_cc_titan_top_gdsc', 'enabled')])
        off = self.regulators([('cam_cc_titan_top_gdsc', 'disabled'), ('vreg_l7m_2p8', 'enabled')])
        self.assertTrue(self.suspend.camera_running(on))
        self.assertFalse(self.suspend.camera_running(off))
        self.assertFalse(self.suspend.camera_running(self.regulators([])))

    def test_refuses_while_the_camera_runs_even_for_tests(self):
        with mock.patch.object(self.suspend, 'read', lambda path, default='': {
                'mem_sleep': 's2idle [deep]', 'state': 'freeze mem'}.get(Path(path).name, default)), \
                mock.patch.object(self.suspend, 'kernel_build', lambda: 200), \
                mock.patch.object(self.suspend, 'camera_running', lambda: True), \
                mock.patch.dict(self.suspend.os.environ, {'OP13_SUSPEND_ALLOW_CHARGING': '1'}):
            self.assertEqual(self.suspend.check(), 'the camera is running')


class WifiRecoverTests(unittest.TestCase):
    """The Wi-Fi firmware crashed asleep (October 20): the driver is reloaded
    in the background, and sleep waits for it."""

    def setUp(self):
        self.suspend = load()
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        script = Path(root.name) / 'wifi-recover.sh'
        script.write_text('#!/bin/sh\nsleep 1\n')
        script.chmod(0o755)
        self.gave_up = Path(root.name) / 'gave-up'
        for name, value in (('WIFI_RECOVER', script),
                            ('WIFI_RECOVER_LOCK', Path(root.name) / 'recover.lock'),
                            ('WIFI_RECOVER_GAVE_UP', self.gave_up)):
            patch = mock.patch.object(self.suspend, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def test_the_script_keeps_the_lock_until_it_is_done(self):
        self.assertFalse(self.suspend.wifi_recovering())
        self.assertEqual(self.suspend.recover_wifi(), 'reloading')
        self.assertTrue(self.suspend.wifi_recovering())
        self.assertEqual(self.suspend.recover_wifi(), 'reloading')  # one at a time
        deadline = time.monotonic() + 10
        while self.suspend.wifi_recovering() and time.monotonic() < deadline:
            time.sleep(0.1)
        self.assertFalse(self.suspend.wifi_recovering())

    def test_the_driver_state_reads_dead_while_saving_the_dump_and_after(self):
        for value, dead in (('', False), ('0', False), ('1', True), ('2', True)):
            with mock.patch.object(self.suspend, 'read', lambda path, default='': value):
                self.assertEqual(self.suspend.wifi_dead(), dead, value)

    def test_the_link_going_into_a_sleep(self):
        connected = ('Connected to 00:11:22:33:44:55 (on wlp1s0)\n\tSSID: Home\n'
                     '\tfreq: 5180\n\tsignal: -61 dBm\n\trx bitrate: 866.7 MBit/s')
        for out, link in ((connected, -61), ('Not connected.', 'none'), ('', None)):
            with mock.patch.object(self.suspend, 'run', lambda *args, **kw: out):
                self.assertEqual(self.suspend.wifi_link(), link)

    def test_no_reload_once_the_script_gave_up(self):
        self.gave_up.write_text('')
        self.assertEqual(self.suspend.recover_wifi(), 'off until a restart')
        self.assertFalse(self.suspend.wifi_recovering())

    def test_sleep_waits_for_the_reload_even_for_tests(self):
        self.suspend.recover_wifi()
        with mock.patch.object(self.suspend, 'read', lambda path, default='': {
                'mem_sleep': 's2idle [deep]', 'state': 'freeze mem'}.get(Path(path).name, default)), \
                mock.patch.object(self.suspend, 'kernel_build', lambda: 200), \
                mock.patch.object(self.suspend, 'camera_running', lambda: False), \
                mock.patch.dict(self.suspend.os.environ, {'OP13_SUSPEND_ALLOW_CHARGING': '1'}):
            self.assertEqual(self.suspend.check(), 'Wi-Fi is restarting after a firmware crash')


class WifiParkTests(unittest.TestCase):
    """Off a network the chip is parked (powered off, Wi-Fi blocked): no
    firmware through the sleeps, no boot on the wakes (October 20)."""

    def setUp(self):
        self.suspend = load()
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.root = Path(root.name)
        self.park = self.root / 'peach_park'
        self.park.write_text('N\n')
        self.nm = ('enabled', '30')
        self.hotspot = False
        self.blocks = []
        self.refuse = False
        self.connects = False
        self.saved = {'Home'}
        self.visible = set()
        real_write = Path.write_text
        test = self

        def write_text(path, text, *args, **kwargs):
            if path == test.park:
                if test.refuse and text == '1':
                    raise OSError(16, 'busy')
                text = {'1': 'Y\n', '0': 'N\n'}[text]
            return real_write(path, text, *args, **kwargs)
        patches = [
            mock.patch.object(self.suspend, 'WIFI_PARK', self.park),
            mock.patch.object(self.suspend, 'WIFI_PARKED', self.root / 'parked'),
            mock.patch.object(self.suspend, 'WIFI_OFF_NETWORK', self.root / 'off-network'),
            mock.patch.object(self.suspend, 'DARK_SINCE', self.root / 'dark-since'),
            mock.patch.object(self.suspend, 'WIFI_DEAD', self.root / 'dead'),
            mock.patch.object(self.suspend, 'hotspot_on', lambda: self.hotspot),
            mock.patch.object(self.suspend, 'nm_wifi_state', lambda: self.nm),
            mock.patch.object(self.suspend, 'wifi_block', self.blocks.append),
            mock.patch.object(self.suspend, 'wait_for', lambda check, seconds: self.connects),
            mock.patch.object(self.suspend, 'saved_ssids', lambda: self.saved),
            mock.patch.object(self.suspend, 'visible_ssids', lambda: self.visible),
            mock.patch.object(self.suspend, 'nm_last_scan', lambda: None),
            mock.patch.object(self.suspend.time, 'sleep', lambda s: None),
            mock.patch.object(Path, 'write_text', write_text),
        ]
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)

    def test_parks_after_two_minutes_off_a_network(self):
        self.assertIsNone(self.suspend.park_wifi('none', now=1000))
        self.assertIsNone(self.suspend.park_wifi('none', now=1060))
        self.assertEqual(self.suspend.park_wifi('none', now=1121), 'parked')
        self.assertTrue(self.suspend.wifi_parked())
        self.assertEqual(self.blocks, [True])
        self.assertEqual(self.suspend.park_record(), (1121.0, 'away'))

    def test_on_a_network_parks_after_fifteen_minutes_dark(self):
        # October 22: associated through sleep costs about 12 mA.
        self.assertIsNone(self.suspend.park_wifi(-60, now=1000))
        self.assertIsNone(self.suspend.park_wifi(-60, now=1000 + self.suspend.WIFI_IDLE_FOR - 1))
        self.assertEqual(self.suspend.park_wifi(-60, now=1000 + self.suspend.WIFI_IDLE_FOR), 'parked (idle)')
        self.assertEqual(self.suspend.park_record(), (1000.0 + self.suspend.WIFI_IDLE_FOR, 'idle'))
        # No timed looks for it, and the lit screen boots it.
        self.assertFalse(self.suspend.wifi_look_due(now=10 ** 6))
        with mock.patch.object(self.suspend, 'nm_wifi_wanted', lambda: True):
            self.assertTrue(self.suspend.wifi_back_ok())

    def test_idle_park_waits_for_a_new_dark_stretch(self):
        self.suspend.park_wifi(-60, now=1000)
        # The display hook removes the record as the screen lights.
        (self.root / 'dark-since').unlink()
        self.assertIsNone(self.suspend.park_wifi(-60, now=5000))
        self.assertFalse(self.suspend.wifi_parked())

    def test_no_idle_park_with_the_hotspot(self):
        self.hotspot = True
        self.suspend.park_wifi(-60, now=1000)
        self.assertIsNone(self.suspend.park_wifi(-60, now=1000 + self.suspend.WIFI_IDLE_FOR))

    def test_back_on_a_network_starts_the_count_again(self):
        self.suspend.park_wifi('none', now=1000)
        self.assertIsNone(self.suspend.park_wifi(-60, now=1100))
        self.assertIsNone(self.suspend.park_wifi('none', now=1200))
        self.assertFalse(self.suspend.wifi_parked())

    def test_never_with_the_hotspot_or_while_joining(self):
        for hotspot, nm in ((True, ('enabled', '30')), (True, ('disabled', '20')),
                            (False, ('enabled', '50'))):
            self.hotspot, self.nm = hotspot, nm
            self.suspend.park_wifi('none', now=1000)
            self.assertIsNone(self.suspend.park_wifi('none', now=2000))
        self.assertFalse(self.suspend.wifi_parked())

    def test_turned_off_parks_at_once_and_stays_until_turned_on(self):
        self.nm = ('disabled', '20')
        self.assertEqual(self.suspend.park_wifi('none', now=1000), 'parked (turned off)')
        self.assertEqual(self.suspend.park_record(), (1000.0, 'off'))
        self.assertFalse(self.suspend.wifi_look_due(now=1000 + 10 * self.suspend.WIFI_LOOK_EVERY))
        with mock.patch.object(self.suspend, 'nm_wifi_wanted', lambda: False):
            self.assertFalse(self.suspend.wifi_back_ok())
        # Turned on past the adapter (nmcli): the lit screen boots the chip.
        with mock.patch.object(self.suspend, 'nm_wifi_wanted', lambda: True):
            self.assertTrue(self.suspend.wifi_back_ok())

    def test_turned_off_while_parked_away_stays_parked(self):
        self.suspend.park_wifi('none', now=1000)
        self.suspend.park_wifi('none', now=2000)
        with mock.patch.object(self.suspend, 'nm_wifi_wanted', lambda: True):
            self.assertTrue(self.suspend.wifi_back_ok())
        with mock.patch.object(self.suspend, 'nm_wifi_wanted', lambda: False):
            self.assertFalse(self.suspend.wifi_back_ok())
        self.assertEqual(self.suspend.park_record(), (2000.0, 'off'))

    def test_a_refused_park_unblocks_again(self):
        self.refuse = True
        self.suspend.park_wifi('none', now=1000)
        self.assertEqual(self.suspend.park_wifi('none', now=2000), 'not parked')
        self.assertEqual(self.blocks, [True, False])

    def test_unpark_boots_and_unblocks(self):
        self.suspend.park_wifi('none', now=1000)
        self.suspend.park_wifi('none', now=2000)
        self.assertEqual(self.suspend.unpark_wifi(), 'unparked')
        self.assertFalse(self.suspend.wifi_parked())
        self.assertEqual(self.blocks, [True, False])
        self.assertFalse(self.suspend.WIFI_PARKED.exists())

    def test_a_look_joins_or_parks_again(self):
        self.suspend.park_wifi('none', now=1000)
        self.suspend.park_wifi('none', now=2000)
        self.assertTrue(self.suspend.wifi_look_due(now=2000 + self.suspend.WIFI_LOOK_EVERY))
        self.assertFalse(self.suspend.wifi_look_due(now=2000 + 100))
        self.assertEqual(self.suspend.look_for_wifi(), 'none in reach, parked')
        self.assertTrue(self.suspend.wifi_parked())
        self.connects = True  # joins only what the scan saw
        self.assertEqual(self.suspend.look_for_wifi(), 'none in reach, parked')
        self.visible = {'Cafe', 'Home'}
        self.assertEqual(self.suspend.look_for_wifi(), 'joined')
        self.assertFalse(self.suspend.wifi_parked())

    def test_no_look_without_a_saved_network(self):
        self.suspend.park_wifi('none', now=1000)
        self.suspend.park_wifi('none', now=2000)
        self.saved = set()
        self.assertEqual(self.suspend.look_for_wifi(), 'no saved network')
        self.assertTrue(self.suspend.wifi_parked())
        self.assertEqual(self.blocks, [True])


class KnownPlacesTests(unittest.TestCase):
    """Wi-Fi only at known places: towers learned on a saved network; away
    from them no looks and no Wi-Fi at the lit screen (October 21)."""

    # Synthetic serving cells on test PLMN 00101. The two NR sectors
    # share gNB 42, and the LTE cell is on eNB 73.
    NR = """[qrtr://0] Successfully got cell location info
5GNR ARFCN: '600000'
5GNR cell information
\tPLMN: '00101'
\tTracking Area Code: '1'
\tGlobal Cell ID: '172033'
\tPhysical Cell ID: '1'
"""
    LTE = """[qrtr://0] Successfully got cell location info
Intrafrequency LTE Info
\tUE In Idle: 'yes'
\tPLMN: '00101'
\tTracking Area Code: '2'
\tGlobal Cell ID: '18689'
\tCell [0]:
\t\tPhysical Cell ID: '2'
Interfrequency LTE Info
\tUE In Idle: 'yes'
"""

    def setUp(self):
        self.suspend = load()
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.root = Path(root.name)
        self.park = self.root / 'peach_park'
        self.park.write_text('Y\n')
        self.out = self.NR
        self.settings = {'known_places_only': True}
        patches = [
            mock.patch.object(self.suspend, 'WIFI_PARK', self.park),
            mock.patch.object(self.suspend, 'WIFI_PARKED', self.root / 'parked'),
            mock.patch.object(self.suspend, 'WIFI_SETTINGS', self.root / 'wifi.json'),
            mock.patch.object(self.suspend, 'WIFI_PLACES', self.root / 'places.json'),
            mock.patch.object(self.suspend, 'WIFI_PLACE_LOOK', self.root / 'place-look'),
            mock.patch.object(self.suspend, 'nm_wifi_wanted', lambda: True),
            mock.patch.object(self.suspend, 'run', lambda *a, **kw: self.out),
        ]
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)
        self.suspend.write_root_json(self.suspend.WIFI_SETTINGS, self.settings)
        self.suspend.WIFI_PARKED.write_text('1000 away\n')

    def test_towers_from_the_modem(self):
        # A 5G cell's gNB (the NCI without 12 cell bits): two cells of one
        # tower at home are one place.
        self.assertEqual(self.suspend.serving_sites(), {'00101:nr:42'})
        self.out = self.NR.replace('172033', '172034')
        self.assertEqual(self.suspend.serving_sites(), {'00101:nr:42'})
        self.out = self.LTE
        self.assertEqual(self.suspend.serving_sites(), {'00101:lte:73'})
        self.out = '[qrtr://0] Successfully got cell location info\n'
        self.assertIsNone(self.suspend.serving_sites())
        self.out = ''
        self.assertIsNone(self.suspend.serving_sites())

    def test_learned_on_a_network_and_kept_private(self):
        self.assertTrue(self.suspend.learn_place('Home', {'00101:nr:42'}, now=5000))
        self.assertFalse(self.suspend.learn_place('Home', {'00101:nr:42'}, now=5100))
        self.assertTrue(self.suspend.learn_place('Home', {'00101:nr:42'}, now=9000))
        self.assertFalse(self.suspend.learn_place('', {'00101:nr:1'}, now=9000))
        self.assertEqual(self.suspend.WIFI_PLACES.stat().st_mode & 0o777, 0o600)
        self.assertEqual(self.suspend.known_site_here(), '00101:nr:42')
        self.out = self.LTE
        self.assertIsNone(self.suspend.known_site_here())

    def test_the_oldest_towers_go_first(self):
        with mock.patch.object(self.suspend, 'WIFI_PLACES_MAX', 2):
            for n in range(3):
                self.suspend.learn_place('Home', {f'p:nr:{n}'}, now=1000 + n)
        self.assertEqual(set(self.suspend.known_sites()), {'p:nr:1', 'p:nr:2'})

    def test_no_timed_looks_and_a_look_back_at_a_known_tower(self):
        self.assertFalse(self.suspend.wifi_look_due(now=10 ** 6))
        self.assertFalse(self.suspend.place_look_due(now=2000))  # nowhere known yet
        self.suspend.learn_place('Home', {'00101:nr:42'}, now=500)
        self.assertTrue(self.suspend.place_look_due(now=2000))
        self.assertFalse(self.suspend.place_look_due(now=2100))  # that tower just now
        self.assertTrue(self.suspend.place_look_due(now=2000 + self.suspend.WIFI_PLACE_RETRY))

    def test_the_lit_screen_boots_wifi_at_a_known_place_only(self):
        self.assertFalse(self.suspend.wifi_back_ok())
        self.suspend.learn_place('Home', {'00101:nr:42'}, now=500)
        self.assertTrue(self.suspend.wifi_back_ok())
        self.suspend.write_root_json(self.suspend.WIFI_SETTINGS, {'known_places_only': False})
        self.suspend.WIFI_PLACES.unlink()
        self.assertTrue(self.suspend.wifi_back_ok())
        self.assertFalse(self.suspend.place_look_due(now=2000))
        self.assertTrue(self.suspend.wifi_look_due(now=1000 + self.suspend.WIFI_LOOK_EVERY))

    def test_settings_read_defensively(self):
        self.suspend.WIFI_SETTINGS.write_text('[1]')
        self.assertEqual(self.suspend.wifi_settings(), {'known_places_only': False, 'scan_privacy': False})
        self.suspend.WIFI_SETTINGS.write_text('{"known_places_only": "yes"}')
        self.assertFalse(self.suspend.wifi_settings()['known_places_only'])

    def test_the_owner_switch_from_the_network_manager_state(self):
        state = self.root / 'NetworkManager.state'
        wanted = load().nm_wifi_wanted
        self.assertTrue(wanted(state))
        state.write_text('[main]\nNetworkingEnabled=true\nWirelessEnabled=false\n')
        self.assertFalse(wanted(state))
        state.write_text('[main]\nWirelessEnabled=true\n')
        self.assertTrue(wanted(state))


class SsidTests(unittest.TestCase):
    def test_saved_and_visible_networks(self):
        suspend = load()
        out = {('-t', '-f', 'NAME,TYPE,AUTOCONNECT', 'connection', 'show'):
               'Home:802-11-wireless:yes\nOld:802-11-wireless:no\nMobile:gsm:yes',
               ('-g', '802-11-wireless.ssid', 'connection', 'show', 'Home'): 'Home Net',
               ('-t', '-f', 'SSID', 'device', 'wifi', 'list', '--rescan', 'no'):
               'Cafe\\:5G\n\nHome Net\n'}
        with mock.patch.object(suspend, 'run', lambda *args, **kw: out.get(args[1:], '')):
            self.assertEqual(suspend.saved_ssids(), {'Home Net'})
            self.assertEqual(suspend.visible_ssids(), {'Cafe:5G', 'Home Net'})


class SensorPauseTests(unittest.TestCase):
    def setUp(self):
        self.suspend = load()
        self.run = tempfile.TemporaryDirectory()
        patches = [
            mock.patch.dict(self.suspend.os.environ, {'XDG_RUNTIME_DIR': self.run.name}),
            mock.patch.object(self.suspend, 'SENSOR_SETTLE', 0),
            mock.patch.object(self.suspend, 'sensor_clients', lambda: False),
        ]
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)

    def tearDown(self):
        self.run.cleanup()

    def test_a_zombie_client_does_not_count(self):
        with tempfile.TemporaryDirectory() as proc:
            for pid, state in (('10', 'Z'), ('11', 'S')):
                Path(proc, pid).mkdir()
                Path(proc, pid, 'stat').write_text(f'{pid} (monitor-sensor) {state} 1 2 3\n')
            Path(proc, '12').mkdir()
            Path(proc, '12', 'stat').write_text('12 (python3) S 1 2 3\n')
            check = load().sensor_clients
            self.assertTrue(check(Path(proc)))
            Path(proc, '11', 'stat').write_text('11 (bash) S 1 2 3\n')
            self.assertFalse(check(Path(proc)))

    def test_the_pause_file_covers_the_sleep(self):
        path = Path(self.run.name) / 'omarchy-mobile-sensors-paused'
        self.suspend.pause_sensors(True)
        self.assertTrue(path.exists())
        self.suspend.pause_sensors(False)
        self.assertFalse(path.exists())


class DdrSleepGateTests(unittest.TestCase):
    """DDR sleeps only while the Wi-Fi chip is off: a powered chip behind a
    root port in D3 resets the SoC (October 23)."""

    def setUp(self):
        self.suspend = load()
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.root = Path(root.name)
        (self.root / 'soccp').write_text('0x8\n')
        (self.root / 'allow').write_text('N\n')
        (self.root / 'icc_hold').mkdir()
        (self.root / 'bound').mkdir()
        (self.root / 'park').write_text('N\n')
        self.calls = []
        patches = [
            mock.patch.object(self.suspend, 'SOCCP_STATE', self.root / 'soccp'),
            mock.patch.object(self.suspend, 'PCI_D3', self.root / 'allow'),
            mock.patch.object(self.suspend, 'DDR_FLOOR', self.root / 'icc_hold'),
            mock.patch.object(self.suspend, 'WIFI_BOUND', self.root / 'bound'),
            mock.patch.object(self.suspend, 'WIFI_PARK', self.root / 'park'),
            mock.patch.object(self.suspend, 'WIFI_PARKED', self.root / 'parked'),
            mock.patch.object(self.suspend, 'WIFI_OFF_NETWORK', self.root / 'off-network'),
            mock.patch.object(self.suspend, 'run', self.fake_run),
        ]
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)

    def fake_run(self, *args, timeout=15):
        self.calls.append(args[0])
        floor = self.root / 'icc_hold'
        if args[0] == 'rmmod':
            floor.rmdir()
        elif args[0] == 'insmod':
            floor.mkdir()
        return ''

    def allow(self):
        return (self.root / 'allow').read_text()

    def test_a_working_chip_keeps_the_floor_and_the_port_up(self):
        self.assertEqual(self.suspend.ddr_sleep_gate(), 'floor')
        self.assertEqual(self.allow(), '0')
        self.assertEqual(self.calls, [])

    def test_a_parked_chip_lets_ddr_sleep(self):
        (self.root / 'park').write_text('Y\n')
        self.assertEqual(self.suspend.ddr_sleep_gate(), 'ddr')
        self.assertEqual(self.allow(), '1')
        self.assertEqual(self.calls, ['rmmod'])
        # The next sleep, still parked: nothing to change.
        self.assertEqual(self.suspend.ddr_sleep_gate(), 'ddr')
        self.assertEqual(self.calls, ['rmmod'])

    def test_no_driver_on_the_chip_lets_ddr_sleep(self):
        (self.root / 'bound').rmdir()
        self.assertEqual(self.suspend.ddr_sleep_gate(), 'ddr')

    def test_the_floor_is_back_before_the_chip_boots(self):
        (self.root / 'park').write_text('Y\n')
        self.suspend.ddr_sleep_gate()
        with mock.patch.object(self.suspend, 'wifi_block', lambda block: None):
            self.suspend.unpark_wifi()
        self.assertEqual(self.calls, ['rmmod', 'insmod'])
        self.assertEqual(self.allow(), '0')
        self.assertEqual((self.root / 'park').read_text(), '0')

    def soccp(self, *states):
        """The SoCCP's register reads STATES in turn (the last one stays)."""
        reads = list(states)
        real = self.suspend.read

        def read(path, default=''):
            if path == self.root / 'soccp':
                return reads.pop(0) if len(reads) > 1 else reads[0]
            return real(path, default)
        return mock.patch.object(self.suspend, 'read', read)

    def test_a_soccp_out_of_d3_is_left_alone_and_the_floor_holds(self):
        (self.root / 'park').write_text('Y\n')
        with self.soccp('0x1'):
            self.assertEqual(self.suspend.ddr_sleep_gate(), 'floor, soccp 0x1')
        self.assertEqual(self.allow(), '0')
        self.assertFalse(hasattr(self.suspend, 'soccp_request'))

    def test_a_soccp_that_left_d3_gets_the_floor_back(self):
        (self.root / 'park').write_text('Y\n')
        self.suspend.ddr_sleep_gate()
        with self.soccp('0x4'):
            self.assertEqual(self.suspend.ddr_sleep_gate(), 'floor, soccp 0x4')
        self.assertEqual(self.calls, ['rmmod', 'insmod'])
        self.assertEqual(self.allow(), '0')

    def test_the_driver_that_parks_it_lets_ddr_sleep(self):
        (self.root / 'park').write_text('Y\n')
        (self.root / 'soccp-park').write_text('Y\n')
        with self.soccp('0x1'), mock.patch.object(self.suspend, 'SOCCP_PARK', self.root / 'soccp-park'):
            self.assertEqual(self.suspend.ddr_sleep_gate(), 'ddr')

    def test_a_working_chip_does_not_wait_for_the_soccp(self):
        with self.soccp('0x1'), mock.patch.object(self.suspend.time, 'sleep', side_effect=AssertionError):
            self.assertEqual(self.suspend.ddr_sleep_gate(), 'floor')
        self.assertEqual(self.allow(), '0')

    def test_a_boot_without_ddr_sleep_is_left_alone(self):
        (self.root / 'allow').unlink()
        (self.root / 'park').write_text('Y\n')
        self.assertIsNone(self.suspend.ddr_sleep_gate())
        self.assertEqual(self.calls, [])


if __name__ == '__main__':
    unittest.main()
