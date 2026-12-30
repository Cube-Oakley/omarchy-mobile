#!/usr/bin/env python3
"""Exercise the legacy GPFS wire ABI with fake data in a temporary lab root."""
import ctypes
import errno
import os
from pathlib import Path
import struct
import subprocess
import tempfile

SOURCE = Path(__file__).resolve().parents[2] / "adapter/userspace/fingerprint/fp-gpfs-legacy.c"
with tempfile.TemporaryDirectory(prefix="op13-gpfs-test-") as temporary:
    root = Path(temporary)
    library = root / "gpfs.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-Wall", "-Wextra", "-Werror",
                    str(SOURCE), "-o", str(library)], check=True)
    api = ctypes.CDLL(str(library)).fp_gpfs_legacy
    api.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
    api.restype = ctypes.c_int
    os.environ["FP_GPFS_ROOT"] = str(root)
    base = "/data/vendor_de/0/fpdata/"
    folder = root / base[1:]
    folder.mkdir(parents=True)
    (root / "data/vendor/persist/data").mkdir(parents=True)
    (root / "mnt/vendor/persist/data").mkdir(parents=True)

    def request(cmd, name="template", data=b"", offset=0, count=None, backup=0, path=None):
        wire = bytearray(504 * 1024)
        struct.pack_into("<I", wire, 0, cmd)
        encoded = (path or base + name).encode()
        wire[4:4 + len(encoded)] = encoded
        if cmd <= 1:
            struct.pack_into("<III", wire, 260, offset, len(data) if count is None else count, backup)
            wire[272:272 + len(data)] = data
        elif cmd == 3:
            wire[260:260 + len(data)] = data
        buf = (ctypes.c_char * len(wire)).from_buffer(wire)
        assert api(buf, len(wire)) == 0
        error, size = struct.unpack_from("<II", wire, 4)
        return error, size, wire

    assert request(1, data=b"opaque-template")[0:2] == (0, 15)
    assert request(1, data=b"-second-chunk", offset=15)[0:2] == (0, 13)
    error, size, wire = request(0, count=100)
    assert (error, size, wire[12:12 + size]) == (0, 28, b"opaque-template-second-chunk")
    assert request(0, count=1, offset=28)[0:2] == (0, 0)  # EOF must terminate
    assert request(1, data=b"NEW", backup=1)[0] == 0
    assert (folder / "template.bak").read_bytes() == b"opaque-template-second-chunk"
    assert request(3, data=(base + "renamed").encode())[0] == 0
    assert request(2, "renamed")[0] == 0
    assert request(0, "missing", count=5)[0] == errno.ENOENT
    assert request(1, data=b"X", offset=0xFFFFFFFF)[0] == errno.EINVAL
    assert request(1, "large", count=1145967)[0:2] == (0, 500 * 1024)
    assert request(1, "large", offset=500 * 1024, count=633967)[0:2] == (0, 500 * 1024)
    assert request(1, "large", offset=1000 * 1024, count=121967)[0:2] == (0, 121967)
    assert (folder / "large").stat().st_size == 1145967
    assert request(1, count=0xFFFFFFFF)[0] == errno.EINVAL
    assert request(1, path="/etc/shadow", data=b"X")[0] == errno.EACCES
    assert request(1, path=base + "../escape", data=b"X")[0] == errno.EACCES
    assert request(1, path="/mnt/vendor/persist/data/factory", data=b"X")[0] == errno.EROFS
    outside = root / "outside"
    outside.write_bytes(b"unchanged")
    (folder / "link").symlink_to(outside)
    assert request(1, "link", b"X")[0] == errno.ELOOP
    assert outside.read_bytes() == b"unchanged"
    os.mkfifo(folder / "fifo")
    assert request(1, "fifo", b"X")[0] == errno.EINVAL
    raw = ctypes.create_string_buffer(272)
    struct.pack_into("<I", raw, 0, 1)
    assert api(raw, 271) == -1
    assert api(raw, 3) == -1
    raw[4:260] = b"X" * 256
    assert api(raw, 272) == 0
    assert struct.unpack_from("<I", raw, 4)[0] == errno.EINVAL
    folder.rename(folder.with_name("real"))
    folder.symlink_to(folder.with_name("real"), target_is_directory=True)
    assert request(1, "blocked", b"X")[0] != 0
    assert not (folder / "blocked").exists()
    del os.environ["FP_GPFS_ROOT"]
    assert request(1, "blocked", b"X")[0] == errno.EINVAL
    print("GPFS legacy: round trip, chunks, backup, EOF, rename/remove, bounds and confinement passed")
