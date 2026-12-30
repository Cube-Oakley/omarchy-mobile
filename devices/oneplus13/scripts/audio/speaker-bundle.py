#!/usr/bin/env python3
"""Build an opt-in CPH2655 speaker/VI graph from private stock ACDB dumps.

Keeps native IIDs 6060/6061/6062 for DAPM and voice drift links, inserting
stock Awinic processing after the native output formatter. Speaker RX owns
the VI source and their control link, so both start/stop together. The
separate raw-feedback backend must be disabled while this graph is selected.
With --nlc, includes stock NLC and requests AMDB registration. A running
audio-PD file service is required before any graph opens in that mode.

Input calibration is the 128-byte output of speaker-calibration.py. Output
contains private vendor assets and must not be committed or redistributed.
Format: <8s8I> header (magic ARSPEAK1, version 1, graph 18, SG count 2,
open size, setup size, body CRC32, flags (bit 0: NLC), reserved zero), then SG IDs,
GRAPH_OPEN parameters and SET_CFG parameters. All records align to 8 bytes.
"""
import argparse
from collections import defaultdict
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import zlib

spec = importlib.util.spec_from_file_location('voice_bundle', Path(__file__).with_name('voice-bundle.py'))
v = importlib.util.module_from_spec(spec)
spec.loader.exec_module(v)
RX = {0x4417: 0x10013d01, 0x4418: 0x10013d02}
VI = {0x4026: 0x0700100b, 0x4587: 0x0700101a, 0x431d: 0x10012d19,
      0x4763: 0x07001011, 0x4079: 0x10013d00}
NATIVE = {0x6060: 0x0700101a, 0x6061: 0x07001015, 0x6062: 0x0700100a}


def hardware_dump(directory, sg, modules):
    arrays = defaultdict(list)
    setup, hashes, seen = [], {}, {}
    for path in sorted(directory.glob('*.bin')):
        match = v.NAME.fullmatch(path.name)
        if not match:
            raise ValueError(f'unexpected dump file: {path.name}')
        kind, which, _, iid, pid = match.groups()
        which, iid, pid = int(which, 16), int(iid, 16), int(pid, 16)
        if which != sg:
            continue
        data = path.read_bytes()
        if len(data) > 1024 * 1024:
            raise ValueError('oversized hardware record')
        hashes[path.name] = hashlib.sha256(data).hexdigest()
        if kind == 'pcal':
            raise ValueError('unexpected persistent hardware calibration')
        if kind == 'cal':
            if iid in modules:
                setup.append(v.param(iid, pid, data))
            continue
        if kind != 'sg':
            continue
        if iid != 1 or pid not in (v.SG, v.CONTAINER, v.MODULES, v.PROPS, v.CONNECT, v.CONTROL):
            raise ValueError('unexpected hardware graph parameter')
        entries = v.records(pid, data)
        if pid == v.SG:
            if len(entries) != 1 or v.u32(entries[0], 0) != sg:
                raise ValueError('unexpected hardware subgraph')
            if sg == 0xb0000002:
                entries = [v.words(0x4006) + entries[0][4:]]
        elif pid == v.MODULES:
            if seen or len(entries) != 1 or v.u32(entries[0], 0) != sg:
                raise ValueError('unexpected module list')
            entry = entries[0]
            seen = {v.u32(entry, i + 4): v.u32(entry, i) for i in range(12, len(entry), 8)}
            if any(seen.get(iid) != mid for iid, mid in modules.items()):
                raise ValueError('stock module identity mismatch')
            chosen = modules | NATIVE if sg == 0xb0000002 else modules
            entries = [v.words(0x4006 if sg == 0xb0000002 else sg, v.u32(entry, 4), len(chosen)) +
                       b''.join(v.words(mid, iid) for iid, mid in chosen.items())]
        elif pid == v.PROPS:
            entries = [entry for entry in entries if v.u32(entry, 0) in modules]
        elif pid == v.CONNECT:
            entries = [entry for entry in entries
                       if v.u32(entry, 0) in modules and v.u32(entry, 8) in modules]
        elif pid == v.CONTROL:
            entries = [entry for entry in entries
                       if {v.u32(entry, 0), v.u32(entry, 8)} == {0x4417, 0x4079}]
        arrays[pid].extend(entries)
    if (not seen or len(arrays[v.SG]) != 1 or len(arrays[v.CONTAINER]) != 1 or
            {v.u32(entry, 0) for entry in arrays[v.PROPS]} != set(modules) or not setup):
        raise ValueError('incomplete hardware dump')
    return arrays, setup, hashes


def build(rx_dir, vi_dir, calibration, nlc=False):
    factory = calibration.read_bytes()
    expected = ((0x4417, 0x10013d4d, 48, 0), (0x4417, 0x10013d37, 48, 0))
    if len(factory) != 128 or any(struct.unpack_from('<4I', factory, i * 64) != header
                                  for i, header in enumerate(expected)):
        raise ValueError('expected speaker-calibration.py output for instance 0x4417')
    rx_modules = RX | ({0x4308: 0x11000000} if nlc else {})
    arrays, setup, hashes = defaultdict(list), [], {}
    for directory, sg, modules, label in ((rx_dir, 0xb0000002, rx_modules, 'rx'),
                                           (vi_dir, 0xb00000d5, VI, 'vi')):
        source, configured, provenance = hardware_dump(directory, sg, modules)
        for pid, entries in source.items():
            arrays[pid].extend(entries)
        setup.extend(configured)
        hashes.update({label + '/' + name: digest for name, digest in provenance.items()})
    for iid, inputs, outputs in ((0x6060, 1, 1), (0x6061, 1, 1), (0x6062, 1, 0)):
        arrays[v.PROPS].append(v.words(iid, 1, 0x08001015, 8, inputs, outputs))
    arrays[v.CONNECT].extend(v.words(a, 1, b, 2) for a, b in
                              ((0x6060, 0x6061), (0x6061, 0x4418),
                               (0x4308 if nlc else 0x4417, 0x6062)))
    for pid in arrays:
        arrays[pid] = v.unique(arrays[pid])
    edges = {tuple(struct.unpack('<4I', entry)) for entry in arrays[v.CONNECT]}
    wanted = {(a, 1, b, 2) for a, b in ((0x6060, 0x6061), (0x6061, 0x4418),
              (0x4418, 0x4417), (0x4417, 0x6062), (0x4026, 0x4587),
              (0x4587, 0x431d), (0x431d, 0x4763), (0x4763, 0x4079))}
    if nlc:
        wanted.remove((0x4417, 1, 0x6062, 2))
        wanted.update({(0x4417, 1, 0x4308, 2), (0x4308, 1, 0x6062, 2)})
    if edges != wanted or len(arrays[v.CONTROL]) != 1:
        raise ValueError('unexpected protection or feedback wiring')
    # Stock SD0: LPAIF 0, secondary interface 1, SD mask 1, internal WS.
    setup.append(v.param(0x4026, 0x08001019, v.words(0, 1, 0x10001)))
    setup.append(factory)
    hashes['factory-calibration'] = hashlib.sha256(factory).hexdigest()
    opened = b''.join(v.array_param(1, pid, arrays[pid]) for pid in
                      (v.SG, v.CONTAINER, v.MODULES, v.PROPS, v.CONNECT, v.CONTROL))
    configured = b''.join(setup)
    body = v.words(0x4006, 0xb00000d5) + opened + configured
    header = struct.pack('<8s8I', b'ARSPEAK1', 1, 18, 2, len(opened), len(configured),
                         zlib.crc32(body), int(nlc), 0)
    if len(header + body) > 65536:
        raise ValueError('speaker bundle exceeds loader limit')
    return header + body, {'open_bytes': len(opened), 'setup_bytes': len(configured),
                          'inputs': hashes}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--nlc', action='store_true', help='Include stock NLC; requires audio DSP file service')
    parser.add_argument('rx_dump', type=Path)
    parser.add_argument('vi_dump', type=Path)
    parser.add_argument('calibration', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    try:
        data, metadata = build(args.rx_dump, args.vi_dump, args.calibration, args.nlc)
    except (ValueError, OSError) as error:
        parser.error(str(error))
    metadata['sha256'] = hashlib.sha256(data).hexdigest()
    with args.output.open('xb') as output:
        output.write(data)
    with args.output.with_suffix('.json').open('x') as output:
        json.dump(metadata, output, indent=2)
        output.write('\n')
    print(json.dumps({'bytes': len(data), 'sha256': metadata['sha256']}))


if __name__ == '__main__':
    main()
