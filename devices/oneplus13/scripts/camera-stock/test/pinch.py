#!/usr/bin/env python3
"""Synthetic two-finger pinch through a uinput touchscreen (test only).
pinch.py X Y D0 D1 MS [HOLD] [READY]: fingers at X, Y -+ D/2 (panel pixels, vertical),
spread from D0 to D1 over MS ms at 240 Hz, held HOLD ms, released. Touches
READY (a file) when the fingers go down."""
import fcntl, os, struct, sys, time
UI_SET_EVBIT, UI_SET_KEYBIT, UI_SET_ABSBIT, UI_SET_PROPBIT = 0x40045564, 0x40045565, 0x40045567, 0x4004556e
UI_DEV_SETUP, UI_ABS_SETUP, UI_DEV_CREATE = 0x405c5503, 0x401c5504, 0x5501
EV_SYN, EV_KEY, EV_ABS = 0, 1, 3
BTN_TOUCH, INPUT_PROP_DIRECT = 0x14a, 1
ABS_X, ABS_Y, ABS_MT_SLOT, ABS_MT_X, ABS_MT_Y, ABS_MT_ID = 0, 1, 0x2f, 0x35, 0x36, 0x39
fd = os.open('/dev/uinput', os.O_WRONLY | os.O_NONBLOCK)
for ev in (EV_SYN, EV_KEY, EV_ABS):
    fcntl.ioctl(fd, UI_SET_EVBIT, ev)
fcntl.ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH)
fcntl.ioctl(fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT)
for code, top in ((ABS_X, 1439), (ABS_Y, 3167), (ABS_MT_SLOT, 9), (ABS_MT_X, 1439), (ABS_MT_Y, 3167), (ABS_MT_ID, 65535)):
    fcntl.ioctl(fd, UI_SET_ABSBIT, code)
    fcntl.ioctl(fd, UI_ABS_SETUP, struct.pack('HHiiiiii', code, 0, 0, 0, top, 0, 0, 0))
fcntl.ioctl(fd, UI_DEV_SETUP, struct.pack('HHHH80sI', 3, 0x1234, 0x5679, 1, b'synthetic pinch touchscreen', 0))
fcntl.ioctl(fd, UI_DEV_CREATE)
time.sleep(2.0)
def emit(*events):
    os.write(fd, b''.join(struct.pack('qqHHi', 0, 0, t, c, v) for t, c, v in events) + struct.pack('qqHHi', 0, 0, EV_SYN, 0, 0))
x, y, d0, d1, ms = (int(a) for a in sys.argv[1:6])
hold = int(sys.argv[6]) if len(sys.argv) > 6 else 0
emit((EV_ABS, ABS_MT_SLOT, 0), (EV_ABS, ABS_MT_ID, 11), (EV_ABS, ABS_MT_X, x), (EV_ABS, ABS_MT_Y, y - d0 // 2),
     (EV_ABS, ABS_MT_SLOT, 1), (EV_ABS, ABS_MT_ID, 12), (EV_ABS, ABS_MT_X, x), (EV_ABS, ABS_MT_Y, y + d0 // 2),
     (EV_KEY, BTN_TOUCH, 1), (EV_ABS, ABS_X, x), (EV_ABS, ABS_Y, y - d0 // 2))
if len(sys.argv) > 7:
    open(sys.argv[7], 'w').close()
time.sleep(0.05)
steps = max(1, int(ms / 1000 * 240))
for i in range(1, steps + 1):
    time.sleep(1 / 240)
    d = d0 + (d1 - d0) * i / steps
    emit((EV_ABS, ABS_MT_SLOT, 0), (EV_ABS, ABS_MT_Y, int(y - d / 2)), (EV_ABS, ABS_MT_SLOT, 1), (EV_ABS, ABS_MT_Y, int(y + d / 2)),
         (EV_ABS, ABS_Y, int(y - d / 2)))
time.sleep(hold / 1000)
emit((EV_ABS, ABS_MT_SLOT, 0), (EV_ABS, ABS_MT_ID, -1), (EV_ABS, ABS_MT_SLOT, 1), (EV_ABS, ABS_MT_ID, -1), (EV_KEY, BTN_TOUCH, 0))
time.sleep(0.3)
