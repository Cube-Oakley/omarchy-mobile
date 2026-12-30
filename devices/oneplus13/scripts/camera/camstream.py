#!/usr/bin/env python3
"""camstream.py BUS ADDR TABLE [16]: write a stock FTM table (reg val delay mask,
byte data, 16-bit addresses) to a powered sensor, stream on (0x0100 = 1),
read the Sony frame counter (0x0005) a few times, stream off."""
import ctypes, fcntl, os, sys, time
I2C_RDWR = 0x0707
class Msg(ctypes.Structure):
    _fields_ = [('addr', ctypes.c_uint16), ('flags', ctypes.c_uint16), ('len', ctypes.c_uint16), ('buf', ctypes.c_void_p)]
class Data(ctypes.Structure):
    _fields_ = [('msgs', ctypes.POINTER(Msg)), ('nmsgs', ctypes.c_uint32)]
bus, addr = int(sys.argv[1]), int(sys.argv[2], 0)
fd = os.open(f'/dev/i2c-{bus}', os.O_RDWR)
def xfer(msgs):
    arr = (Msg * len(msgs))(*msgs); fcntl.ioctl(fd, I2C_RDWR, Data(arr, len(msgs)))
WIDE = len(sys.argv) > 4 and sys.argv[4] == '16'
def wr(reg, val, wide=None):
    wide = WIDE if wide is None else wide
    data = [reg >> 8, reg & 0xff] + ([val >> 8, val & 0xff] if wide else [val & 0xff])
    b = ctypes.create_string_buffer(bytes(data), len(data))
    xfer([Msg(addr, 0, len(data), ctypes.cast(b, ctypes.c_void_p))])
def rd(reg):
    w = ctypes.create_string_buffer(bytes([reg >> 8, reg & 0xff]), 2); r = ctypes.create_string_buffer(1)
    xfer([Msg(addr, 0, 2, ctypes.cast(w, ctypes.c_void_p)), Msg(addr, 1, 1, ctypes.cast(r, ctypes.c_void_p))])
    return r.raw[0]
cells = [int(x) for x in open(sys.argv[3]).read().split()]
n = 0
for i in range(0, len(cells), 4):
    reg, val, delay = cells[i], cells[i + 1], cells[i + 2]
    wr(reg, val); n += 1
    if delay: time.sleep(delay / 1000)
print('wrote', n, 'registers; mode select before stream on:', rd(0x0100))
wr(0x0100, 0x0100 if WIDE else 1)
time.sleep(0.05)
counts = []
for _ in range(6):
    counts.append(rd(0x0005)); time.sleep(0.1)
print('stream on: mode select', rd(0x0100), 'frame counter', counts)
wr(0x0100, 0)
