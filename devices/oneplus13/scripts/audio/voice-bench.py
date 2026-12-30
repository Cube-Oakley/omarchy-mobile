#!/usr/bin/env python3
"""Voice-path bench: vibration pulses into the microphones, amplifier VI
feedback (MultiMedia7) as the observer. Needs a boot without the speaker
protection graph (it owns the VI back end). Prints RMS per window per channel
and the mean level inside and outside the pulses.

  voice-bench.py [--seconds N] [--pulse-ms M] [--period-ms P] [--no-haptics]
                 [--format S16_LE|S32_LE] [--channels C] [--wav PATH]
                 [--device hw:0,6] [--mixer 'MultiMedia7 Mixer SECONDARY_MI2S_TX']
"""
import argparse
import array
import fcntl
import math
import os
import struct
import subprocess
import threading
import time
import wave

EVIOCSFF = 0x40304580          # _IOW('E', 0x80, struct ff_effect), 48 bytes
EVIOCRMFF = 0x40044581
EV_FF, FF_RUMBLE = 0x15, 0x50


def haptics_device():
    name = None
    for line in open('/proc/bus/input/devices'):
        if line.startswith('N: Name='):
            name = line.split('=', 1)[1].strip().strip('"')
        elif line.startswith('H: Handlers=') and name == 'pmih0108-haptics':
            event = next(h for h in line.split('=', 1)[1].split() if h.startswith('event'))
            return '/dev/input/' + event
    raise RuntimeError('no haptics input device')


def pulses(stop, pulse_ms, period_ms, log):
    fd = os.open(haptics_device(), os.O_RDWR)
    try:
        # type, id=-1, direction, trigger(button, interval), replay(length, delay),
        # then the union: rumble strong/weak magnitude; pad to 48 bytes.
        effect = bytearray(struct.pack('<HhHHHHH2xHH', FF_RUMBLE, -1, 0, 0, 0,
                                       pulse_ms, 0, 0xffff, 0xffff).ljust(48, b'\0'))
        fcntl.ioctl(fd, EVIOCSFF, effect)
        effect_id = struct.unpack_from('<h', effect, 2)[0]
        while not stop.wait(period_ms / 1000):
            log.append(time.monotonic())
            os.write(fd, struct.pack('<qqHHi', 0, 0, EV_FF, effect_id, 1))
        fcntl.ioctl(fd, EVIOCRMFF, effect_id)
    finally:
        os.close(fd)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--seconds', type=float, default=8)
    p.add_argument('--pulse-ms', type=int, default=150)
    p.add_argument('--period-ms', type=int, default=1000)
    p.add_argument('--no-haptics', action='store_true')
    p.add_argument('--format', default='S16_LE')
    p.add_argument('--channels', type=int, default=2)
    p.add_argument('--wav', default='/run/voice-bench.wav')
    p.add_argument('--window-ms', type=int, default=100)
    p.add_argument('--device', default='hw:0,6')
    p.add_argument('--mixer', default='MultiMedia7 Mixer SECONDARY_MI2S_TX')
    a = p.parse_args()
    subprocess.run(['amixer', '-c0', '-q', 'cset', 'name=' + a.mixer, '1'], check=True)
    rec = subprocess.Popen(['arecord', '-q', '-D', a.device, '-f', a.format, '-r', '48000',
                            '-c', str(a.channels), '-d', str(math.ceil(a.seconds)), a.wav])
    start = time.monotonic()
    stop, log = threading.Event(), []
    thread = None
    if not a.no_haptics:
        time.sleep(0.5)
        thread = threading.Thread(target=pulses, args=(stop, a.pulse_ms, a.period_ms, log))
        thread.start()
    try:
        rec.wait(timeout=a.seconds + 10)
    finally:
        stop.set()
        if thread: thread.join()
        subprocess.run(['amixer', '-c0', '-q', 'cset', 'name=' + a.mixer, '0'])
    if rec.returncode:
        raise SystemExit(f'arecord failed: {rec.returncode}')
    with wave.open(a.wav) as w:
        width, ch, rate = w.getsampwidth(), w.getnchannels(), w.getframerate()
        data = array.array('h' if width == 2 else 'i', w.readframes(w.getnframes()))
    full = 32768.0 if width == 2 else 2147483648.0
    n = rate * a.window_ms // 1000
    frames = len(data) // ch
    marks = [t - start for t in log]
    inside, outside = [[] for _ in range(ch)], [[] for _ in range(ch)]
    for i in range(frames // n):
        t = i * n / rate
        row = []
        for c in range(ch):
            s = data[i * n * ch + c:(i + 1) * n * ch:ch]
            rms = math.sqrt(sum(x * x for x in s) / len(s)) / full
            db = 20 * math.log10(rms) if rms > 0 else -200
            row.append(db)
            # pulse window: the pulse plus up to 1.4 s of loopback delay after it
            near = any(0 <= t - m <= a.pulse_ms / 1000 + 0.05 for m in marks)
            (inside if near else outside)[c].append(db)
        flag = '*' if any(0 <= t - m <= a.pulse_ms / 1000 for m in marks) else ' '
        print(f'{t:6.2f}s {flag} ' + '  '.join(f'ch{c} {v:7.1f} dB' for c, v in enumerate(row)))
    for c in range(ch):
        mean = lambda v: sum(v) / len(v) if v else float('nan')
        print(f'ch{c}: during pulses {mean(inside[c]):.1f} dB, otherwise {mean(outside[c]):.1f} dB, '
              f'max {max(inside[c] + outside[c]):.1f} dB')


if __name__ == '__main__':
    main()
