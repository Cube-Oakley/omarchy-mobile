#!/usr/bin/env python3
"""Decode replay logs: APM commands and the parameter records they carry."""
import re, struct, sys
NAMES = {0x01001000: 'GRAPH_OPEN', 0x01001001: 'PREPARE', 0x01001002: 'START', 0x01001006: 'SET_CFG',
         0x01001008: 'REGISTER_CFG', 0x0100100c: 'MEM_MAP', 0x0100101e: 'AMDB_REGISTER', 0x01001021: 'GET_SPF_STATE'}
def words(lines):
    return [int(w, 16) for l in lines for w in l.split()]
def params(data, depth='    '):
    p = 0
    while p + 16 <= len(data):
        iid, pid, size, err = struct.unpack_from('<4I', data, p)
        body = data[p + 16:p + 16 + size]
        head = ' '.join('%08x' % w for w in struct.unpack_from('<%dI' % min(8, size // 4), body, 0)) if size >= 4 else ''
        print(f'{depth}iid {iid:#x} pid {pid:#010x} size {size}: {head}{" ..." if size > 32 else ""}')
        p += 16 + ((size + 7) & ~7)
cur = None
for block in re.split(r'\n(?=#|==)', open(sys.argv[1]).read()):
    lines = block.strip().split('\n')
    m = re.match(r'#(\d+) op (\w+) (\w+):(\w+) -> (\w+):(\w+) token (\w+) size (\d+)', lines[0])
    if not m:
        print(lines[0]); continue
    op = int(m.group(2), 16)
    print(f'#{m.group(1)} {NAMES.get(op, hex(op))} {m.group(3)}:{m.group(4)} -> {m.group(5)}:{m.group(6)}')
    inband, oob, mode = [], [], 'in'
    for l in lines[1:]:
        if l.startswith('  oob'): mode = 'oob'; continue
        if l.startswith('  map'): continue
        (oob if mode == 'oob' else inband).append(l)
    data = struct.pack('<%dI' % len(words(inband)), *words(inband))
    if op in (0x01001001, 0x01001002):
        n = data[16:]
        ids = struct.unpack_from('<%dI' % (len(n) // 4), n)
        print('    ', ' '.join('%08x' % i for i in ids))
    elif oob:
        params(struct.pack('<%dI' % len(words(oob)), *words(oob)))
    elif op == 0x01001006:
        params(data[16:])
