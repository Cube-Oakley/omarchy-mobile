#!/usr/bin/env python3
"""chi-lsc.py TUNED.bin [--table X0,Y0,X1,Y1]: print the lens shading
tables in a Qualcomm Chromatix tuning binary (com.qti.tuned.*.bin).

Stock's lens shading on the OnePlus 13 is lsc502_ofe_v2: several instances
(one per use case; the most common one is taken), each a tree of trigger
regions (lux index, then colour temperature in kelvin, each {start, end} as
two floats, as in cc13_ofe_v2) whose leaves are 1162 floats: red, green on
red rows, green on blue rows and blue gains, each a 13 x 17 grid over the
sensor (rows top first in the sensor's readout), then 278 values we do not
use (a grid of ones and a few parameters). Gains are about 1 in the middle
and rise towards the corners; the darkest lux regions shade less, or not at
all.

Without --table, prints a summary of every leaf. With --table, prints a
shading file for Omarchy Camera (overlay/mobile/camera/src/rawmerge.cpp):
the leaves of the brightest lux region, one table per colour temperature,
for a frame whose edges sit at X0,Y0,X1,Y1 in grid coordinates (0,0,16,12
for a frame covering the whole sensor as read out by stock; X1 < X0 for a
horizontally mirrored readout). The container is parsed with
chi-sensormodule.py's Module.
"""
import collections
import importlib.util
import os
import struct
import sys

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('chi', os.path.join(here, 'chi-sensormodule.py'))
chi = importlib.util.module_from_spec(spec)
spec.loader.exec_module(chi)

COLUMNS, ROWS = 17, 13
NODES = COLUMNS * ROWS
LEAF = 1162


def leaves(tree, path):
    """Yield (trigger path, 1162 floats) for every leaf under tree."""
    for x in tree:
        if isinstance(x, chi.Arr):
            if not x.count or isinstance(x.items, bytes):
                continue
            for el in x.items:
                if x.es == 4 * LEAF:
                    yield path, struct.unpack(f'<{LEAF}f', el[0])
                else:
                    yield from leaves(el, path)
        elif len(x) >= 8:
            lo, hi = struct.unpack_from('<2f', x, len(x) - 8)
            path = path + [(lo, hi)]


def kelvin(lo, hi):
    if lo <= 1:
        return int(hi)
    if hi >= 9000:
        return int(lo) + 100
    return int(round((lo + hi) / 2, -2))


def instances(path):
    m = chi.Module(path)
    m.next = 1
    found = []
    for name, ver, off, size in m.mods:
        tree = m.parse(off, size)
        if name == 'lsc502_ofe_v2':
            found.append(list(leaves(tree, [])))
    return m.name, [f for f in found if f]


def most_common(found):
    key = lambda leaves: tuple(round(v, 4) for v in leaves[0][1][:COLUMNS])
    counts = collections.Counter(key(f) for f in found)
    best = counts.most_common(1)[0][0]
    return next(f for f in found if key(f) == best), counts[best]


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    if not args:
        sys.exit(__doc__)
    name, found = instances(args[0])
    if not found:
        sys.exit(f'{args[0]}: no lsc502_ofe_v2 tables')
    chosen, uses = most_common(found)
    if '--table' not in sys.argv:
        print(f'{name}: {len(found)} instances with tables; the most common used by {uses}')
        for path, f in chosen:
            green = [(f[NODES + i] + f[2 * NODES + i]) / 2 for i in range(NODES)]
            corners = [round(green[i], 2) for i in (0, COLUMNS - 1, NODES - COLUMNS, NODES - 1)]
            print(' '.join(f'{lo:g}-{hi:g}' for lo, hi in path[-2:]), 'green corners', corners,
                  'red/green', round(f[0] / green[0], 3), 'blue/green', round(f[3 * NODES] / green[0], 3))
        return
    frame = sys.argv[sys.argv.index('--table') + 1]
    x0, y0, x1, y1 = (float(v) for v in frame.split(','))
    # The brightest lux region: the first trigger level whose ranges reach
    # past 2000 K is colour temperature; the one before it is lux.
    first = chosen[0][0]
    level = next(i for i, (lo, hi) in enumerate(first) if hi > 2000)
    region = first[:level]
    tables = {}
    for path, f in chosen:
        if path[:level] == region:
            tables.setdefault(kelvin(*path[level]), f[:4 * NODES])
    print(f'# {name} lsc502_ofe_v2, lux region {region[-1][0]:g}-{region[-1][1]:g}')
    print(f'grid {COLUMNS} {ROWS}')
    print(f'frame {x0:g} {y0:g} {x1:g} {y1:g}')
    for k, values in sorted(tables.items()):
        print(f'table {k}')
        for row in range(4 * ROWS):
            print(' '.join(f'{v:.4f}' for v in values[row * COLUMNS:(row + 1) * COLUMNS]))


if __name__ == '__main__':
    main()
