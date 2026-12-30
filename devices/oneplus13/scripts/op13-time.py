#!/usr/bin/env python3
"""The OnePlus 13's wall clock from the network (the Pixel's pixel-time).

  op13-time sync [--due]   ask NTP servers, set the clock, and move the RTC
                           anchor the next boot restores from; with --due only
                           when the last sync is older than SYNC_EVERY (the
                           NetworkManager dispatcher's way)
  op13-time status         the last sync

At boot rtc-clock.py --restore sets the clock from the PMK8550's counter and
an anchor (/var/lib/omarchy-mobile/rtc-anchor.json: a counter value and the
Unix time it stood for), set from the laptop over USB until now. Nothing
corrected the counter's drift in daily use. A sync asks three servers by SNTP
and uses the answer with the shortest round trip once two of them agree within
a second (one wrong or spoofed server sets nothing), steps the clock, and
writes a new anchor at the counter's next tick, so the next boot restores
within a second of network time. The RTC itself is never written.
Installed as /usr/local/lib/omarchy-mobile/oneplus13/op13-time.py.
"""
import json
import os
import socket
import struct
import sys
import time
from pathlib import Path

SERVERS = ('0.arch.pool.ntp.org', '1.arch.pool.ntp.org', '2.arch.pool.ntp.org')
STATE = Path('/var/lib/omarchy-mobile/time-sync.json')
ANCHOR = Path('/var/lib/omarchy-mobile/rtc-anchor.json')
RTC = Path('/sys/class/rtc/rtc0')
RTC_NAME = 'rtc-pm8xxx c400000.spmi:pmic@0:rtc@6100'
SYNC_EVERY = 6 * 3600
AGREE = 1.0
STEP = 0.05
NTP_EPOCH = 2208988800


def to_ntp(t):
    seconds = int(t)
    return seconds + NTP_EPOCH, int((t - seconds) * 2 ** 32)


def from_ntp(data):
    seconds, fraction = struct.unpack('!II', data)
    return seconds - NTP_EPOCH + fraction / 2 ** 32


def query(server, timeout=3.0):
    """(offset, round trip) from one server, or OSError/ValueError."""
    family, kind, proto, _, address = socket.getaddrinfo(server, 123, type=socket.SOCK_DGRAM)[0]
    request = bytearray(48)
    request[0] = 0x23                   # leap 0, version 4, client
    with socket.socket(family, kind, proto) as s:
        s.settimeout(timeout)
        t1 = time.time()
        struct.pack_into('!II', request, 40, *to_ntp(t1))
        s.sendto(request, address)
        reply, _ = s.recvfrom(512)
        t4 = time.time()
    if len(reply) < 48 or reply[0] & 7 != 4 or not 1 <= reply[1] <= 15 or reply[0] >> 6 == 3:
        raise ValueError(f'{server}: not a usable answer')
    if reply[24:32] != request[40:48]:
        raise ValueError(f'{server}: answer to another request')
    t2, t3 = from_ntp(reply[32:40]), from_ntp(reply[40:48])
    return ((t2 - t1) + (t3 - t4)) / 2, (t4 - t1) - (t3 - t2)


def rtc_edge():
    """The counter just after it ticks, and the clock's time then."""
    counter = RTC / 'since_epoch'
    start = int(counter.read_text())
    deadline = time.monotonic() + 1.5
    while time.monotonic() < deadline:
        now = int(counter.read_text())
        if now != start:
            return now, time.time()
        time.sleep(0.005)
    raise OSError('RTC did not tick')


def write_json(path, data, mode):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix('.new')
    fd = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, mode)
    with os.fdopen(fd, 'w') as stream:
        json.dump(data, stream, indent=2)
        stream.write('\n')
        stream.flush()
        os.fsync(stream.fileno())
    os.replace(temporary, path)


def load():
    try:
        return json.loads(STATE.read_text())
    except (OSError, ValueError):
        return {}


def sync(due_only):
    if due_only and time.time() - load().get('synced', 0) < SYNC_EVERY:
        return 0
    answers = []
    for server in SERVERS:
        try:
            answers.append((*query(server), server))
        except (OSError, ValueError) as error:
            print(f'op13-time: {server}: {error}', file=sys.stderr)
    answers.sort(key=lambda a: a[1])
    best = next((a for a in answers if any(b is not a and abs(b[0] - a[0]) < AGREE for b in answers)), None)
    if best is None:
        print(f'op13-time: no two servers agree ({len(answers)} answered)', file=sys.stderr)
        return 1
    offset, delay, server = best
    if abs(offset) >= STEP:
        time.clock_settime(time.CLOCK_REALTIME, time.time() + offset)
    moved = f'clock {"moved" if abs(offset) >= STEP else "kept"} by {offset:+.3f} s ({server}, {delay * 1000:.0f} ms)'
    anchored = 'no RTC anchor (no RTC)'
    if (RTC / 'name').exists() and (RTC / 'name').read_text().strip() == RTC_NAME:
        try:
            counter, now = rtc_edge()
            write_json(ANCHOR, dict(version=1, rtc_name=RTC_NAME, rtc_counter=counter,
                                    unix_epoch=round(now)), 0o600)
            anchored = 'RTC anchor moved'
        except OSError as error:
            anchored = f'no RTC anchor ({error})'
    write_json(STATE, {'synced': int(time.time()), 'offset': round(offset, 3), 'server': server}, 0o644)
    print(f'op13-time: {moved}, {anchored}')
    return 0


def main(args):
    if args in (['sync'], ['sync', '--due']):
        return sync('--due' in args)
    if args == ['status']:
        print(json.dumps(load()))
        return 0
    print(__doc__.split('\n\n')[1], file=sys.stderr)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
