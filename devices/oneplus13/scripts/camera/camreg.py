#!/usr/bin/env python3
"""camreg.py BUS ADDR REG [COUNT]: read 16-bit-address registers (bytes) via
i2c-dev I2C_RDWR; camreg.py BUS scan REG: try every address."""
import ctypes, fcntl, os, sys
I2C_RDWR = 0x0707
class Msg(ctypes.Structure):
    _fields_ = [('addr', ctypes.c_uint16), ('flags', ctypes.c_uint16), ('len', ctypes.c_uint16), ('buf', ctypes.c_void_p)]
class Data(ctypes.Structure):
    _fields_ = [('msgs', ctypes.POINTER(Msg)), ('nmsgs', ctypes.c_uint32)]
def read(fd, addr, reg, n):
    wb = ctypes.create_string_buffer(bytes([reg >> 8, reg & 0xff]), 2); rb = ctypes.create_string_buffer(n)
    msgs = (Msg * 2)(Msg(addr, 0, 2, ctypes.cast(wb, ctypes.c_void_p)), Msg(addr, 1, n, ctypes.cast(rb, ctypes.c_void_p)))
    fcntl.ioctl(fd, I2C_RDWR, Data(msgs, 2))
    return rb.raw
bus = int(sys.argv[1]); fd = os.open(f'/dev/i2c-{bus}', os.O_RDWR)
if sys.argv[2] == 'scan':
    reg = int(sys.argv[3], 0)
    for a in range(0x08, 0x78):
        try: print(hex(a), read(fd, a, reg, 2).hex())
        except OSError: pass
else:
    addr, reg = int(sys.argv[2], 0), int(sys.argv[3], 0); n = int(sys.argv[4]) if len(sys.argv) > 4 else 2
    # CCI rejects long reads: two bytes at a time
    print(' '.join(read(fd, addr, r, 2).hex() for r in range(reg, reg + n, 2)))
