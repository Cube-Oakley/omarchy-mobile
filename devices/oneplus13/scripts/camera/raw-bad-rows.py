#!/usr/bin/env python3
"""raw-bad-rows.py W H FRAME.bin... [--log cam.log --vts N]: find whole-row
defects in packed RAW10 frames (MIPI 4-pixels-in-5-bytes, any line stride).

Per frame: the rows whose median is full scale (1023, a clipped row), the
rows whose mean differs from the average of the same-colour rows two above
and below by more than 3 levels (faint bands), and whether a defect row
replaced a scene row or was inserted (Bayer phase kept or flipped).

With --log (the `cam` output of the capture, frame timestamps) and --vts
(the frame length in lines) for consecutive frames, fits the frequency of
the clipped rows in time: one stable frequency that drifts through the frame
from frame to frame is a disturbance outside the readout timing, a fixed set
of rows is a pixel or table problem.
"""
import argparse, re
import numpy as np


def unpack(path, w, h):
    raw = np.fromfile(path, np.uint8)
    b = raw.reshape(h, len(raw) // h)[:, :w * 5 // 4].reshape(h, w // 4, 5).astype(np.uint16)
    px = np.empty((h, w // 4, 4), np.uint16)
    for i in range(4):
        px[:, :, i] = (b[:, :, i] << 2) | ((b[:, :, 4] >> (2 * i)) & 3)
    return px.reshape(h, w).astype(np.float32)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('w', type=int)
    ap.add_argument('h', type=int)
    ap.add_argument('frames', nargs='+')
    ap.add_argument('--log')
    ap.add_argument('--vts', type=int)
    a = ap.parse_args()
    events = []
    for path in a.frames:
        px = unpack(path, a.w, a.h)
        clipped = np.where(np.median(px, axis=1) >= 1020)[0]
        dd = np.mean(np.clip(px[2:-2] - (px[:-4] + px[4:]) / 2, -50, 50), axis=1)
        faint = np.arange(2, a.h - 2)[np.abs(dd) > 3]
        parity = (px[:, 0::2].mean(1) > px[:, 1::2].mean(1)).astype(int)
        kept = sum(1 for r in clipped if 0 < r < a.h - 1 and parity[r - 1] == parity[r + 1])
        print(f'{path}: mean {px.mean():.1f}, {len(clipped)} clipped rows '
              f'({kept} replaced a row), {len(faint)} faint-band rows; '
              f'clipped {clipped[:12].tolist()}')
        m = re.search(r'(\d+)\.bin$', path)
        if m:
            events += [(int(m.group(1)), int(r)) for r in clipped]
    if a.log and a.vts and events:
        ts = {}
        for line in open(a.log):
            m = re.match(r'([0-9.]+) .*seq: (\d+)', line)
            if m:
                ts[int(m.group(2))] = float(m.group(1))
        seqs = sorted(ts)
        fp = (ts[seqs[-1]] - ts[seqs[0]]) / (seqs[-1] - seqs[0])
        rt = fp / a.vts
        t = np.array([n * fp + r * rt for n, r in events])
        fs = np.arange(500, 10000, 0.05)
        coh = np.array([abs(np.exp(2j * np.pi * f * t).mean()) for f in fs])
        f = fs[coh.argmax()]
        print(f'frame {fp * 1e3:.3f} ms, line {rt * 1e6:.4f} us (VTS {a.vts}): '
              f'clipped rows at {f:.2f} Hz (coherence {coh.max():.3f}), '
              f'one every {1 / (f * rt):.3f} lines')


main()
