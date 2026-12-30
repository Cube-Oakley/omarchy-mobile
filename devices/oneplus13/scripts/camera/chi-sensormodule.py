#!/usr/bin/env python3
"""chi-sensormodule.py FILE [--expand] [--raw]: decode a Qualcomm CHI sensor
module binary (com.qti.sensormodule.*.bin, "Parameter Parser V5.6.1").

Prints the slave info, power sequences, every resolution mode (size, timing,
lanes, PHY, stream VC/DT layout), the module data (lane assignment, combo mode,
lens) and every register list as addr=value. The binary carries no field
names: the names here are inferred from the data, and fields we could not name
print as sNN=value (NN = 4-byte slot in the struct). --expand adds each list
byte by byte (addr=val, one per line) for diffing; --raw dumps the generic tree
of every module.

Layout: a header, then a section table at the offset in 0xa0 (count at 0xa4,
entries {type, offset, size}): 0 = module table (60-byte entries: id,
name[32], version, 2 words, data offset, size, id), 3 = symbol table (16-byte
entries: id, offset, size, owner id), 1 = data blob. Each module's top struct
sits in the blob at its offset. Every array, string and optional element is
stored inline as {count, symbol id}; the symbol gives its data in the blob.
Ids are handed out depth-first in serialization order, so the next array in a
struct always carries the next id: that lets us split structs into scalars and
arrays without the schema.
"""
import struct, sys

OPS = {0: 'write', 1: 'op1', 2: 'seq', 3: 'read', 4: 'op4'}
POWER = ['MCLK', 'VANA', 'VDIG', 'VIO', 'VAF', 'VAF_PWDM', 'CUSTOM_REG1', 'CUSTOM_REG2',
         'RESET', 'STANDBY', 'CUSTOM_GPIO1', 'CUSTOM_GPIO2', 'VANA1']
STREAM = {1: 'IMAGE', 2: 'PDAF'}
# {addrType, dataType, PD VC regs, image VC regs, 2nd exposure VC regs, ...}: the
# seamless modes leave these out of their lists and stream on the VC pairs
VCREGS = 'VC registers? (at, dt, PD, image, 2nd exposure)'


class Arr:
    def __init__(s, count, sid, es, items):
        s.count, s.id, s.es, s.items = count, sid, es, items   # items: bytes or [struct]


class Module:
    def __init__(s, path):
        b = s.b = open(path, 'rb').read()
        if not b.startswith(b'QTI Chromatix Header'):
            sys.exit(f'{path}: not a Chromatix binary')
        u = lambda o: struct.unpack_from('<I', b, o)[0]
        s.parser = b[0x28:0x58].split(b'\0')[0].decode()
        s.name = b[0x58:0x98].split(b'\0')[0].decode()
        t = u(0xa0)
        secs = {u(t + 12 * i): (u(t + 12 * i + 4), u(t + 12 * i + 8)) for i in range(u(0xa4))}
        so, ss = secs[3]
        s.blob = secs[1][0]
        s.sym = [None] + [struct.unpack_from('<4I', b, so + 16 * i) for i in range(ss // 16)]
        mo, ms = secs[0]
        s.mods = [(b[o + 4:o + 36].split(b'\0')[0].decode(), u(o + 36), u(o + 48), u(o + 52))
                  for o in range(mo, mo + ms, 60)]
        s.next = 1
        s.trees = {}
        for name, ver, off, size in s.mods:
            s.trees[name] = s.parse(off, size)
        if s.next != len(s.sym):
            print(f'warning: parsed {s.next - 1} of {len(s.sym) - 1} symbols', file=sys.stderr)

    def parse(s, off, size):
        """Split a struct into raw byte runs and Arr fields."""
        out, p, base = [], 0, s.blob + off
        while True:
            q = None
            if s.next < len(s.sym):
                pat, e, st = struct.pack('<I', s.next), s.sym[s.next], p + 4
                while (k := s.b.find(pat, base + st, base + size)) >= 0:
                    c = struct.unpack_from('<I', s.b, k - 4)[0]
                    if (c == 0 and e[2] == 0) or (c and e[2] and e[2] % c == 0):
                        q = k - 4 - base
                        break
                    st = k - base + 1
            if q is None:
                if p < size:
                    out.append(s.b[base + p:base + size])
                return out
            if q > p:
                out.append(s.b[base + p:base + q])
            c, e = struct.unpack_from('<I', s.b, base + q)[0], s.sym[s.next]
            a = Arr(c, s.next, e[2] // c if c else 0, b'')
            s.next += 1
            if c and a.es >= 8:
                a.items = [s.parse(e[1] + k * a.es, a.es) for k in range(c)]
            elif c:
                a.items = s.b[s.blob + e[1]:s.blob + e[1] + e[2]]
            out.append(a)
            p = q + 8


def slots(st):
    """Struct as 4-byte slots: ints for raw words, Arr for arrays."""
    out = []
    for x in st:
        if isinstance(x, Arr):
            out.append(x)
        else:
            out += [struct.unpack_from('<I', x, k)[0] for k in range(0, len(x) // 4 * 4, 4)]
            if len(x) % 4:
                out.append(x[len(x) // 4 * 4:])
    return out


def ints(a):
    if not isinstance(a, Arr) or not a.count:
        return []
    if isinstance(a.items, bytes):
        return list(struct.unpack('<%d%s' % (a.count, {1: 'B', 2: 'H', 4: 'I'}[a.es]), a.items))
    return [int.from_bytes(el[0], 'little') for el in a.items if len(el) == 1 and isinstance(el[0], bytes)]


def dbl(lo, hi):
    return struct.unpack('<d', struct.pack('<II', lo, hi))[0]


def adbl(a):
    """Optional double (an array of one 8-byte element)."""
    if isinstance(a, Arr) and a.count == 1 and a.es == 8 and len(a.items[0]) == 1 \
            and isinstance(a.items[0][0], bytes):
        return struct.unpack('<d', a.items[0][0])[0]
    return None


def text(a):
    if isinstance(a, Arr) and a.count and isinstance(a.items, bytes) and a.es == 1:
        return a.items.rstrip(b'\0').decode('latin1')
    if isinstance(a, Arr) and a.count == 1 and a.es == 8 and isinstance(a.items[0][0], Arr):
        return text(a.items[0][0])
    return None


def compact(x, depth=0):
    """One-line rendering of any field."""
    if isinstance(x, int):
        return '0x%x' % x
    if isinstance(x, bytes):
        return 'b' + x.hex()
    if not x.count:
        return '-'
    t = text(x)
    if t is not None:
        return repr(t)
    if isinstance(x.items, bytes):
        return '[' + ','.join('0x%x' % v for v in ints(x)) + ']'
    d = adbl(x)
    if d is not None:
        return '[%g|0x%x]' % (d, int.from_bytes(x.items[0][0], 'little'))
    if depth > 2:
        return '{%dx%d}' % (x.count, x.es)
    return '{' + '; '.join(' '.join(compact(f, depth + 1) for f in slots(el)) for el in x.items) + '}'


def is_reg(el):
    s = slots(el)
    return (len(s) == 9 and all(isinstance(s[i], Arr) for i in (0, 1, 2, 4, 8))
            and all(isinstance(s[i], int) for i in (3, 5, 6, 7)))


def reglist(a):
    return isinstance(a, Arr) and a.count and a.es == 56 and not isinstance(a.items, bytes) \
        and all(is_reg(el) for el in a.items)


def regs(a):
    out = []
    for el in a.items:
        s = slots(el)
        out.append(dict(slave=ints(s[0]), addr=s[3], data=ints(s[4]), at=s[5], dt=s[6], op=s[7],
                        delay=ints(s[8]), extra=[compact(s[1]), compact(s[2])]))
    return out


def expand(rl):
    """Byte-register writes (addr, val) of a decoded list; reads are skipped."""
    out = []
    for r in rl:
        if r['op'] == 3:
            continue
        for k, v in enumerate(r['data']):
            if r['dt'] == 2:
                out += [(r['addr'] + 2 * k, v >> 8), (r['addr'] + 2 * k + 1, v & 0xff)]
            elif r['dt'] == 4:
                out += [(r['addr'] + 4 * k + j, (v >> (24 - 8 * j)) & 0xff) for j in range(4)]
            else:
                out.append((r['addr'] + k, v))
    return out


class Out:
    def __init__(s, expand_regs):
        s.expand = expand_regs

    def p(s, *a):
        print(*a)

    def regs(s, title, a, ind='  '):
        rl = regs(a)
        widths = {}
        for r in rl:
            widths[(r['at'], r['dt'])] = widths.get((r['at'], r['dt']), 0) + 1
        at, dt = max(widths, key=widths.get)
        s.p(f'{ind}{title}: {len(rl)} records (a{8 * at} d{8 * dt} write unless noted)')
        for r in rl:
            fmt = '0x%%0%dx' % (2 * max(r['dt'], 1))
            vals = ' '.join(fmt % v for v in r['data']) or '-'
            if len(r['data']) > 16:
                vals = '\n'.join(ind + '      ' + ' '.join(fmt % v for v in r['data'][i:i + 16])
                                 for i in range(0, len(r['data']), 16)).lstrip()
            notes = []
            if (r['at'], r['dt']) != (at, dt):
                notes.append(f"a{8 * r['at']} d{8 * r['dt']}")
            if r['op']:
                notes.append(OPS.get(r['op'], 'op%d' % r['op']) + (f" n={len(r['data'])}" if r['op'] == 2 else ''))
            if any(r['delay']):
                notes.append('delay %dus' % r['delay'][0])
            if r['slave']:
                notes.append('slave 0x%x' % r['slave'][0])
            notes += [f'x{i}={e}' for i, e in enumerate(r['extra']) if e != '-']
            s.p(f"{ind}  0x{r['addr']:04x}={vals}" + ('    # ' + ', '.join(notes) if notes else ''))
        if s.expand:
            s.p(f'{ind}  expanded:')
            for a_, v in expand(rl):
                s.p(f'{ind}    {a_:04x}={v:02x}')

    def others(s, sl, named, ind='  ', label='other', names={}):
        """Print slots not in `named`, plus any register lists among them."""
        rest = []
        for i, x in enumerate(sl):
            if i in named or (isinstance(x, Arr) and not x.count):
                continue
            if i in names:
                s.p(f'{ind}s{i} {names[i]}: {compact(x)}')
            elif reglist(x):
                s.regs(f's{i} registers', x, ind)
            elif isinstance(x, Arr) and not isinstance(x.items, bytes) and any(
                    reglist(f) for el in x.items for f in slots(el)):
                for k, el in enumerate(x.items):
                    es = slots(el)
                    s.p(f'{ind}s{i}[{k}]: ' + ' '.join(compact(f) for f in es if not reglist(f)))
                    for j, f in enumerate(es):
                        if reglist(f):
                            s.regs(f's{i}[{k}].{j} registers', f, ind + '  ')
            else:
                rest.append(f's{i}={compact(x)}')
        if rest:
            s.p(f'{ind}{label}: ' + ' '.join(rest))


def sensor(o, tree):
    sl = slots(tree)
    o.p(f'sensorDriverData v{sl[0]}.{sl[1]}.{sl[2]}')
    o.p(f'  sensor {text(sl[3])!r} slave 0x{sl[8]:02x} (8-bit) regAddrType {sl[9]} regDataType {sl[10]}')
    o.p(f'  chip id: reg 0x{sl[11]:04x} = 0x{sl[12]:x} mask 0x{sl[13]:x}; second check? '
        f'(slave, at, dt, reg, value) = ' + ' '.join('0x%x' % v for v in sl[14:19])
        + f'; s19 (i2cFrequencyMode?) = {sl[19]}')
    for i, nm in ((22, 'powerUp'), (23, 'powerDown')):
        seq = [slots(el) for el in sl[i].items] if sl[i].count else []
        o.p(f'  {nm}: ' + ', '.join(
            f"{POWER[t] if t < len(POWER) else t}={v} ({d}ms)" for t, v, d in seq))
    names = {24: 'xOutput', 25: 'yOutput', 26: 'frameLengthLines', 34: 'lineLengthPixelClock',
             35: 'coarseIntgTime', 38: 'globalGain', 48: 'testPatternR', 49: 'testPatternGr',
             50: 'testPatternB', 51: 'testPatternGb'}
    o.p('  regAddrInfo: ' + ' '.join(
        f"{names.get(i, 's%d' % i)}={compact(sl[i])}" for i in range(24, 56)
        if not (isinstance(sl[i], Arr) and not sl[i].count)))
    o.p(f'  exposure: maxAnalogGain {dbl(sl[57], sl[58]):g} s59/60 {dbl(sl[59], sl[60]):g} '
        f's62 (verticalOffset?) {sl[62]} s64 (maxLineCount?) 0x{sl[64]:x}; '
        + ' '.join(f's{i}={compact(sl[i])}' for i in range(61, 79) if i not in (62, 64)
                   and not (isinstance(sl[i], Arr) and not sl[i].count)))
    o.p(f'  whiteLevel 0x{sl[90]:x} black levels ' + ' '.join('0x%x' % v for v in sl[91:95])
        + f'; activeArray {compact(sl[95])}; s96..s101 ' + ' '.join('0x%x' % v for v in sl[96:102]))
    o.p(f'  pixelSize? {dbl(sl[105], sl[106]):g} s107/108 {dbl(sl[107], sl[108]):g}')
    o.others(sl, set(range(0, 27)) | {34, 35, 38} | set(range(48, 52)) | {56} | set(range(57, 79))
             | set(range(79, 83)) | {87, 88} | set(range(90, 102)) | set(range(105, 109))
             | set(range(27, 56)), '  ', names={113: VCREGS})
    for i, nm in ((79, 'streamOn'), (80, 'streamOff'), (81, 'groupHoldOn'), (82, 'groupHoldOff')):
        if reglist(sl[i]):
            o.regs(nm, sl[i])
    if sl[88].count:
        for el in sl[88].items:
            es = slots(el)
            o.regs(f'testPattern mode {es[0]}', es[1])
    if sl[87].count:
        init = slots(sl[87].items[0])
        o.p('  initSettings header: ' + ' '.join(compact(x) for x in init if not reglist(x)))
        for x in init:
            if reglist(x):
                o.regs('initSettings', x)
    res = slots(sl[56].items[0])
    o.p(f'  resolutionInfo: {res[1].count} modes; s0={compact(res[0])}')
    for el in res[1].items:
        mode(o, slots(el))


def mode(o, m):
    streams = [slots(el) for el in m[5].items] if m[5].count else []
    img = next((s for s in streams if s[7] == 1), streams[0] if streams else None)
    fps = dbl(m[15], m[16])
    w, h = (img[4], img[5]) if img else (0, 0)
    o.p(f'\nmode {m[3]}: {w}x{h} @ {fps:.2f} fps  capability {compact(m[2])}  s4={m[4]}')
    vt = ints(m[7])
    o.p(f'  line_length_pck {m[8]} (0x{m[8]:x})  frame_length_lines {m[9]} (0x{m[9]:x})  '
        f'minHBlank {m[10]}  minVBlank {m[11]}  binning h{m[13]} v{m[14]}')
    bits = img[6] if img else 10
    lanes, cphy = m[18], m[23]
    rate = m[12] * bits / lanes / (16 / 7 if cphy else 1) / 1e6
    o.p(f"  vtPixelClock {vt[0] if vt else '-'}  outputPixelClock {m[12]}  "
        f"{'C-PHY' if cphy else 'D-PHY'} {lanes} {'trios' if cphy else 'lanes'} "
        f"-> {rate:.1f} {'Msps/trio' if cphy else 'Mbps/lane'} (derived)  settle {m[22]} (0x{m[22]:x}, ns?)")
    if isinstance(m[29], Arr) and m[29].count:
        o.p('  crop ' + ' '.join(compact(x) for x in slots(m[29].items[0])))
    for k, s in enumerate(streams):
        o.p(f'  stream {k}: vc {compact(s[0])} dt 0x{s[1]:02x} {s[4]}x{s[5]} at ({s[2]},{s[3]}) '
            f'{s[6]}-bit type {s[7]} {STREAM.get(s[7], "?")}'
            + ''.join(f' s{i}={compact(s[i])}' for i in range(8, len(s))
                      if not (isinstance(s[i], Arr) and not s[i].count)))
    o.others(m, {2, 3, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 22, 23, 25, 29}, '  ',
             names={31: VCREGS})
    if reglist(m[25]):
        o.regs('mode registers', m[25])


def camera_module(o, tree):
    try:
        f = tree[1].items[0]
        g = [x for x in f]
        o.p(f'cameraModuleData: cameraId {int.from_bytes(g[0], "little")} module {text(g[1])!r} '
            f'sensor {text(g[2])!r} actuator {text(g[5])!r} ois {text(g[7])!r} eeprom {text(g[8])!r} '
            f'flash {text(g[10])!r} chromatix {text(g[11])!r}')
        pos = struct.unpack('<I', g[14])[0]
        lane = ints(g[15])
        combo = ints(g[16])
        o.p(f'  position {pos} ({["REAR", "FRONT", "REAR_AUX", "FRONT_AUX"][pos] if pos < 4 else "?"}?)  '
            f"CSIInfo laneAssign {'0x%04x' % lane[0] if lane else '-'} isComboMode {combo[0] if combo else '-'}")
        lens = struct.unpack('<6d', g[19])
        o.p('  lens: focalLength %g fNumber %g minFocusDistance %g totalFocusDistance %g '
            'hFOV %g vFOV %g' % lens + '  roll/pitch/yaw ' + ' '.join(
                '%g' % adbl(x) if adbl(x) is not None else '-' for x in g[20:23]))
        rest = [f's{i}={compact(x)}' for i, x in enumerate(g)
                if i not in (0, 1, 2, 5, 7, 8, 10, 11, 14, 15, 16, 19, 20, 21, 22)
                and not (isinstance(x, Arr) and not x.count)]
        if rest:
            o.p('  other: ' + ' '.join(rest))
    except Exception as e:
        o.p(f'cameraModuleData (layout not recognized: {e})')
        generic(o, 'cameraModuleData', tree)


def generic(o, name, tree, ind='  '):
    o.p(f'{name}:')
    o.others(slots(tree), set(), ind, 'fields')


def raw_tree(o, st, ind='  '):
    for x in st:
        if not isinstance(x, Arr):
            o.p(ind + 'raw ' + x.hex(' '))
        elif not x.count or isinstance(x.items, bytes) or text(x) is not None:
            o.p(ind + f'#{x.id} ' + compact(x))
        else:
            o.p(ind + f'#{x.id} [{x.count} x {x.es}]')
            for k, el in enumerate(x.items):
                o.p(ind + f' [{k}]')
                raw_tree(o, el, ind + '   ')


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    if len(args) != 1:
        sys.exit(__doc__)
    m = Module(args[0])
    o = Out('--expand' in sys.argv)
    o.p(f'{m.name}  ({m.parser}, {len(m.sym) - 1} symbols)')
    o.p('modules: ' + ', '.join(f'{n} v0x{v:x}' for n, v, _, _ in m.mods))
    for name, ver, off, size in m.mods:
        o.p('')
        t = m.trees[name]
        try:
            if name == 'sensorDriverData':
                sensor(o, t)
            elif name == 'cameraModuleData':
                camera_module(o, t)
            else:
                generic(o, name, t)
        except Exception as e:
            o.p(f'{name}: decode failed ({e!r}); generic dump follows')
            generic(o, name, t)
    if '--raw' in sys.argv:
        for name in m.trees:
            o.p(f'\n== raw {name}')
            raw_tree(o, m.trees[name])


if __name__ == '__main__':
    main()
