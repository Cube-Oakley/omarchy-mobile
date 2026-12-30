#!/usr/bin/env python3
"""fp-board-test.py [RESETS]: power the fingerprint sensor through
/dev/fingerprint_dev (stock's ioctls), pulse its reset RESETS times (3) and
count the sensor interrupts that answer each pulse, then switch it off.
The board driver is kernel/fingerprint/oneplus13-fp.c."""
import fcntl, os, struct, sys, time

IO = lambda n: 0x4f00 + n
IOW_I32 = lambda n: (1 << 30) | (4 << 16) | 0x4f00 + n
ENABLE_POWER, DISABLE_POWER, RESET, ENABLE_IRQ = IO(7), IO(8), IO(2), IO(3)
RD_IRQ_VALUE = IOW_I32(13)
MSG = struct.Struct('<iii128si128s')

def drain(fd, seconds):
    events, end = [], time.monotonic() + seconds
    while time.monotonic() < end:
        try:
            module, event, *_ = MSG.unpack(os.read(fd, MSG.size))
            events.append((module, event))
        except BlockingIOError:
            time.sleep(0.005)
    return events

fd = os.open('/dev/fingerprint_dev', os.O_RDWR | os.O_NONBLOCK)
try:
    fcntl.ioctl(fd, ENABLE_POWER)
    fcntl.ioctl(fd, ENABLE_IRQ)
    print('power on; irq line', struct.unpack('i', fcntl.ioctl(fd, RD_IRQ_VALUE, b'\0' * 4))[0])
    for i in range(int(sys.argv[1]) if len(sys.argv) > 1 else 3):
        t = time.monotonic()
        fcntl.ioctl(fd, RESET)
        ev = drain(fd, 0.5)
        irqs = sum(1 for m, e in ev if (m, e) == (3, 1))
        print(f'reset {i}: {irqs} sensor interrupts in 500 ms, others {[x for x in ev if x != (3, 1)]}, '
              f'irq line {struct.unpack("i", fcntl.ioctl(fd, RD_IRQ_VALUE, b"\0" * 4))[0]}')
finally:
    fcntl.ioctl(fd, DISABLE_POWER)
    os.close(fd)
    print('power off')
