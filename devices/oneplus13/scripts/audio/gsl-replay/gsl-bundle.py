#!/usr/bin/env python3
"""Turn an offline GSL replay log (replay.c + gpr_fake.c) into ARVOICE1 v2
bundles for q6apm-voice: stock's own graph open, non-persistent and
persistent calibration, each graph owning its hardware endpoint (no join to
a native back end). Appends the endpoint settings AGM would add from its
back-end configuration, matched to our clocks:
  RX secondary MI2S (LPAIF, SD index 2, internal WS), 48 kHz, 32-bit, stereo
  TX codec DMA TX3 (RXTX, index 4), 48 kHz, 16-bit, CHANNELS
    gsl-bundle.py LOG OUTDIR [CHANNELS=2] [--table FILE]... [--links-in-tx-open] [--pal-rx]
                  [--skip-setup IID,...]
--table FILE replaces the replay's persistent table for the same module,
parameter and subgraph with FILE (a REGISTER payload captured from stock,
e.g. VCPM's per-rate configuration of subgraph 0xB1, which this host GSL
merges into one entry where stock keeps one per sample rate).
--links-in-tx-open keeps the RX<->TX edges in the TX graph's open, as stock's
graph service sends it (the RX graph is already open then), instead of a
separate links open after registration; edges to modules in neither graph
are still dropped.
--pal-rx adds what stock's PAL sends to RX beyond the graph service (captured
October 14): the output format of the RX graph's MFCs (handset 0x465B and
0x41DD, PAL tags 0xC0000019 and 0xC0000011; 48 kHz, 24-bit, FL FR) and, matching them, the I2S endpoint at
24 bits. Without the MFC formats the TX voice timeline never starts (no
uplink; DSP loopback carries microphone audio only with them); with them but
the endpoint left at 32 bits the uplink works and the earpiece is silent.
--skip-setup leaves those modules' ACDB setup parameters out (speaker graphs:
the Awinic protection modules 0x4417/0x4418, whose parameters the DSP refuses
with AR_EBUSY while our own speaker protection is installed)."""
import re, struct, sys, zlib
from pathlib import Path

NO_JOIN = 0xFFFFFFFF
OPEN, PREPARE, SET_CFG, REGISTER = 0x01001000, 0x01001001, 0x01001006, 0x01001008

def words(*v):
    return struct.pack('<%dI' % len(v), *v)

def param(iid, pid, body):
    data = words(iid, pid, len(body), 0) + body
    return data + b'\0' * (-len(data) % 8)

def parse(path):
    """[(op, src_port, dst_port, inband bytes, oob bytes or None)]"""
    out = []
    for block in re.split(r'\n(?=#|==)', Path(path).read_text()):
        lines = block.strip().split('\n')
        m = re.match(r'#\d+ op (\w+) \w+:(\w+) -> \w+:(\w+)', lines[0])
        if not m:
            continue
        inband, oob, mode = [], [], 'in'
        for l in lines[1:]:
            if l.startswith('  oob'):
                mode = 'oob'; continue
            if l.startswith('  map'):
                continue
            (oob if mode == 'oob' else inband).extend(int(w, 16) for w in l.split())
        pack = lambda w: struct.pack('<%dI' % len(w), *w)
        out.append((int(m.group(1), 16), int(m.group(2), 16), int(m.group(3), 16),
                    pack(inband), pack(oob) if mode == 'oob' else None))
    return out

CONN, CTRL, MODULES = 0x08001004, 0x08001061, 0x08001002

def walk(stream):
    p = 0
    while p + 16 <= len(stream):
        iid, pid, size, _ = struct.unpack_from('<4I', stream, p)
        yield iid, pid, stream[p + 16:p + 16 + size]
        p += 16 + ((size + 7) & ~7)

def modules(stream):
    found = set()
    for iid, pid, data in walk(stream):
        if pid == MODULES:
            n, q = struct.unpack_from('<I', data, 0)[0], 4
            for _ in range(n):
                sg, cid, nm = struct.unpack_from('<3I', data, q)
                found |= {struct.unpack_from('<2I', data, q + 12 + 8 * k)[1] for k in range(nm)}
                q += 12 + 8 * nm
    return found

I2S_EP, CODEC_DMA_EP, MFC = 0x0700100A, 0x07001024, 0x07001015

def instances(stream, module_id):
    """Instance IDs of one module type in a graph open, in open order."""
    found = []
    for iid, pid, data in walk(stream):
        if pid == MODULES:
            n, q = struct.unpack_from('<I', data, 0)[0], 4
            for _ in range(n):
                sg, cid, nm = struct.unpack_from('<3I', data, q)
                found += [i for m, i in (struct.unpack_from('<2I', data, q + 12 + 8 * k)
                                         for k in range(nm)) if m == module_id]
                q += 12 + 8 * nm
    return found

def split_edges(stream, inside, everywhere):
    """Edges inside the graph stay in its open; RX<->TX edges go to the
    links opened once both graphs exist; edges to modules in neither graph
    (GSL's ACDB query returns every edge touching the graph) are dropped."""
    kept, cross_conn, cross_ctrl = b'', [], []
    for iid, pid, data in walk(stream):
        if pid == CONN:
            n = struct.unpack_from('<I', data, 0)[0]
            recs = [data[4 + 16 * k:20 + 16 * k] for k in range(n)]
            ends = [struct.unpack_from('<4I', r) for r in recs]
            keep = [r for r, (a, _, b, _) in zip(recs, ends) if a in inside and b in inside]
            cross_conn += [r for r, (a, _, b, _) in zip(recs, ends)
                           if not (a in inside and b in inside) and a in everywhere and b in everywhere]
            if keep:
                kept += param(iid, pid, words(len(keep)) + b''.join(keep))
        elif pid == CTRL:
            n, q, recs = struct.unpack_from('<I', data, 0)[0], 4, []
            for _ in range(n):
                a, pa, b, pb, nprop = struct.unpack_from('<5I', data, q)
                end = q + 20
                for _ in range(nprop):
                    end += 8 + struct.unpack_from('<2I', data, end)[1]
                recs.append(((a, b), data[q:end]))
                q = end
            keep = [r for (a, b), r in recs if a in inside and b in inside]
            cross_ctrl += [r for (a, b), r in recs
                           if not (a in inside and b in inside) and a in everywhere and b in everywhere]
            if keep:
                kept += param(iid, pid, words(len(keep)) + b''.join(keep))
        else:
            kept += param(iid, pid, data)
    return kept, cross_conn, cross_ctrl

TABLES = {}
SKIP_SETUP = set()

def table_key(payload):
    """(iid, pid, subgraph, section size) of a persistent table: its first
    parameter and, for VCPM's subgraph configuration, the subgraph and the
    size of the section describing it (one subgraph has several tables)."""
    iid, pid = struct.unpack_from('<2I', payload, 0)
    sg, section = struct.unpack_from('<2I', payload, 20) if len(payload) >= 28 else (0, 0)
    return iid, pid, sg, section

def bundle(cmds, port, graph_id, extra_setup):
    open_ = setup = cal = b''
    sgs = []
    for op, src, dst, inband, oob in cmds:
        if src != port:
            continue
        payload = oob if oob is not None else inband[16:]
        if op == OPEN and dst == 1:
            open_ += payload
        elif op == SET_CFG and dst == 1:
            # The ACDB default PARAM_ID_HW_INTF_CLK_CFG is all zeros (AGM fills
            # it in on stock); Linux enables the interface clocks through PRM.
            setup += b''.join(param(i, p, d) for i, p, d in walk(payload)
                              if p != 0x0800113C and i not in SKIP_SETUP)
        elif op == REGISTER and dst == 1:
            cal += TABLES.get(table_key(payload), payload)
        elif op == PREPARE:
            n = struct.unpack_from('<I', inband, 32)[0]
            sgs = list(struct.unpack_from('<%dI' % n, inband, 36))
    if not (open_ and cal and sgs):
        raise SystemExit(f'graph on port {port:#x}: incomplete replay')
    setup += extra_setup
    return open_, cal, setup, sgs

def pack(graph_id, open_, cal, setup, links, sgs):
    sg_bytes = words(*sgs) + b'\0' * (-4 * len(sgs) % 8)
    body = sg_bytes + open_ + cal + setup + links
    header = struct.pack('<8s10I', b'ARVOICE1', 2, graph_id, graph_id - 4, len(sgs),
                         len(open_), len(cal), len(setup), len(links), zlib.crc32(body), NO_JOIN)
    return header + body

def main():
    args = sys.argv[1:]
    links_in_tx_open = '--links-in-tx-open' in args
    if links_in_tx_open:
        args.remove('--links-in-tx-open')
    pal_rx = '--pal-rx' in args
    if pal_rx:
        args.remove('--pal-rx')
    if '--skip-setup' in args:
        i = args.index('--skip-setup')
        SKIP_SETUP.update(int(x, 16) for x in args[i + 1].split(','))
        del args[i:i + 2]
    while '--table' in args:
        i = args.index('--table')
        data = Path(args[i + 1]).read_bytes()
        TABLES[table_key(data)] = data
        print('table %#x %#010x %#010x %#x: %d bytes from %s' % (*table_key(data), len(data), args[i + 1]))
        del args[i:i + 2]
    log, outdir = args[0], Path(args[1])
    channels = int(args[2]) if len(args) > 2 else 2
    cmds = parse(log)
    ports = []
    for op, src, dst, inband, oob in cmds:
        if op == OPEN and src not in ports:
            ports.append(src)
    if len(ports) != 2:
        raise SystemExit('expected an RX and a TX graph open')
    # Endpoints and MFCs by module type: handset graphs have I2S 0x42F2,
    # codec DMA 0x43AF and MFCs 0x465B/0x41DD, speaker graphs other instances.
    (i2s,) = instances(bundle(cmds, ports[0], 4, b'')[0], I2S_EP)
    (dma,) = instances(bundle(cmds, ports[1], 5, b'')[0], CODEC_DMA_EP)
    mfcs = instances(bundle(cmds, ports[0], 4, b'')[0], MFC)
    rx_bits = 24 if pal_rx else 32
    rx_extra = (param(i2s, 0x08001019, words(0, 1, 2 | (1 << 16))) +  # I2S_INTF_CFG (16-bit SD, WS)
                param(i2s, 0x08001017, words(48000, (2 << 16) | rx_bits, 1)))  # HW_EP_MF_CFG
    if pal_rx:
        mfc = words(48000) + struct.pack('<4H', 24, 2, 1, 2)   # 48 kHz, 24-bit, FL FR
        rx_extra = b''.join(param(m, 0x08001024, mfc) for m in mfcs) + rx_extra
    mask = (1 << channels) - 1
    tx_extra = (param(dma, 0x08001017, words(48000, (channels << 16) | 16, 1)) +
                param(dma, 0x08001063, words(1, 4, mask)))           # CODEC_DMA_INTF_CFG
    print('endpoints: I2S %#x, codec DMA %#x; MFCs %s' % (i2s, dma, ' '.join('%#x' % m for m in mfcs)))
    outdir.mkdir(parents=True, exist_ok=True)
    rx = bundle(cmds, ports[0], 4, rx_extra)
    tx = bundle(cmds, ports[1], 5, tx_extra)
    rx_mods, tx_mods = modules(rx[0]), modules(tx[0])
    everywhere = rx_mods | tx_mods
    conn, ctrl = {}, {}
    graphs = []
    for g, mods in ((rx, rx_mods), (tx, everywhere if links_in_tx_open else tx_mods)):
        kept, c, k = split_edges(g[0], mods, everywhere)
        conn.update((r, None) for r in c)
        ctrl.update((r, None) for r in k)
        graphs.append((kept,) + g[1:])
    links = b''
    if links_in_tx_open:
        conn, ctrl = {}, {}   # already in the TX open
    if conn:
        links += param(1, CONN, words(len(conn)) + b''.join(conn))
    if ctrl:
        links += param(1, CTRL, words(len(ctrl)) + b''.join(ctrl))
    for name, gid, (open_, cal, setup, sgs), lk in (('rx', 4, graphs[0], b''), ('tx', 5, graphs[1], links)):
        data = pack(gid, open_, cal, setup, lk, sgs)
        (outdir / f'voice-{name}.bin').write_bytes(data)
        print(name, ' '.join('%08x' % s for s in sgs), len(data), 'bytes, links', len(lk))
    print('cross edges:', len(conn), 'data,', len(ctrl), 'control')

main()
