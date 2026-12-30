#!/usr/bin/env python3
"""Build private AudioReach voice firmware from acdb-dump's per-record output.

The stock graph/calibration payloads are input data, never repository assets.
By default emits the minimal DUMMY_RX/DUMMY_TX pair, omitting dummy hardware.
--handset-ecns instead takes the handset TX dump, retains its calibrated
two-microphone processing, and adds an RX echo-reference splitter. It requires
the matching experimental topology and a two-channel microphone route.
--rx-postprocess adds the matching calibrated device RX processing subgraph
before the native output formatter; amplifier protection remains separate.
Kernel integration must replay cross-graph control links once both front ends
and their real back ends exist, and keep CAL_TABLE DMA mapped until deregistered.
This tool does not send anything to a DSP.

Format (little endian): 48-byte header <8s10I>, magic ARVOICE1, version,
graph ID, direction (0 RX / 1 TX), SG count, open/cal/setup/links byte sizes,
CRC32 of the body, reserved=0. Version 2 uses the last field for an explicit
TX input module ID, allowing calibrated profiles to share a DAPM boundary.
Body: SG IDs padded to 8 bytes, then four
8-byte-aligned streams of APM module parameters (iid,pid,size,error=0,payload).
The graph IDs default to MultiMedia5/6 (4/5); all limits fail closed.
"""
import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import re
import struct
import zlib

SG, CONTAINER, MODULES, PROPS, CONNECT = range(0x08001000, 0x08001005)
# Qualcomm's SG and container parameter IDs are in the opposite numeric order.
SG, CONTAINER = 0x08001001, 0x08001000
CONTROL, VOICE, CAL_TABLE = 0x08001061, 0x08001162, 0x08001163
RX_SGS = (0xB0000040, 0xB0000041, 0xB00001BC)
TX_SGS = (0xB000003F,)
ECNS_TX_SGS = (0xB00000B1, 0xB000003F)
SPEAKER_TX_SGS = (0xB00000AF, 0xB000003F)
# DUMMY_TX: a rate-adapted timer source (no persistent calibration) feeding the stream.
DUMMY_TX_SGS = (0xB00000BF, 0xB000003F)
NO_JOIN = 0xFFFFFFFF
# Stock handset microphone hardware: codec DMA 0x43AF -> logger -> splitter.
HW_TX_SG = 0xB0000039
HW_EP_MF_CFG, CODEC_DMA_INTF_CFG = 0x08001017, 0x08001063
HEADER = struct.Struct("<8s10I")
NAME = re.compile(r"(sg|conn|cal|pcal)-([0-9a-f]{8})-([0-9a-f]{8})-([0-9a-f]{8})-([0-9a-f]{8})\.bin")


def u32(data, offset):
    if offset < 0 or offset + 4 > len(data):
        raise ValueError("truncated APM record")
    return struct.unpack_from("<I", data, offset)[0]


def words(*values):
    return struct.pack("<" + "I" * len(values), *values)


def aligned(data):
    return data + bytes(-len(data) % 8)


def records(pid, data):
    """Split counted arrays with full bounds checks before preserving records."""
    count, offset, result = u32(data, 0), 4, []
    if count > 4096:
        raise ValueError("excessive APM record count")
    for _ in range(count):
        start = offset
        if pid == CONNECT:
            offset += 16
        elif pid == MODULES:
            offset += 12 + 8 * u32(data, offset + 8)
        elif pid in (SG, CONTAINER, PROPS, VOICE, CONTROL):
            head = 20 if pid == CONTROL else 8
            properties = u32(data, offset + head - 4)
            offset += head
            if properties > 4096:
                raise ValueError("excessive APM property count")
            for _ in range(properties):
                size = u32(data, offset + 4)
                if size % 4:
                    raise ValueError("unaligned APM property")
                offset += 8 + size
                if offset > len(data):
                    raise ValueError("APM property exceeds payload")
        else:
            raise ValueError(f"unsupported array parameter {pid:#x}")
        if offset > len(data):
            raise ValueError("APM record exceeds payload")
        result.append(data[start:offset])
    if offset != len(data):
        raise ValueError("trailing bytes in APM array")
    return result


def param(iid, pid, data):
    if len(data) > 1024 * 1024:
        raise ValueError("APM parameter too large")
    return aligned(words(iid, pid, len(data), 0) + data)


def array_param(iid, pid, entries):
    return param(iid, pid, words(len(entries)) + b"".join(entries)) if entries else b""


def unique(entries, key=lambda entry: entry):
    found = {}
    for entry in entries:
        identity = key(entry)
        if identity in found and found[identity] != entry:
            raise ValueError(f"conflicting records for {identity!r}")
        found[identity] = entry
    return list(found.values())


def read_dump(directory, selected):
    arrays = defaultdict(list)
    calibration, setup, hashes = [], [], {}
    for path in sorted(directory.glob("*.bin")):
        match = NAME.fullmatch(path.name)
        if not match:
            raise ValueError(f"unexpected dump filename: {path.name}")
        kind, sg, _, iid, pid = match.groups()
        sg, iid, pid = int(sg, 16), int(iid, 16), int(pid, 16)
        if kind != "conn" and sg not in selected:
            continue
        data = path.read_bytes()
        if len(data) > 1024 * 1024:
            raise ValueError("oversized dump")
        hashes[path.name] = hashlib.sha256(data).hexdigest()
        if kind in ("sg", "conn"):
            if iid != (4 if pid == VOICE else 1):
                raise ValueError("unexpected graph-open module instance")
            arrays[pid].extend(records(pid, data))
        elif kind == "pcal":
            if iid != 4 or pid != CAL_TABLE:
                raise ValueError("unexpected persistent voice calibration")
            calibration.append((sg, param(iid, pid, data)))
        elif kind == "cal":
            setup.append((iid, param(iid, pid, data)))
    ids = {u32(entry, 0) for entry in arrays[SG]}
    if ids != set(selected):
        raise ValueError("missing or unexpected subgraph configuration")
    modules = {}
    for entry in arrays[MODULES]:
        if u32(entry, 0) not in selected:
            raise ValueError("module list belongs to an unselected subgraph")
        for offset in range(12, len(entry), 8):
            mid, iid = u32(entry, offset), u32(entry, offset + 4)
            if iid in modules:
                raise ValueError("duplicate module instance")
            modules[iid] = mid
    if set(u32(entry, 0) for entry in arrays[PROPS]) != set(modules):
        raise ValueError("module properties do not cover the module list")
    expected = set(selected) - {0xB00001BC, 0xB00000BF, HW_TX_SG}
    if {sg for sg, _ in calibration} != expected or len(calibration) != len(expected):
        raise ValueError("missing or duplicate per-subgraph persistent calibration")
    if any(iid not in modules for iid, _ in setup):
        raise ValueError("calibration targets an absent module")
    # Global ACDB connections include omitted dummy endpoints and optional
    # other use cases. Keep only edges whose endpoints exist in this graph.
    arrays[CONNECT] = unique([entry for entry in arrays[CONNECT]
                              if u32(entry, 0) in modules and u32(entry, 8) in modules])
    return arrays, modules, calibration, setup, hashes


def ctrl(a, port_a, b, port_b):
    return words(a, port_a, b, port_b, 1, 0x08001062, 8, 1, 0x08001089)


def add_rx_postprocess(core, device, speaker=False):
    """Splice a calibrated device chain into RX without its stock hardware."""
    sg = 0xB0000042 if speaker else 0xB0000044
    first, last = (0x41BD, 0x41C7) if speaker else (0x43F6, 0x41DC)
    arrays, modules, calibration, setup, hashes = core
    extra, processors, device_cal, device_setup, device_hashes = device
    bypass = words(0x41B8, 1, 0x4432, 2)
    if (modules.get(0x4432) != 0x07001015 or
            processors.get(first) != 0x10001132 or
            processors.get(last) != 0x0700101A or
            {u32(e, 0) for e in extra[SG]} != {sg} or
            arrays[CONNECT].count(bypass) != 1):
        raise ValueError("unexpected device RX processing boundary")
    if (set(modules) & set(processors) or
            {u32(e, 0) for e in arrays[SG]} & {sg}):
        raise ValueError("device RX processing overlaps the core graph")
    if (any(u32(e, 8) == first or u32(e, 0) == last for e in extra[CONNECT]) or
            any(e != bypass and (u32(e, 0) == 0x41B8 or u32(e, 8) == 0x4432)
                for e in arrays[CONNECT])):
        raise ValueError("ambiguous device RX processing edges")
    merged = defaultdict(list, {pid: list(entries) for pid, entries in arrays.items()})
    for pid, entries in extra.items():
        merged[pid].extend(entries)
    for pid in (SG, CONTAINER, PROPS, VOICE):
        merged[pid] = unique(merged[pid], lambda e: u32(e, 0))
    merged[CONNECT].remove(bypass)
    merged[CONNECT].extend((words(0x41B8, 1, first, 2), words(last, 1, 0x4432, 2)))
    # Different source dumps can contain the same connection filenames.
    provenance = hashes | {"rx-device/" + name: digest for name, digest in device_hashes.items()}
    return (merged, modules | processors, calibration + device_cal,
            setup + device_setup, provenance)


def add_echo_splitter(dump):
    """Split the formatted RX signal before its real hardware boundary."""
    arrays, modules, _, setup, _ = dump
    if modules.get(0x4432) != 0x07001015 or 0x4614 in modules:
        raise ValueError("unexpected RX boundary for echo reference")
    matches = [i for i, entry in enumerate(arrays[MODULES])
               if u32(entry, 0) == 0xB00001BC]
    if len(matches) != 1:
        raise ValueError("ambiguous RX boundary container")
    index = matches[0]
    entry = arrays[MODULES][index]
    arrays[MODULES][index] = (entry[:8] + words(u32(entry, 8) + 1) +
                              entry[12:] + words(0x07001011, 0x4614))
    modules[0x4614] = 0x07001011
    arrays[PROPS].append(words(0x4614, 1, 0x08001015, 8, 1, 2))
    arrays[CONNECT].append(words(0x4432, 1, 0x4614, 2))
    # Do not propagate playback metadata down the echo-reference output.
    setup.append((0x4614, param(0x4614, 0x0800103C, words(1, 3, 0))))


# Diagnostic probe splitters on handset ECNS TX edges: (iid, src, src port, dst, dst port).
TX_PROBES = ((0x4F00, 0x4448, 3, 0x4447, 2), (0x4F01, 0x4448, 1, 0x4446, 2),
             (0x4F02, 0x4446, 1, 0x4449, 2), (0x4F03, 0x4449, 1, 0x444A, 2),
             (0x4F04, 0x431E, 1, 0x4456, 2))


def insert_probe(dump, iid, src, src_port, dst, dst_port):
    """Put a splitter on one edge; its spare output (port 3) can be tapped."""
    arrays, modules, _, setup, _ = dump
    edge = words(src, src_port, dst, dst_port)
    if iid in modules or arrays[CONNECT].count(edge) != 1:
        raise ValueError(f"cannot probe {src:#x}:{src_port}")
    index = next(i for i, entry in enumerate(arrays[MODULES])
                 if src in [u32(entry, o) for o in range(16, len(entry), 8)])
    entry = arrays[MODULES][index]
    arrays[MODULES][index] = (entry[:8] + words(u32(entry, 8) + 1) +
                              entry[12:] + words(0x07001011, iid))
    modules[iid] = 0x07001011
    arrays[PROPS].append(words(iid, 1, 0x08001015, 8, 1, 2))
    arrays[CONNECT].remove(edge)
    arrays[CONNECT] += [words(src, src_port, iid, 2), words(iid, 1, dst, dst_port)]
    setup.append((iid, param(iid, 0x0800103C, words(1, 3, 0))))


def control_key(entry):
    return tuple(sorted(((u32(entry, 0), u32(entry, 4)),
                         (u32(entry, 8), u32(entry, 12)))))


def write_bundle(output, graph_id, direction, selected, dump, controls, data_links=(), tx_input=0):
    arrays, modules, calibration, setup, hashes = dump
    expected = {0x4448: 0x0700105A, 0x4423: 0x0700105A, 0x47B8: 0x0700101A, 0x42E0: 0x07001041}
    # Unknown inputs must fail even when the dump also lacks the module.
    if tx_input and (direction != 1 or
                     (tx_input != NO_JOIN and
                      (tx_input not in expected or modules.get(tx_input) != expected[tx_input]))):
        raise ValueError("invalid calibrated TX input boundary")
    opened = b""
    for pid in (SG, CONTAINER, MODULES, PROPS, CONNECT, VOICE):
        entries = arrays[pid]
        if pid in (SG, CONTAINER, PROPS, VOICE):
            entries = unique(entries, lambda entry: u32(entry, 0))
        opened += array_param(4 if pid == VOICE else 1, pid, entries)
    internal = [entry for entry in controls if u32(entry, 0) in modules and u32(entry, 8) in modules]
    cross = [entry for entry in controls if (u32(entry, 0) in modules) != (u32(entry, 8) in modules)]
    opened += array_param(1, CONTROL, internal)
    persistent = b"".join(record for _, record in calibration)
    configured = b"".join(record for _, record in setup)
    links = array_param(1, CONNECT, list(data_links)) + array_param(1, CONTROL, cross)
    body = aligned(words(*selected)) + opened + persistent + configured + links
    if len(body) > 1024 * 1024:
        raise ValueError("voice bundle too large")
    sizes = list(map(len, (opened, persistent, configured, links)))
    header = HEADER.pack(b"ARVOICE1", 2 if tx_input else 1, graph_id, direction,
                         len(selected), *sizes, zlib.crc32(body), tx_input)
    output.write_bytes(header + body)
    metadata = {"graph_id": graph_id, "direction": direction,
                "subgraphs": [f"{sg:#x}" for sg in selected], "modules": len(modules),
                "open_bytes": sizes[0], "calibration_bytes": sizes[1],
                "setup_bytes": sizes[2], "links_bytes": sizes[3],
                "sha256": hashlib.sha256(header + body).hexdigest(), "inputs": hashes}
    output.with_suffix(".json").write_text(json.dumps(metadata, indent=2) + "\n")
    print(f"{output.name}: {len(modules)} modules, {sizes[1]} bytes persistent calibration, {len(header + body)} bytes total")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rx_dump", type=Path)
    parser.add_argument("tx_dump", type=Path)
    parser.add_argument("output", type=Path)
    profiles = parser.add_mutually_exclusive_group()
    profiles.add_argument("--handset-ecns", action="store_true",
                          help="Experimental handset TX processing and RX echo reference")
    profiles.add_argument("--speaker-ecns", action="store_true",
                          help="Experimental speaker TX processing and RX echo reference")
    profiles.add_argument("--handset-bypass", action="store_true",
                          help="Diagnostic: the handset ECNS topology's RX, with the stock TX "
                               "stream fed straight from the microphones (no device processing)")
    profiles.add_argument("--handset-dummy-tx", action="store_true",
                          help="Diagnostic: the handset ECNS topology's RX, with stock DUMMY_TX "
                               "(a timer source instead of the microphones)")
    parser.add_argument("--probe-cut", type=lambda v: int(v, 16), metavar="IID",
                        help="Diagnostic, with --probe-splitters: disconnect that probe's "
                             "downstream output, so only a tap consumes it")
    parser.add_argument("--drop-edge", action="append", default=[], metavar="IID:PORT",
                        help="Diagnostic: remove the TX data connection leaving that output")
    parser.add_argument("--hw-in-graph", action="store_true",
                        help="Diagnostic: the handset ECNS TX graph owns stock's microphone "
                             "hardware subgraph (TX3 codec DMA, two channels) instead of "
                             "joining the native back end (needs q6apm-lpass-dais skip_graph_dai)")
    parser.add_argument("--probe-splitters", action="store_true",
                        help="Diagnostic: splitters 0x4F00-0x4F04 on the handset ECNS TX "
                             "device chain, for tapping (snd-q6apm voice_tap)")
    parser.add_argument("--skip-oem-ecns", action="store_true",
                        help="Diagnostic: an ECNS profile whose TX data path bypasses the OEM "
                             "echo/noise module (left in the graph, unconnected)")
    parser.add_argument("--no-echo-reference", action="store_true",
                        help="Diagnostic: an ECNS profile without the RX-to-TX echo reference link")
    parser.add_argument("--tx-join-mic", action="store_true",
                        help="With --handset-dummy-tx: feed the microphones into the timer's input")
    parser.add_argument("--rx-postprocess", type=Path, metavar="DUMP",
                        help="Add the matching stock device RX processing to an ECNS profile")
    args = parser.parse_args()
    ecns = args.handset_ecns or args.speaker_ecns
    diagnostic = args.handset_bypass or args.handset_dummy_tx
    if args.tx_join_mic and not args.handset_dummy_tx:
        parser.error("--tx-join-mic requires --handset-dummy-tx")
    if args.rx_postprocess and not (ecns or diagnostic):
        parser.error("--rx-postprocess requires an ECNS or bypass profile")
    if args.hw_in_graph and not args.handset_ecns:
        parser.error("--hw-in-graph requires --handset-ecns")
    tx_sgs = (SPEAKER_TX_SGS if args.speaker_ecns else ECNS_TX_SGS if ecns else
              DUMMY_TX_SGS if args.handset_dummy_tx else TX_SGS)
    if args.hw_in_graph:
        tx_sgs = (HW_TX_SG,) + tx_sgs
    rx, tx = read_dump(args.rx_dump, RX_SGS), read_dump(args.tx_dump, tx_sgs)
    rx_sgs = RX_SGS
    if args.rx_postprocess:
        device_sg = 0xB0000042 if args.speaker_ecns else 0xB0000044
        rx = add_rx_postprocess(rx, read_dump(args.rx_postprocess, (device_sg,)),
                               args.speaker_ecns)
        rx_sgs += (device_sg,)
    data_links = []
    tx_input = 0
    if ecns:
        tx_input = 0x4423 if args.speaker_ecns else 0x4448
        processor = 0x4497 if args.speaker_ecns else 0x41BE
        if tx[1].get(tx_input) != 0x0700105A or tx[1].get(processor) != 0x10220B0B:
            raise ValueError("unexpected echo/noise processing modules")
        add_echo_splitter(rx)
        if args.hw_in_graph:
            # Two-channel stock endpoint on the native TX3 interface (RXTX type 1,
            # TX3 index 4, channels 0-1); its own splitter feeds 0x4448:2.
            setup = tx[3]
            index = [i for i, (iid, rec) in enumerate(setup)
                     if iid == 0x43AF and u32(rec, 4) == HW_EP_MF_CFG]
            if len(index) != 1 or tx[1].get(0x43AF) != 0x07001024:
                raise ValueError("unexpected stock TX hardware endpoint")
            rec = setup[index[0]][1]
            setup[index[0]] = (0x43AF, rec[:20] + words(0x00020010) + rec[24:])
            setup.append((0x43AF, param(0x43AF, CODEC_DMA_INTF_CFG, words(1, 4, 3))))
        if args.probe_splitters:
            if args.speaker_ecns:
                parser.error("--probe-splitters supports the handset profile")
            for probe in TX_PROBES:
                insert_probe(tx, *probe)
            if args.probe_cut:
                cut = [e for e in tx[0][CONNECT] if u32(e, 0) == args.probe_cut and u32(e, 4) == 1]
                if len(cut) != 1:
                    raise ValueError("--probe-cut names no probe output")
                tx[0][CONNECT].remove(cut[0])
        if args.skip_oem_ecns:
            if args.speaker_ecns:
                parser.error("--skip-oem-ecns supports the handset profile")
            edges = (words(0x4450, 1, 0x41BE, 2), words(0x444B, 1, 0x41BE, 4),
                     words(0x41BE, 1, 0x48A6, 2))
            if any(tx[0][CONNECT].count(e) != 1 for e in edges):
                raise ValueError("unexpected OEM echo/noise module edges")
            tx[0][CONNECT] = [e for e in tx[0][CONNECT] if e not in edges]
            tx[0][CONNECT].append(words(0x4450, 1, 0x48A6, 2))
        if not args.no_echo_reference:
            data_links.append(words(0x4614, 3, tx_input, 4))
        if args.hw_in_graph:
            tx_input = NO_JOIN
        # Retain stock drift intents, substituting the real native endpoints.
        mapping = ({0x43AD: 0x6090, 0x4023: 0x6062} if args.speaker_ecns else
                   {0x42F2: 0x6062} if args.hw_in_graph else
                   {0x43AF: 0x6090, 0x42F2: 0x6062})
        for dump in (rx, tx):
            dump[0][CONTROL] = [words(mapping.get(u32(e, 0), u32(e, 0)), u32(e, 4),
                                      mapping.get(u32(e, 8), u32(e, 8))) + e[12:]
                                for e in dump[0][CONTROL]]
    elif diagnostic:
        # The ECNS topology's RX boundary is the echo splitter; its reference
        # output stays unconnected. The microphones enter the stream's logger,
        # the dummy timer's input, or (NO_JOIN) nothing at all.
        tx_input = (0x47B8 if args.handset_bypass else
                    0x42E0 if args.tx_join_mic else NO_JOIN)
        add_echo_splitter(rx)
        mapping = {0x43AF: 0x6090, 0x42F2: 0x6062}
        for dump in (rx, tx):
            dump[0][CONTROL] = [words(mapping.get(u32(e, 0), u32(e, 0)), u32(e, 4),
                                      mapping.get(u32(e, 8), u32(e, 8))) + e[12:]
                                for e in dump[0][CONTROL]]
    for edge in args.drop_edge:
        iid, port = (int(x, 16) for x in edge.split(':'))
        drop = [e for e in tx[0][CONNECT] if u32(e, 0) == iid and u32(e, 4) == port]
        if len(drop) != 1:
            raise ValueError(f"--drop-edge {edge} matches no TX connection")
        tx[0][CONNECT].remove(drop[0])
    present = set(rx[1]) | set(tx[1])
    if ecns or diagnostic:
        present |= {0x6062, 0x6090}
    controls = unique([entry for dump in (rx, tx) for entry in dump[0][CONTROL]
                       if u32(entry, 0) in present and u32(entry, 8) in present],
                      control_key)
    # Real mainline back ends: secondary I2S sink and WCD TX codec DMA.
    endpoints = [ctrl(0x41B1, 0x80000000, 0x6062, 0x80000000)]
    if not (args.handset_dummy_tx or args.hw_in_graph):
        endpoints.append(ctrl(0x41B0, 0x80000005, 0x6090, 0x80000009))
    for entry in endpoints:
        if control_key(entry) not in {control_key(e) for e in controls}:
            controls.append(entry)
    args.output.mkdir(parents=True, exist_ok=True)
    write_bundle(args.output / "voice-rx.bin", 4, 0, rx_sgs, rx, controls, data_links)
    # A control link is global in APM, so register RX/TX peer links once.
    # RX owns those links; TX retains its internal and real-device links.
    tx_controls = [entry for entry in controls
                   if not ((u32(entry, 0) in rx[1] and u32(entry, 8) in tx[1]) or
                           (u32(entry, 8) in rx[1] and u32(entry, 0) in tx[1]))]
    write_bundle(args.output / "voice-tx.bin", 5, 1, tx_sgs, tx, tx_controls, tx_input=tx_input)


if __name__ == "__main__":
    main()
