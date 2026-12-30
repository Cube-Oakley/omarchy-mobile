#!/usr/bin/env python3
"""Make Waydroid's Mesa drive the OnePlus 13's Adreno 830.

The kernel reports the GPU as chip id 0xe844050001: core 0x44, major 0x05,
minor 0x00, patch 0x01, and fuse (speed bin) 0xe8 above. Mesa 26.0.8 in the
Waydroid vendor image lists the A830 only as exactly 0x44050000, so it refuses
the GPU ("unsupported GPU id 0x0 / chip id 0xe844050001"), Android's EGL has
no screen and surfaceflinger aborts at every start ("output buffer not gpu
writeable"). The host's Mesa 26.2.3 lists it twice, 0xffff44050000 and
0xffff44050001 (any fuse id), both with the same device info. This rewrites
the vendor's row to the host's second form, so it matches this GPU. That row's
device info is a placeholder in 26.0.8 ("Totally fake, just to get cffdump to
work": no a8xx_gen1 cache sizes, tile alignment or magic registers), and
rendering on the GPU with it hangs the GPU; it is good enough for Android's
EGL to find a screen while llvmpipe renders (docs/waydroid.md).

    patch-waydroid-mesa-a830.py VENDOR_IMG OUT_DIR

Writes OUT_DIR/lib64/libgallium_dri.so (the arm64_only vendor image has no
32-bit libraries: the Oryon cores cannot run them). On the phone it goes in
/var/lib/waydroid/overlay/vendor/lib64/ (Waydroid mounts that over /vendor),
so the image itself is never changed. Checked against Mesa 26.0.8 in
lineage-20.0-20260927-MAINLINE-waydroid_arm64_only-vendor; a vendor update
needs the script run again, and it refuses a library where the row is not
found exactly once. Compare devices/pixel7pro/waydroid/patch-mesa-g710.py.
"""
import hashlib
import struct
import subprocess
import sys
from pathlib import Path

OLD = struct.pack('<Q', 0x44050000)
NEW = struct.pack('<Q', 0xffff44050001)


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__.split('\n\n')[3])
    image, out = Path(sys.argv[1]), Path(sys.argv[2])
    dest = out / 'lib64' / 'libgallium_dri.so'
    dest.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(['debugfs', '-R', f'dump /lib64/libgallium_dri.so {dest}', str(image)],
                   check=True, capture_output=True)
    data = bytearray(dest.read_bytes())
    hits = []
    at = data.find(OLD)
    while at >= 0:
        hits.append(at)
        at = data.find(OLD, at + 1)
    # The row is {gpu_id, pad, chip_id, name, info}: the chip id follows a
    # zero gpu_id, and its name is "FD830".
    rows = [h for h in hits if data[h - 8:h] == bytes(8)]
    if len(rows) != 1 or NEW in data:
        dest.unlink()
        raise SystemExit(f'A830 row found {len(rows)} times; not patching')
    name = struct.unpack_from('<Q', data, rows[0] + 8)[0]
    if data[name:name + 6] != b'FD830\0':
        dest.unlink()
        raise SystemExit(f'the row at {rows[0]:#x} is not FD830; not patching')
    data[rows[0]:rows[0] + 8] = NEW
    dest.write_bytes(data)
    print(f'{dest}: row at {rows[0]:#x}, sha256 {hashlib.sha256(data).hexdigest()[:16]}')


if __name__ == '__main__':
    main()
