#!/usr/bin/env python3
"""shading-map.py SHADING.txt OUT.png [KELVIN]: a lens shading gain map for
Omarchy Camera's preview, from a shading table in the format the stills merge
reads (overlay/mobile/camera/src/rawmerge.cpp: grid, frame, tables).

The map covers the frame (the table's frame line already places the frame in
the sensor's grid, mirrored where the readout is), 64 x 48 pixels, RGB: each
channel's gain g as (g - 1) / (MAX - 1) * 255, MAX = 8 (the camera app's
shader decodes it with the same constant). Red, green (the mean of the two)
and blue, from the table nearest KELVIN (default 5000). Written as a plain
8-bit PNG with zlib only.
"""
import struct
import sys
import zlib

MAX = 8.0
W, H = 64, 48


def read(path):
    grid = frame = None
    tables = []
    for line in open(path):
        words = line.split('#')[0].split()
        if not words:
            continue
        if words[0] == 'grid':
            grid = int(words[1]), int(words[2])
        elif words[0] == 'frame':
            frame = [float(v) for v in words[1:5]]
        elif words[0] == 'table':
            tables.append((float(words[1]), []))
        else:
            tables[-1][1].extend(float(v) for v in words)
    return grid, frame, tables


def png(path, width, height, rows):
    raw = b''.join(b'\0' + bytes(row) for row in rows)
    def chunk(kind, data):
        body = kind + data
        return struct.pack('>I', len(data)) + body + struct.pack('>I', zlib.crc32(body) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n')
        f.write(chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)))
        f.write(chunk(b'IDAT', zlib.compress(raw, 9)))
        f.write(chunk(b'IEND', b''))


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    kelvin = float(sys.argv[3]) if len(sys.argv) == 4 else 5000.0
    (columns, rows_), frame, tables = read(sys.argv[1])
    nodes = columns * rows_
    _, table = min(tables, key=lambda t: abs(1e6 / t[0] - 1e6 / kelvin))
    channels = [table[:nodes], [(a + b) / 2 for a, b in zip(table[nodes:2 * nodes], table[2 * nodes:3 * nodes])],
                table[3 * nodes:4 * nodes]]

    def at(channel, gx, gy):
        gx = min(max(gx, 0.0), columns - 1.0)
        gy = min(max(gy, 0.0), rows_ - 1.0)
        x0, y0 = min(int(gx), columns - 2), min(int(gy), rows_ - 2)
        wx, wy = gx - x0, gy - y0
        c = channels[channel]
        top = c[y0 * columns + x0] * (1 - wx) + c[y0 * columns + x0 + 1] * wx
        bottom = c[(y0 + 1) * columns + x0] * (1 - wx) + c[(y0 + 1) * columns + x0 + 1] * wx
        return top * (1 - wy) + bottom * wy

    out = []
    for y in range(H):
        gy = frame[1] + (frame[3] - frame[1]) * (y + 0.5) / H
        row = []
        for x in range(W):
            gx = frame[0] + (frame[2] - frame[0]) * (x + 0.5) / W
            for c in range(3):
                g = min(max(at(c, gx, gy), 1.0), MAX)
                row.append(round((g - 1) / (MAX - 1) * 255))
        out.append(row)
    png(sys.argv[2], W, H, out)


if __name__ == '__main__':
    main()
