#!/usr/bin/env python3
"""sensreg.py BUS REG=VAL ...: write 8-bit registers of the tele sensor (0x1a
only) through i2c-dev; REG alone reads it back."""
import ctypes, fcntl, os, sys
I2C_RDWR = 0x0707
SENSOR = 0x1a
class Msg(ctypes.Structure):
    _fields_ = [('addr', ctypes.c_uint16), ('flags', ctypes.c_uint16), ('len', ctypes.c_uint16), ('buf', ctypes.c_void_p)]
class Data(ctypes.Structure):
    _fields_ = [('msgs', ctypes.POINTER(Msg)), ('nmsgs', ctypes.c_uint32)]
def xfer(fd, msgs):
    arr = (Msg * len(msgs))(*msgs)
    fcntl.ioctl(fd, I2C_RDWR, Data(arr, len(msgs)))
fd = os.open(f'/dev/i2c-{int(sys.argv[1])}', os.O_RDWR)
for arg in sys.argv[2:]:
    reg, _, val = arg.partition('=')
    reg = int(reg, 0)
    if val:
        b = bytes([reg >> 8, reg & 0xff, int(val, 0)])
        wb = ctypes.create_string_buffer(b, 3)
        xfer(fd, [Msg(SENSOR, 0, 3, ctypes.cast(wb, ctypes.c_void_p))])
    wb = ctypes.create_string_buffer(bytes([reg >> 8, reg & 0xff]), 2); rb = ctypes.create_string_buffer(1)
    xfer(fd, [Msg(SENSOR, 0, 2, ctypes.cast(wb, ctypes.c_void_p)), Msg(SENSOR, 1, 1, ctypes.cast(rb, ctypes.c_void_p))])
    print(hex(reg), rb.raw.hex())
