#!/usr/bin/env python3
"""touch-two.py SCENARIO: two synthetic fingers through one uinput
touchscreen (test only; panel pixels 1440x3168).

  edge-then-app   finger A starts a back swipe at the left edge (claimed by
                  the strip after it moves inward), finger B lands in the
                  middle (an app), A lifts, then B lifts: this morning's stuck
                  touch on the shell (October 23)
  app-then-edge   B down in the app first, then A's edge swipe, A lifts, B lifts
"""
import fcntl, os, struct, sys, time

UI_SET_EVBIT, UI_SET_KEYBIT, UI_SET_ABSBIT, UI_SET_PROPBIT = 0x40045564, 0x40045565, 0x40045567, 0x4004556e
UI_DEV_SETUP, UI_ABS_SETUP, UI_DEV_CREATE, UI_DEV_DESTROY = 0x405c5503, 0x401c5504, 0x5501, 0x5502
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
fcntl.ioctl(fd, UI_DEV_SETUP, struct.pack('HHHH80sI', 3, 0x1234, 0x5679, 1, b'synthetic two-finger touchscreen', 0))
fcntl.ioctl(fd, UI_DEV_CREATE)
time.sleep(2.0)

def emit(*events):
    os.write(fd, b''.join(struct.pack('qqHHi', 0, 0, t, c, v) for t, c, v in events) +
             struct.pack('qqHHi', 0, 0, EV_SYN, 0, 0))

ids = {0: 100, 1: 200}
active = set()
def down(slot, x, y):
    active.add(slot)
    emit((EV_ABS, ABS_MT_SLOT, slot), (EV_ABS, ABS_MT_ID, ids[slot]), (EV_ABS, ABS_MT_X, x), (EV_ABS, ABS_MT_Y, y),
         (EV_KEY, BTN_TOUCH, 1), (EV_ABS, ABS_X, x), (EV_ABS, ABS_Y, y))
def move(slot, x, y):
    emit((EV_ABS, ABS_MT_SLOT, slot), (EV_ABS, ABS_MT_X, x), (EV_ABS, ABS_MT_Y, y), (EV_ABS, ABS_X, x), (EV_ABS, ABS_Y, y))
def up(slot):
    active.discard(slot)
    events = [(EV_ABS, ABS_MT_SLOT, slot), (EV_ABS, ABS_MT_ID, -1)]
    if not active:
        events.append((EV_KEY, BTN_TOUCH, 0))
    emit(*events)
def edge_swipe(steps=20):
    down(0, 8, 1500)
    for i in range(1, steps + 1):
        time.sleep(1 / 240)
        move(0, 8 + i * 15, 1500)

scenario = sys.argv[1] if len(sys.argv) > 1 else 'edge-then-app'
if scenario == 'edge-then-app':
    edge_swipe()
    down(1, 720, 1700)
    for i in range(1, 15):
        time.sleep(1 / 240)
        move(1, 720, 1700 - i * 10)
    up(0)
    time.sleep(0.05)
    up(1)
elif scenario == 'bottom-then-app':
    # A at the bottom edge (the navigation strip, claimed going up), B in the app.
    down(0, 720, 3160)
    for i in range(1, 21):
        time.sleep(1 / 240)
        move(0, 720, 3160 - i * 15)
    down(1, 400, 1400)
    for i in range(1, 15):
        time.sleep(1 / 240)
        move(1, 400, 1400 - i * 10)
    up(0)
    time.sleep(0.05)
    up(1)
elif scenario == 'grip-flick':
    # P (slot 0) flicks the app; Q (slot 1) rests at the left edge and creeps
    # inward (the back strip claims it); P lifts and flicks again (the focus
    # goes back to the app); Q lifts; P lifts.
    def flick(y0):
        down(0, 720, y0)
        for i in range(1, 12):
            time.sleep(1 / 240)
            move(0, 720, y0 - i * 25)
    flick(2200)
    down(1, 8, 1500)
    for i in range(1, 7):
        time.sleep(1 / 120)
        move(1, 8 + i * 6, 1500)
    up(0)
    time.sleep(0.1)
    flick(2200)
    up(1)
    time.sleep(0.1)
    up(0)
elif scenario == 'app-then-edge':
    down(1, 720, 1700)
    time.sleep(0.05)
    edge_swipe()
    up(0)
    time.sleep(0.05)
    up(1)
time.sleep(0.5)
fcntl.ioctl(fd, UI_DEV_DESTROY)
print('done', scenario)
