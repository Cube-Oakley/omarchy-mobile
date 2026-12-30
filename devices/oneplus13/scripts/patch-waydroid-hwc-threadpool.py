#!/usr/bin/env python3
"""Stop Waydroid's hwcomposer aborting at start on the OnePlus 13.

hwc_binder_thread (hardware/waydroid, the thread that serves the
WaydroidDisplay HIDL interface) begins with configureRpcThreadpool(1, true).
The composer service's main thread configures and starts a larger pool
itself, and once it has, a smaller configuration aborts the process
("Binder threadpool cannot be shrunk after starting"). Which thread gets
there first is a race: on the Pixel 7 Pro the binder thread did; on the
OnePlus 13 the main thread does, so the composer aborted at every start,
surfaceflinger lost it and Android's init gave up (October 15). The call
only sizes the pool; without it the thread joins the pool as it is.

    patch-waydroid-hwc-threadpool.py IN_SO OUT_SO

IN_SO is devices/pixel7pro/waydroid/patch-hwc-hotplug.py's output (the
vendor's hwcomposer.waydroid.so, build ID 8937ba8f..., the same library in the
arm64 and arm64_only vendor images); the call at 0x3eee8 becomes a NOP. OUT_SO
goes in /var/lib/waydroid/overlay/vendor/lib64/hw/ on the phone.
"""
import hashlib
import struct
import sys
from pathlib import Path

CALL = 0x3eee8
BL_CONFIGURE = struct.pack('<I', 0x9400b3de)   # bl configureRpcThreadpool@plt
NOP = struct.pack('<I', 0xd503201f)


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__.split('\n\n')[2])
    data = bytearray(Path(sys.argv[1]).read_bytes())
    if data[CALL:CALL + 4] == NOP:
        raise SystemExit('already patched')
    # mov w0, #1; mov w1, #1 before the call, as in the build checked.
    if data[CALL - 8:CALL + 4] != bytes.fromhex('20008052' '21008052') + BL_CONFIGURE:
        raise SystemExit(f'no configureRpcThreadpool(1, true) call at {CALL:#x}; not patching')
    data[CALL:CALL + 4] = NOP
    Path(sys.argv[2]).write_bytes(data)
    print(f'{sys.argv[2]}: sha256 {hashlib.sha256(data).hexdigest()[:16]}')


if __name__ == '__main__':
    main()
