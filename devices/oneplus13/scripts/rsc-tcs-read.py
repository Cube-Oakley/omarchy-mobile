#!/usr/bin/env python3
"""rsc-tcs-read.py: read-only dump of the apps RSC (DRV2) TCS contents:
version, then per TCS the command enable mask and each enabled command's
address and data (RSC v3 register layout). /dev/mem mapped PROT_READ."""
import mmap, os, struct
DRV = 0x16520000
TCS_OFFSET, TCS_DIST, CMD_DIST = 0xd00, 672, 24
CMD_WAIT, CMD_ENABLE, CMD_ADDR, CMD_DATA = 0x20, 0x2C, 0x38, 0x3C
NAMES = {0: 'active', 1: 'active', 2: 'active', 3: 'sleep', 4: 'sleep', 5: 'wake', 6: 'wake'}
fd = os.open('/dev/mem', os.O_RDONLY | os.O_SYNC)
m = mmap.mmap(fd, 0x10000, mmap.MAP_SHARED, mmap.PROT_READ, offset=DRV)
rd = lambda off: struct.unpack('<I', m[off:off + 4])[0]
ver = rd(0)
print(f'DRV_ID {ver:#010x} (major {(ver >> 16) & 0xff}, minor {(ver >> 8) & 0xff})')
for tcs in range(7):
    base = TCS_OFFSET + TCS_DIST * tcs
    en = rd(base + CMD_ENABLE)
    wait = rd(base + CMD_WAIT)
    cmds = [(rd(base + CMD_ADDR + CMD_DIST * c), rd(base + CMD_DATA + CMD_DIST * c))
            for c in range(16) if en & (1 << c)]
    print(f'tcs {tcs} {NAMES[tcs]:6s} enable {en:#06x} wait {wait:#06x}: ' +
          ' '.join(f'{a:#07x}={d:#x}' for a, d in cmds))
