#!/usr/bin/env python3
"""mmio.py BASE OFF[,OFF...] : read 32-bit registers through /dev/mem (bring-up;
only while the block is clocked and powered, or the bus hangs)."""
import mmap, os, struct, sys
base = int(sys.argv[1], 0)
offs = [int(o, 0) for o in sys.argv[2].split(',')]
fd = os.open('/dev/mem', os.O_RDONLY | os.O_SYNC)
span = (max(offs) // 4096 + 1) * 4096
m = mmap.mmap(fd, span, mmap.MAP_SHARED, mmap.PROT_READ, offset=base)
print(' '.join(f'{o:#06x}={struct.unpack_from("<I", m, o)[0]:08x}' for o in offs))
