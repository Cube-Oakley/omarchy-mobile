#!/usr/bin/env python3
"""Find a two-frequency tone (default DTMF "1", 697 + 1209 Hz) in a capture.

Prints one row per window: time, overall level and the fraction of the
window's energy at the two frequencies (Goertzel). Speech spreads its energy;
an echoed tone puts most of it in these two bins.
  tone-detect.py WAV [--channel N] [--window-ms 100] [--freqs 697,1209]
"""
import argparse
import array
import math
import wave


def goertzel(samples, rate, freq):
    coeff = 2 * math.cos(2 * math.pi * freq / rate)
    s1 = s2 = 0.0
    for x in samples:
        s1, s2 = x + coeff * s1 - s2, s1
    return s1 * s1 + s2 * s2 - coeff * s1 * s2


def main():
    p = argparse.ArgumentParser()
    p.add_argument('wav')
    p.add_argument('--channel', type=int, default=0)
    p.add_argument('--window-ms', type=int, default=100)
    p.add_argument('--freqs', default='697,1209')
    a = p.parse_args()
    freqs = [float(f) for f in a.freqs.split(',')]
    with wave.open(a.wav) as w:
        ch, rate, width = w.getnchannels(), w.getframerate(), w.getsampwidth()
        data = array.array('h' if width == 2 else 'i', w.readframes(w.getnframes()))
    full = float(1 << (8 * width - 1))
    n = rate * a.window_ms // 1000
    samples = [x / full for x in data[a.channel::ch]]
    hits = 0
    for i in range(len(samples) // n):
        s = samples[i * n:(i + 1) * n]
        mean = sum(s) / n
        s = [x - mean for x in s]
        energy = sum(x * x for x in s)
        if energy <= 0:
            print(f'{i * a.window_ms / 1000:6.2f}s  silent')
            continue
        level = 10 * math.log10(energy / n)
        # Goertzel power of a pure tone is about (n/2)^2 * A^2 / 4; energy is n * A^2 / 2.
        share = sum(goertzel(s, rate, f) for f in freqs) * 2 / (n * energy)
        tone = share > 0.5 and level > -75
        hits += tone
        print(f'{i * a.window_ms / 1000:6.2f}s  {level:6.1f} dB  tone share {share:4.2f}{"  TONE" if tone else ""}')
    print(f'windows with the tone: {hits}')


if __name__ == '__main__':
    main()
