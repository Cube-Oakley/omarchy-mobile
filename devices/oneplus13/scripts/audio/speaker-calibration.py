#!/usr/bin/env python3
"""Encode existing CPH2655 speaker calibration for the stock AudioReach module.

Reads the two original 20-byte aw_cali files and explicit EFRH2 register
snapshots (channel 0, then channel 1). Writes private APM SET_CFG records;
does not access the phone, run calibration, or send anything to the DSP.
The consumer must provide the matching stock protection graph/calibration.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct


def factory_values(path):
    data = path.read_bytes()
    if len(data) != 20:
        raise ValueError(f"{path.name}: expected two ten-byte decimal fields")
    fields = (data[:10], data[10:])
    if any(not re.fullmatch(rb" *[0-9]+", field) for field in fields):
        raise ValueError(f"{path.name}: invalid factory decimal field")
    values = tuple(int(field) for field in fields)
    if any(value <= 0 for value in values):
        raise ValueError(f"{path.name}: missing/invalid factory calibration")
    return values, hashlib.sha256(data).hexdigest()


def apm(instance, parameter, payload):
    if not 0 < instance < 2**32:
        raise ValueError("invalid module instance")
    return struct.pack("<4I", instance, parameter, len(payload), 0) + payload


def encode(instance, resistance, resonance, efrh2):
    if any(len(values) != 2 for values in (resistance, resonance, efrh2)):
        raise ValueError("CPH2655 requires exactly two amplifier channels")
    re_f0 = bytearray()
    offsets = []
    for channel, (re_mohm, f0_hz, trim) in enumerate(zip(resistance, resonance, efrh2)):
        re_q12, f0_q12 = re_mohm * 4096 // 1000, f0_hz * 4096
        if not (0 < re_q12 < 2**31 and 0 < f0_q12 < 2**31 and 0 <= trim <= 0xffff):
            raise ValueError("calibration or register value is outside its encoding range")
        re_f0 += struct.pack("<6I", channel, re_q12, f0_q12, 0, 0, 0)
        offset = trim & 0xff
        offsets.append((offset - 256 if offset & 0x80 else offset) * 2)
    # The vendor's voltage-offset command uses its v1 message envelope inside
    # APM. Checksum is the byte sum after the checksum word, including data.
    inner = struct.pack("<12i", 0, 0x10000000, 1, 31, 0, 2, 4, 0, 0, 0, *offsets)
    inner = struct.pack("<I", sum(inner[4:])) + inner[4:]
    return apm(instance, 0x10013d4d, re_f0) + apm(instance, 0x10013d37, inner)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("resistance", type=Path, help="original aw_cali.bin")
    parser.add_argument("resonance", type=Path, help="original aw_cali_f0.bin")
    parser.add_argument("output", type=Path, help="private APM parameter output")
    parser.add_argument("--efrh2", type=lambda value: int(value, 0), nargs=2, required=True,
                        metavar=("CHANNEL0", "CHANNEL1"))
    parser.add_argument("--instance", type=lambda value: int(value, 0), default=0x4417)
    args = parser.parse_args()
    try:
        resistance, re_hash = factory_values(args.resistance)
        resonance, f0_hash = factory_values(args.resonance)
        payload = encode(args.instance, resistance, resonance, args.efrh2)
    except (ValueError, OSError) as error:
        parser.error(str(error))
    if args.output.resolve() in (args.resistance.resolve(), args.resonance.resolve()):
        parser.error("output must not replace either factory input")
    # Exclusive creation also refuses a symlink to any existing factory file.
    with args.output.open("xb") as output:
        output.write(payload)
    print(json.dumps({"bytes": len(payload), "sha256": hashlib.sha256(payload).hexdigest(),
                      "resistance_sha256": re_hash, "resonance_sha256": f0_hash}))


if __name__ == "__main__":
    main()
