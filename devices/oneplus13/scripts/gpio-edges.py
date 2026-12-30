#!/usr/bin/env python3
"""Count rising edges on a GPIO line through the kernel's GPIO character
device (uAPI v2 edge events, interrupt driven).
    gpio-edges.py /dev/gpiochipN LINE [seconds]"""
import ctypes, fcntl, os, select, struct, sys, time

chip, line = sys.argv[1], int(sys.argv[2])
secs = float(sys.argv[3]) if len(sys.argv) > 3 else 2.0
REQ_SIZE = 592
GET_LINE = (3 << 30) | (REQ_SIZE << 16) | (0xB4 << 8) | 0x07
INPUT, RISING = 1 << 2, 1 << 4
req = bytearray(REQ_SIZE)
struct.pack_into('<I', req, 0, line)                  # offsets[0]
req[256:256 + 11] = b'edge-count\0'                   # consumer
struct.pack_into('<Q', req, 288, INPUT | RISING)      # config.flags
struct.pack_into('<I', req, 288 + 272, 1)             # num_lines
buf = (ctypes.c_char * REQ_SIZE).from_buffer(req)
fd = os.open(chip, os.O_RDWR)
fcntl.ioctl(fd, GET_LINE, buf)
lfd = struct.unpack_from('<i', req, REQ_SIZE - 4)[0]
stamps = []
end = time.monotonic() + secs
while time.monotonic() < end:
    r, _, _ = select.select([lfd], [], [], max(0, end - time.monotonic()))
    if not r:
        break
    data = os.read(lfd, 48 * 64)
    for i in range(0, len(data), 48):
        stamps.append(struct.unpack_from('<Q', data, i)[0])
os.close(lfd)
n = len(stamps)
if n > 1:
    iv = sorted((b - a) / 1e6 for a, b in zip(stamps, stamps[1:]))
    print(f'line {line}: {n} rising edges in {secs:.1f} s ({n / secs:.1f}/s), '
          f'interval median {iv[len(iv) // 2]:.2f} ms, min {iv[0]:.2f}, max {iv[-1]:.2f}')
else:
    print(f'line {line}: {n} rising edges in {secs:.1f} s')
