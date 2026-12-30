#!/usr/bin/env python3
"""Privately decode an APS JPEG and its MPF gain map; no quality-parity claim.

Requires ffmpeg/ffprobe on the inspecting host. Original bytes are never edited.
Only selected non-location metadata and hashes are printed.
"""
import argparse
import datetime
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile
from zoneinfo import ZoneInfo


def segments(data):
    if data[:2] != b"\xff\xd8":
        raise ValueError("missing JPEG SOI")
    pos = 2
    while pos < len(data):
        if data[pos] != 255:
            raise ValueError("invalid JPEG header")
        while pos < len(data) and data[pos] == 255:
            pos += 1
        marker = data[pos]
        pos += 1
        length = struct.unpack_from(">H", data, pos)[0]
        if length < 2 or pos + length > len(data):
            raise ValueError("invalid JPEG segment size")
        yield marker, pos + 2, data[pos + 2:pos + length]
        if marker == 218:
            return
        pos += length
    raise ValueError("missing JPEG scan")


class Tiff:
    def __init__(self, data):
        self.data = data
        if data[:2] not in (b"II", b"MM"):
            raise ValueError("invalid TIFF byte order")
        self.order = "<" if data[:2] == b"II" else ">"
        if self.number("H", 2) != 42:
            raise ValueError("invalid TIFF header")

    def number(self, fmt, offset):
        return struct.unpack_from(self.order + fmt, self.data, offset)[0]

    def ifd(self, offset):
        count = self.number("H", offset)
        if count > 4096 or offset + 2 + count * 12 + 4 > len(self.data):
            raise ValueError("invalid TIFF directory")
        entries = {}
        for pos in range(offset + 2, offset + 2 + count * 12, 12):
            tag, kind, count, value = struct.unpack_from(self.order + "HHII", self.data, pos)
            if tag in entries:
                raise ValueError("duplicate TIFF tag")
            size = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 7: 1, 9: 4, 10: 8}.get(kind)
            if size is None:
                continue
            length = size * count
            start = pos + 8 if length <= 4 else value
            if start + length > len(self.data):
                raise ValueError("out-of-range TIFF entry")
            raw = self.data[start:start + length]
            if kind == 2:
                decoded = raw.rstrip(b"\0").decode("ascii", errors="strict")
            elif kind in (3, 4) and count == 1:
                decoded = struct.unpack(self.order + ("H" if kind == 3 else "I"), raw)[0]
            else:
                decoded = raw
            entries[tag] = decoded
        return entries


def decode(path):
    info = json.loads(subprocess.check_output([
        "ffprobe", "-v", "error", "-show_entries", "stream=width,height,codec_name",
        "-of", "json", str(path)]))["streams"]
    if len(info) != 1 or info[0]["codec_name"] != "mjpeg":
        raise ValueError("unexpected image stream")
    subprocess.run(["ffmpeg", "-v", "error", "-xerror", "-i", str(path),
                    "-frames:v", "1", "-f", "null", "-"], check=True)
    return info[0]


def inspect(path, expected_rotation, capture_time, zone):
    if not 4 <= path.stat().st_size <= 64 * 1024 * 1024:
        raise ValueError("unsupported JPEG size")
    data = path.read_bytes()
    result = {"sha256": hashlib.sha256(data).hexdigest(), "bytes": len(data),
              "primary": decode(path), "stock_quality": "unverified"}
    exif = mpf = None
    for marker, start, payload in segments(data):
        if marker == 225 and payload.startswith(b"Exif\0\0"):
            if exif is not None:
                raise ValueError("duplicate EXIF")
            exif = Tiff(payload[6:])
        if marker == 226 and payload.startswith(b"MPF\0"):
            if mpf is not None:
                raise ValueError("duplicate MPF")
            mpf = start + 4, Tiff(payload[4:])
    if exif is None:
        raise ValueError("missing stock EXIF")
    tags = exif.ifd(exif.number("I", 4))
    detail = exif.ifd(tags[34665])
    result["exif"] = {"make": tags[271], "model": tags[272], "orientation": tags[274],
                      "date": tags[306], "date_original": detail[36867],
                      "width": detail[40962], "height": detail[40963]}
    if expected_rotation is not None and tags[274] != {0: 1, 90: 6, 180: 3, 270: 8}[expected_rotation]:
        raise ValueError("unexpected EXIF orientation")
    if capture_time is not None:
        expected = datetime.datetime.fromtimestamp(int(capture_time.read_text()) / 1000,
                    ZoneInfo(zone)).strftime("%Y:%m:%d %H:%M:%S")
        if tags[306] != expected or detail[36867] != expected:
            raise ValueError("EXIF capture date differs from recorded capture time in the selected timezone")
    if mpf is not None:
        base, tiff = mpf
        tags = tiff.ifd(tiff.number("I", 4))
        if tags[45057] != 2 or len(tags[45058]) != 32:
            raise ValueError("unsupported MPF image count")
        entries = [struct.unpack_from(tiff.order + "IIIHH", tags[45058], offset) for offset in (0, 16)]
        if entries[0][2] != 0:
            raise ValueError("unexpected primary MPF offset")
        result["mpf"] = []
        with tempfile.TemporaryDirectory(prefix="aps-jpeg-private-") as temporary:
            for index, (_, length, offset, _, _) in enumerate(entries):
                start = 0 if index == 0 else base + offset
                if length < 4 or start + length > len(data):
                    raise ValueError("MPF image exceeds container")
                image = data[start:start + length]
                # Stock JPEGR includes 16 zero bytes in the second MPF entry.
                # Keep them in the file passed to the decoder and in its hash.
                end = len(image)
                while end and image[end - 1] == 0 and len(image) - end < 16:
                    end -= 1
                if image[:2] != b"\xff\xd8" or image[end - 2:end] != b"\xff\xd9":
                    raise ValueError("invalid MPF image boundaries")
                target = Path(temporary) / f"image-{index}.jpg"
                target.write_bytes(image)
                result["mpf"].append({"bytes": length, "padding": length - end, **decode(target)})
        result["gain_map_namespace"] = b"http://ns.adobe.com/hdr-gain-map/1.0/" in data
        if not result["gain_map_namespace"]:
            raise ValueError("MPF has no inspected HDR gain-map namespace")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("jpeg", type=Path)
    parser.add_argument("--rotation", type=int, choices=(0, 90, 180, 270))
    parser.add_argument("--capture-time", type=Path, help="collector's capture-time-ms file")
    parser.add_argument("--timezone", default="UTC", help="expected EXIF timezone, defaults to the original UTC lab")
    args = parser.parse_args()
    inspect(args.jpeg, args.rotation, args.capture_time, args.timezone)
