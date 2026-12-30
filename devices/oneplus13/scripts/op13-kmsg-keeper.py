#!/usr/bin/env python3
"""Keep the kernel's warnings and crashes on disk, across a forced reset.

  op13-kmsg-keeper.py [FILE]   (default /var/log/oneplus13/kernel-warnings.log)

The OnePlus 13 keeps nothing in RAM across a reset: ramoops is set up, but
its region comes back empty after a panic, cold or warm (October 13), and
the per-boot kernel log is a snapshot taken at desktop start. This copies
every kernel message at warning level or worse (priority 0-4: oopses, BUGs,
WARNs, lockups, errors) and a few informational ones (ALSO) from /dev/kmsg
to FILE, with the boot's ID at the top and the wall clock in each header
(`level,seq,usec,flags,wall=EPOCH;message`; the Pixel's keeper,
scripts/pixel-kmsg-keeper.py there).

Lines go to the page cache as they come and are flushed to disk at most once
a second, except a crash or warning (Oops, BUG, WARNING, Call trace, panic,
lockup, hung task, RCU stall), which is flushed at once. FILE is renamed to
FILE.1 past 4 MiB.
"""
import os
import select
import sys
import time

PATH = sys.argv[1] if len(sys.argv) > 1 else '/var/log/oneplus13/kernel-warnings.log'
LIMIT = 4 << 20
URGENT = (b'Oops', b'BUG', b'WARNING', b'Call trace', b'Kernel panic', b'Internal error',
          b'blocked for more than', b'rcu_preempt detected', b'self-detected stall', b'Unable to handle', b'LOCKUP',
          b'soft lockup')
# Informational lines kept too: sleeps and remote processors coming and going,
# and Wi-Fi: the driver, its MHI link and the station's associations (the
# firmware crash in a sleep of October 20 left no trace of what preceded it).
ALSO = (b'PM: suspend entry', b'PM: suspend exit', b'remoteproc',
        b'ath12k', b'mhi', b'wlp1s0')


def open_log():
    fd = os.open(PATH, os.O_WRONLY | os.O_CREAT | os.O_APPEND, 0o600)
    with open('/proc/sys/kernel/random/boot_id') as f:
        boot = f.read().strip()
    os.write(fd, f'=== boot {boot} at {time.strftime("%Y-%m-%d %H:%M:%S")}\n'.encode())
    os.fsync(fd)
    return fd


def main():
    out = open_log()
    kmsg = os.open('/dev/kmsg', os.O_RDONLY | os.O_NONBLOCK)    # from the start of the buffer
    poll = select.poll()
    poll.register(kmsg, select.POLLIN)
    dirty = False
    last_sync = time.monotonic()
    while True:
        # A second without news flushes what came before it.
        if not poll.poll(1000 if dirty else None):
            os.fsync(out)
            dirty = False
            last_sync = time.monotonic()
            continue
        try:
            record = os.read(kmsg, 8192)
        except BrokenPipeError:     # overwritten before it was read
            continue
        except BlockingIOError:
            continue
        header, _, message = record.partition(b';')
        try:
            level = int(header.split(b',', 1)[0]) & 7
        except ValueError:
            continue
        if level > 4 and not any(word in message for word in ALSO):
            continue
        # The kernel's clock stops in a sleep: the wall clock goes in the
        # header too (a field after the flags, as the kernel's own extra ones),
        # from the record's own time (CLOCK_MONOTONIC stops in a sleep alike),
        # so the backlog read at start gets its own times.
        try:
            usec = int(header.split(b',', 3)[2])
            wall = time.time() - time.monotonic() + usec / 1e6
        except (IndexError, ValueError):
            wall = time.time()
        record = b'%s,wall=%d;%s' % (header, wall, message)
        os.write(out, record if record.endswith(b'\n') else record + b'\n')
        dirty = True
        now = time.monotonic()
        if any(word in message for word in URGENT) or now - last_sync >= 1:
            os.fsync(out)
            dirty = False
            last_sync = now
        if os.fstat(out).st_size > LIMIT:
            os.fsync(out)
            os.close(out)
            os.replace(PATH, PATH + '.1')
            out = open_log()


if __name__ == '__main__':
    main()
