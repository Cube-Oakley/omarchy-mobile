#!/usr/bin/env python3
"""Turn an strace of the stock audio HAL (writes/reads on /dev/aud_pasthru_adsp,
-xx) into a GPR packet timeline: time, direction, ports, opcode, token, size and
the payload words. Usage: strace-gpr.py gpr.trace [max_payload_words]"""
import re
import struct
import sys

OPS = {0x01001000: 'GRAPH_OPEN', 0x01001001: 'PREPARE', 0x01001002: 'START', 0x01001003: 'STOP',
       0x01001004: 'CLOSE', 0x01001005: 'FLUSH', 0x01001006: 'SET_CFG', 0x01001007: 'GET_CFG',
       0x01001008: 'REGISTER_CFG', 0x01001009: 'DEREGISTER_CFG', 0x0100100a: 'REGISTER_SHARED_CFG',
       0x0100100b: 'DEREGISTER_SHARED_CFG', 0x0100100c: 'MEM_MAP', 0x0100100d: 'MEM_UNMAP',
       0x0100100e: 'SET_PERSIST', 0x0100100f: 'SUSPEND', 0x01001011: 'GRAPH_SUSPEND',
       0x0100101e: 'AMDB_REGISTER', 0x01001021: 'GET_SPF_STATE', 0x0100100: 'x',
       0x02001000: 'BASIC_RSP', 0x02001001: 'GET_CFG_RSP', 0x02001003: 'MEM_MAP_RSP',
       0x01001010: 'APM_CMD_REGISTER_MODULE_EVENTS', 0x03001000: 'APM_EVENT_MODULE_TO_CLIENT',
       0x02001007: 'SPF_STATE_RSP', 0x01000000: 'GPR_IBASIC_RSP_RESULT?'}
LINE = re.compile(r'^(\d+)\s+(\S+) (write|read)\((\d+), "((?:\\x[0-9a-f]{2})*)"(?:\.\.\.)?, \d+\) = (\d+)')


def main():
    maxw = int(sys.argv[2]) if len(sys.argv) > 2 else 24
    for line in open(sys.argv[1]):
        m = LINE.match(line)
        if not m:
            continue
        tid, ts, kind, fd, hexs, ret = m.groups()
        data = bytes.fromhex(hexs.replace('\\x', ''))[:int(ret)]
        if len(data) < 24:
            print(f'{ts} {kind} short {data.hex()}')
            continue
        w0, w1, src_port, dst_port, token, opcode = struct.unpack_from('<6I', data)
        hdr = ((w0 >> 4) & 0xf) * 4
        size = w0 >> 8
        src_dom, dst_dom = w1 & 0xff, (w1 >> 8) & 0xff
        pay = data[hdr:size]
        words = struct.unpack_from('<%dI' % (len(pay) // 4), pay)
        arrow = '->' if kind == 'write' else '<-'
        name = OPS.get(opcode, '%#010x' % opcode)
        extra = ' '.join('%08x' % w for w in words[:maxw]) + (' ...' if len(words) > maxw else '')
        print(f'{ts} {arrow} {src_dom}:{src_port:#x}>{dst_dom}:{dst_port:#x} tok {token:#x} {name} [{len(pay)}] {extra}')


main()
