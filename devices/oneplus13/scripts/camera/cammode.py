#!/usr/bin/env python3
"""cammode.py BUS ADDR [TABLE]: the mode a Sony (SMIA++) sensor would stream.

With TABLE (camstream.py's format: register value delay mask), writes it
first, without streaming. Then reads the standard registers back and
derives the CSI-2 output: size, data format, lanes, PLL and the link rate.
The sensor must be powered (oneplus13-camera-probe sensor_power = 1).
"""
import ctypes, fcntl, os, sys, time

I2C_RDWR = 0x0707


class Msg(ctypes.Structure):
    _fields_ = [('addr', ctypes.c_uint16), ('flags', ctypes.c_uint16),
                ('len', ctypes.c_uint16), ('buf', ctypes.c_void_p)]


class Data(ctypes.Structure):
    _fields_ = [('msgs', ctypes.POINTER(Msg)), ('nmsgs', ctypes.c_uint32)]


bus, addr = int(sys.argv[1]), int(sys.argv[2], 0)
fd = os.open(f'/dev/i2c-{bus}', os.O_RDWR)


def xfer(msgs):
    arr = (Msg * len(msgs))(*msgs)
    fcntl.ioctl(fd, I2C_RDWR, Data(arr, len(msgs)))


def wr(reg, val):
    b = ctypes.create_string_buffer(bytes([reg >> 8, reg & 0xff, val & 0xff]), 3)
    xfer([Msg(addr, 0, 3, ctypes.cast(b, ctypes.c_void_p))])


def rd(reg, n=1):
    """Big-endian value of n consecutive byte registers (one byte per read)."""
    v = 0
    for r in range(reg, reg + n):
        w = ctypes.create_string_buffer(bytes([r >> 8, r & 0xff]), 2)
        b = ctypes.create_string_buffer(1)
        xfer([Msg(addr, 0, 2, ctypes.cast(w, ctypes.c_void_p)),
              Msg(addr, 1, 1, ctypes.cast(b, ctypes.c_void_p))])
        v = v << 8 | b.raw[0]
    return v


if len(sys.argv) > 3:
    cells = [int(x) for x in open(sys.argv[3]).read().split()]
    for i in range(0, len(cells), 4):
        wr(cells[i], cells[i + 1])
        if cells[i + 2]:
            time.sleep(cells[i + 2] / 1000)
    print(f'wrote {len(cells) // 4} registers')

R = {name: rd(reg, n) for name, reg, n in [
    ('model', 0x0016, 2), ('mode_select', 0x0100, 1), ('orientation', 0x0101, 1),
    ('csi_format', 0x0112, 2), ('csi_lanes', 0x0114, 1), ('extclk', 0x0136, 2),
    ('vt_pix_clk_div', 0x0301, 1), ('vt_sys_clk_div', 0x0303, 1),
    ('pre_pll_div', 0x0305, 1), ('pll_mpy', 0x0306, 2),
    ('op_pix_clk_div', 0x0309, 1), ('op_sys_clk_div', 0x030b, 1),
    ('op_pre_pll_div', 0x030d, 1), ('op_pll_mpy', 0x030e, 2), ('pll_mode', 0x0310, 1),
    ('frame_length', 0x0340, 2), ('line_length', 0x0342, 2),
    ('x_start', 0x0344, 2), ('y_start', 0x0346, 2), ('x_end', 0x0348, 2), ('y_end', 0x034a, 2),
    ('x_out', 0x034c, 2), ('y_out', 0x034e, 2),
    ('x_odd_inc', 0x0383, 1), ('y_odd_inc', 0x0387, 1),
    ('binning', 0x0900, 1), ('binning_type', 0x0901, 1),
    ('scale_mode', 0x0401, 1), ('scale_m', 0x0404, 2),
    ('dig_crop_w', 0x0408, 4), ('req_link_mbps', 0x0820, 4),
    ('coarse_integration', 0x0202, 2), ('analog_gain', 0x0204, 2),
]}
for k, v in R.items():
    print(f'{k:20} 0x{v:x} ({v})')

extclk = R['extclk'] / 256  # MHz, 8.8 fixed point
lanes = R['csi_lanes'] + 1
bpp = R['csi_format'] & 0xff
if R['op_pre_pll_div'] and R['op_sys_clk_div']:
    op_sys = extclk / R['op_pre_pll_div'] * R['op_pll_mpy'] / R['op_sys_clk_div']
    print(f'\nop_sys_clk {op_sys:.1f} MHz (one lane\'s bit rate if op_sys_clk_div is per bit)')
if R['req_link_mbps']:
    print(f'requested link rate {R["req_link_mbps"] / 65536:.1f} Mbps a lane (0x0820, 16.16)')
vt = extclk / max(R['pre_pll_div'], 1) * R['pll_mpy']
print(f'vt pll {vt:.1f} MHz; output {R["x_out"]}x{R["y_out"]} RAW{bpp}, {lanes} lanes')
if R['frame_length'] and R['line_length'] and R['vt_pix_clk_div'] and R['vt_sys_clk_div']:
    pix = vt / R['vt_pix_clk_div'] / R['vt_sys_clk_div']
    print(f'pixel clock about {pix:.1f} MHz -> {pix * 1e6 / R["frame_length"] / R["line_length"]:.1f} fps (per SMIA; Sony multiplies by its pixel lanes)')
