#!/usr/bin/env python3
"""The camera's sounds, made here so no sound file ships: DIR/camera-shutter.wav
(a shutter's two clicks) and DIR/camera-record.wav (a short tone as recording
starts and stops). Files already there are kept."""
import math
import random
import struct
import sys
import wave
from pathlib import Path

RATE = 48000


def write(path, samples):
    temp = path.with_suffix('.tmp')
    with wave.open(str(temp), 'wb') as out:
        out.setnchannels(1)
        out.setsampwidth(2)
        out.setframerate(RATE)
        out.writeframes(b''.join(struct.pack('<h', int(32767 * max(-1.0, min(1.0, s)))) for s in samples))
    temp.replace(path)


def shutter():
    """The blade opening and closing: two damped clicks of filtered noise
    with a little ring, the second lower and softer."""
    random.seed(7)
    samples = [0.0] * int(RATE * 0.16)
    for start, length, ring, gain in ((0.0, 0.020, 3400.0, 1.1), (0.072, 0.032, 2100.0, 0.85)):
        first = int(start * RATE)
        low = 0.0
        for n in range(int(length * RATE)):
            t = n / RATE
            envelope = math.exp(-t / (length / 5)) * min(1.0, t / 0.0008)
            low = 0.55 * low + 0.45 * random.uniform(-1.0, 1.0)
            samples[first + n] += gain * envelope * (0.75 * low + 0.25 * math.sin(2 * math.pi * ring * t))
    return samples


def record():
    """A soft two-partial tone, 0.12 s."""
    length = 0.12
    samples = []
    for n in range(int(RATE * length)):
        t = n / RATE
        envelope = min(1.0, t / 0.006, (length - t) / 0.03)
        samples.append(0.3 * envelope * (math.sin(2 * math.pi * 1318.5 * t)
                                         + 0.25 * math.sin(2 * math.pi * 2637.0 * t)) / 1.25)
    return samples


def main():
    folder = Path(sys.argv[1])
    folder.mkdir(parents=True, exist_ok=True)
    for name, make in (('camera-shutter.wav', shutter), ('camera-record.wav', record)):
        if not (folder / name).is_file():
            write(folder / name, make())


if __name__ == '__main__':
    main()
