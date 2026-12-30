#!/usr/bin/env python3
"""TV remote through the phone's infrared transmitter (LIRC, /dev/lirc0).

Usage: infrared.py remotes | send REMOTE BUTTON
       | raw nec|samsung|sony|rc5 ADDRESS COMMAND
Prints one JSON object: `remotes` the remotes and their buttons (and whether
a transmitter is there); `send` and `raw` ok and message.

The frames are built here, as pulse and space lengths, and go out raw through
ir-ctl: the kernel's encoders have NEC but not Samsung's (same bits, a
4.5 ms leader instead of 9 ms). Codes are each brand's common TV codes (a
button a brand's sets do not share is left out). The transmitter cannot
receive, so nothing can be learned or checked from the phone: a TV that
reacts is the test.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

DEVICE = Path(os.environ.get('OMARCHY_MOBILE_LIRC', '/dev/lirc0'))
USAGE = 'Usage: infrared.py remotes | send REMOTE BUTTON | raw nec|samsung|sony|rc5 ADDRESS COMMAND'

# Carrier (Hz) by protocol.
CARRIER = {'nec': 38000, 'samsung': 38000, 'sony': 40000, 'rc5': 36000}


def digits(table):
    return {str(n): code for n, code in enumerate(table)}


# REMOTE: name, protocol, address, {button: command}. Buttons the app knows:
# power, volume_up, volume_down, mute, channel_up, channel_down, input, menu,
# home, back, exit, up, down, left, right, ok, play, pause, 0-9.
REMOTES = {
    'samsung': ('Samsung', 'samsung', 0x07, {
        'power': 0x02, 'volume_up': 0x07, 'volume_down': 0x0B, 'mute': 0x0F,
        'channel_up': 0x12, 'channel_down': 0x10, 'input': 0x01, 'menu': 0x1A,
        'home': 0x79, 'back': 0x58, 'exit': 0x2D, 'up': 0x60, 'down': 0x61,
        'left': 0x65, 'right': 0x62, 'ok': 0x68, 'play': 0x47, 'pause': 0x4A,
        **digits([0x11, 0x04, 0x05, 0x06, 0x08, 0x09, 0x0A, 0x0C, 0x0D, 0x0E]),
    }),
    'lg': ('LG / Vizio', 'nec', 0x04, {
        'power': 0x08, 'volume_up': 0x02, 'volume_down': 0x03, 'mute': 0x09,
        'channel_up': 0x00, 'channel_down': 0x01, 'input': 0x0B, 'menu': 0x43,
        'home': 0x7C, 'back': 0x28, 'exit': 0x5B, 'up': 0x40, 'down': 0x41,
        'left': 0x07, 'right': 0x06, 'ok': 0x44,
        **digits([0x10 + n for n in range(10)]),
    }),
    'sony': ('Sony', 'sony', 0x01, {
        'power': 21, 'volume_up': 18, 'volume_down': 19, 'mute': 20,
        'channel_up': 16, 'channel_down': 17, 'input': 37, 'menu': 96,
        'up': 116, 'down': 117, 'left': 52, 'right': 51, 'ok': 101,
        **digits([9] + list(range(9))),
    }),
    'philips': ('Philips (RC5)', 'rc5', 0x00, {
        'power': 12, 'volume_up': 16, 'volume_down': 17, 'mute': 13,
        'channel_up': 32, 'channel_down': 33, 'input': 56,
        'up': 80, 'down': 81, 'left': 85, 'right': 86, 'ok': 87,
        **digits(list(range(10))),
    }),
}


def bits_lsb(value, count):
    return [(value >> i) & 1 for i in range(count)]


def pulse_distance(leader, data, one_space, zero_space=562, mark=562):
    """Leader, then a mark and a long (1) or short (0) space per bit, then a
    closing mark: NEC's and Samsung's coding."""
    out = list(leader)
    for bit in data:
        out += [mark, one_space if bit else zero_space]
    return out + [mark]


def nec(address, command):
    data = bits_lsb(address, 8) + bits_lsb(address ^ 0xFF, 8) + bits_lsb(command, 8) + bits_lsb(command ^ 0xFF, 8)
    return pulse_distance([9000, 4500], data, 1687)


def samsung(address, command):
    data = bits_lsb(address, 8) + bits_lsb(address, 8) + bits_lsb(command, 8) + bits_lsb(command ^ 0xFF, 8)
    return pulse_distance([4500, 4500], data, 1687)


def sony(address, command, frames=3):
    """SIRC 12 bit: 2.4 ms leader, 7 command and 5 address bits, a 1.2 or
    0.6 ms mark per bit, each after a 0.6 ms space; sent three times, a frame
    every 45 ms (TVs act on a repeated frame)."""
    frame = [2400]
    for bit in bits_lsb(command, 7) + bits_lsb(address, 5):
        frame += [600, 1200 if bit else 600]
    out = []
    for n in range(frames):
        if out:
            out.append(45000 - sum(frame))
        out += frame
    return out


def rc5(address, command, toggle=0):
    """RC5: 14 Manchester bits of 1.778 ms, most significant first: two start
    bits (the second the inverted 7th command bit, RC5X), toggle, 5 address
    and 6 command bits; a 1 is space then mark, a 0 mark then space."""
    word = [1, 1 - ((command >> 6) & 1), toggle & 1]
    word += [(address >> i) & 1 for i in range(4, -1, -1)]
    word += [(command >> i) & 1 for i in range(5, -1, -1)]
    halves = []   # True: carrier on, for 889 us
    for bit in word:
        halves += [False, True] if bit else [True, False]
    out, level = [], None
    for on in halves:
        if on == level:
            out[-1] += 889
        else:
            out.append(889)
            level = on
    if not halves[0]:
        out.pop(0)   # a leading space is silence
    if len(out) % 2 == 0:
        out.pop()    # nor is a trailing one sent
    return out


ENCODERS = {'nec': nec, 'samsung': samsung, 'sony': sony, 'rc5': rc5}


def available():
    return DEVICE.exists() and shutil.which('ir-ctl') is not None


def transmit(protocol, address, command):
    """(ok, message): one frame through ir-ctl."""
    if not available():
        return False, 'This phone has no infrared transmitter.'
    timings = ENCODERS[protocol](address, command)
    with tempfile.NamedTemporaryFile('w', prefix='omarchy-ir-', suffix='.txt', delete=False) as f:
        for n, length in enumerate(timings):
            f.write(f"{'pulse' if n % 2 == 0 else 'space'} {length}\n")
        path = f.name
    try:
        result = subprocess.run(['ir-ctl', '-d', str(DEVICE), f'--carrier={CARRIER[protocol]}',
                                 f'--send={path}'], capture_output=True, text=True, timeout=5)
    finally:
        os.unlink(path)
    if result.returncode != 0:
        return False, (result.stderr.strip().splitlines() or ['The transmitter refused the frame.'])[-1]
    return True, ''


def remotes():
    return {
        'available': available(),
        'remotes': [{'id': key, 'name': name, 'buttons': sorted(buttons)}
                    for key, (name, _protocol, _address, buttons) in REMOTES.items()],
    }


def main(args):
    if not args or args[0] == 'remotes':
        result = remotes()
    elif args[0] == 'send' and len(args) == 3 and args[1] in REMOTES and args[2] in REMOTES[args[1]][3]:
        _name, protocol, address, buttons = REMOTES[args[1]]
        ok, message = transmit(protocol, address, buttons[args[2]])
        result = {'ok': ok, 'message': message}
    elif args[0] == 'raw' and len(args) == 4 and args[1] in ENCODERS:
        try:
            address, command = int(args[2], 0), int(args[3], 0)
        except ValueError:
            print(USAGE, file=sys.stderr)
            return 2
        ok, message = transmit(args[1], address, command)
        result = {'ok': ok, 'message': message}
    else:
        print(USAGE, file=sys.stderr)
        return 2
    print(json.dumps(result))
    return 0 if result.get('ok', True) else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
