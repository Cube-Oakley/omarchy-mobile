#!/usr/bin/env python3
# raw2png.py RAW W H PATTERN OUT.png [BLACK]: MIPI RAW10 packed Bayer (lines
# padded to 16 bytes allowed) -> half-size RGB PNG, gray-world balanced; the
# last frame of a multi-frame file. Needs only numpy.
import sys, zlib, struct
import numpy as np
raw, w, h, pat, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4].upper(), sys.argv[5]
d = np.fromfile(raw, dtype=np.uint8)
stride = w * 10 // 8
if d.size % (stride * h):
    stride = (stride + 15) // 16 * 16  # lines padded to 16 bytes
n = d.size // (stride * h)
print(f'bytes {d.size} frames {n} nonzero {np.count_nonzero(d)}')
d = d[(n - 1) * stride * h:n * stride * h]  # last frame
d = d.reshape(h, stride)[:, :w * 10 // 8]
g = d.reshape(h, w // 4, 5)
px = np.empty((h, w // 4, 4), np.uint16)
for i in range(4):
    px[:, :, i] = (g[:, :, i].astype(np.uint16) << 2) | ((g[:, :, 4] >> (2 * i)) & 3)
img = np.clip(px.reshape(h, w).astype(float) - float(sys.argv[6] if len(sys.argv) > 6 else 0), 0, None)
print(f'pixels min {img.min():.0f} max {img.max():.0f} mean {img.mean():.1f}')
q = {(0, 0): img[0::2, 0::2], (0, 1): img[0::2, 1::2], (1, 0): img[1::2, 0::2], (1, 1): img[1::2, 1::2]}
pos = {pat[0]: (0, 0), pat[1]: (0, 1), pat[2]: (1, 0), pat[3]: (1, 1)}
# pattern like RGGB: two Gs
gs = [k for k, c in enumerate(pat) if c == 'G']
order = [(0, 0), (0, 1), (1, 0), (1, 1)]
r = q[order[pat.index('R')]]; b = q[order[pat.index('B')]]
gg = (q[order[gs[0]]] + q[order[gs[1]]]) / 2
rgb = np.stack([r, gg, b], -1)
for c in range(3):  # gray-world white balance
    rgb[..., c] *= rgb[..., 1].mean() / max(rgb[..., c].mean(), 1e-6)
rgb -= 0
rgb /= max(np.percentile(rgb, 99.5), 1e-6)
rgb = (np.clip(rgb, 0, 1) ** (1 / 2.2) * 255).astype(np.uint8)
hh, ww = rgb.shape[:2]
rows = b''.join(b'\x00' + rgb[y].tobytes() for y in range(hh))
def chunk(t, data): return struct.pack('>I', len(data)) + t + data + struct.pack('>I', zlib.crc32(t + data) & 0xffffffff)
open(out, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', ww, hh, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows, 6)) + chunk(b'IEND', b''))
print('saved', out, ww, hh)
