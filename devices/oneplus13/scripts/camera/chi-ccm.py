#!/usr/bin/env python3
"""chi-ccm.py TUNED.bin [MODULE] [INSTANCE] [--yaml]: print the colour
correction matrices in a Qualcomm Chromatix tuning binary
(com.qti.tuned.*.bin), with the trigger ranges that select each one.

--yaml prints a libcamera software ISP `Ccm` list instead: the first light
region's matrix for each colour temperature range (the trigger level whose
ranges reach past 2000 K), at a representative temperature.

MODULE defaults to cc13_ofe_v2 (stock's colour correction on the OnePlus 13;
its cc13_bps_v2 is the identity), INSTANCE to 0. A module is a tree of
trigger regions, each {start, end} as two floats followed by its children
(outer levels: gain or lux index; inner: colour temperature in kelvin); a
leaf is 12 floats, a 3x3 matrix (rows sum to 1) and three offsets. The
container is parsed with chi-sensormodule.py's Module.
"""
import importlib.util
import os
import struct
import sys

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('chi', os.path.join(here, 'chi-sensormodule.py'))
chi = importlib.util.module_from_spec(spec)
spec.loader.exec_module(chi)


def leaves(tree, path):
    """Yield (trigger path, 12 floats) for every matrix under tree."""
    trig = None
    for x in tree:
        if isinstance(x, chi.Arr):
            if not x.count or isinstance(x.items, bytes):
                continue
            for el in x.items:
                if x.es == 48 and len(el) == 1 and isinstance(el[0], bytes):
                    yield path, struct.unpack('<12f', el[0])
                else:
                    yield from leaves(el, path)
        elif len(x) >= 8:
            # a region's {start, end} is the last two floats of the raw run
            lo, hi = struct.unpack_from('<2f', x, len(x) - 8)
            trig = (lo, hi)
            path = path + [trig]


def kelvin(lo, hi):
    if lo <= 1:
        return int(hi)
    if hi >= 9000:
        return int(lo) + 100
    return int(round((lo + hi) / 2, -2))


def yaml(found):
    out, region = {}, None
    for path, f in found:
        level = next((i for i, (lo, hi) in enumerate(path) if hi > 2000), None)
        if level is None:
            continue
        if region is None:
            region = path[:level]
        if path[:level] != region:
            continue
        ct = kelvin(*path[level])
        out.setdefault(ct, f[:9])
    print('  - Ccm:')
    print('      ccms:')
    for ct, mat in sorted(out.items()):
        print(f'        - ct: {ct}')
        print('          ccm: [ ' + ', '.join(f'{v:.4f}' for v in mat) + ' ]')


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    if not args:
        sys.exit(__doc__)
    want = args[1] if len(args) > 1 else 'cc13_ofe_v2'
    inst = int(args[2]) if len(args) > 2 else 0
    m = chi.Module(args[0])
    m.next = 1
    hits = []
    for name, ver, off, size in m.mods:
        t = m.parse(off, size)
        if name == want:
            hits.append(t)
    if '--yaml' in sys.argv:
        print(f'# {m.name} {want}[{inst}]')
        yaml(leaves(hits[inst], []))
        return
    print(f'{m.name}: {len(hits)} x {want}, instance {inst}')
    for path, f in leaves(hits[inst], []):
        rng = ' '.join(f'{lo:g}-{hi:g}' for lo, hi in path[-4:])
        mat = ' '.join(f'{v:7.4f}' for v in f[:9])
        print(f'{rng:48s} {mat}  off {f[9]:g} {f[10]:g} {f[11]:g}')


if __name__ == '__main__':
    main()
