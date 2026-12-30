#!/usr/bin/env python3
"""Whether the OnePlus 13 is moving, from the sensor hub's motion detector.

op13-motion holds the hub's absolute motion detector open: it runs on the
accelerometer's own motion interrupt in the hub's low-power island, reports
only a change, and wakes the phone for it. This keeps its last word in
STATE, for programs that should rest while the phone lies still rather than
wake to look again:

  {"moving": false, "since": 12345.6, "moved": 12340.2}

since is when the state began and moved when the last movement began, in
CLOCK_BOOTTIME seconds (which count sleep; moved 0 before any). A movement
can be short: picked up, the detector said still again a second later
(October 21), so what rests until the phone moves compares moved, not the
state alone.
The car key stops listening for a car at the edge of its range until the
phone moves, and the suspend adapter looks for a pickup under the dark clock
when it moves rather than each minute. STATE is missing while the detector
is not running: they then keep to their timers.

A start of movement holds the phone up MOVE_HOLD (an inhibit file of the
session's sleep policy), so those programs see it before the phone sleeps
again. Started at boot by the session (native-persistent-session.sh).
"""
import contextlib
import json
import os
import pwd
import select
import signal
import subprocess
import sys
import time

READER_DIR = '/opt/oneplus13-sensors/motion'
READER = os.path.join(READER_DIR, 'op13-motion')
LIBRARY = '/opt/oneplus13-sensors'      # the sensor stack's libssc (wakes the phone for events)
STATE_DIR = '/run/omarchy-mobile'
STATE = os.path.join(STATE_DIR, 'motion.json')
SESSION = '/etc/omarchy-mobile/session'
MOVE_HOLD = 2.0
RETRY_FIRST, RETRY_MAX = 5, 120


def boottime():
    return time.clock_gettime(time.CLOCK_BOOTTIME)


def session_uid():
    """The desktop user's uid (/etc/omarchy-mobile/session user=NAME), or None."""
    try:
        with open(SESSION) as f:
            for line in f:
                key, _, value = line.strip().partition('=')
                if key == 'user':
                    return pwd.getpwnam(value).pw_uid
    except (OSError, KeyError):
        pass
    return None


def hold_path():
    uid = session_uid()
    uid = 0 if uid is None else uid
    return f'/run/user/{uid}/omarchy-mobile-sleep-inhibit/motion'


def write_state(moving, since, moved=0.0):
    os.makedirs(STATE_DIR, mode=0o755, exist_ok=True)
    temp = STATE + '.new'
    with open(temp, 'w') as f:
        json.dump({'moving': moving, 'since': round(since, 1), 'moved': round(moved, 1)}, f)
    os.chmod(temp, 0o644)
    os.replace(temp, STATE)


def clear_state():
    with contextlib.suppress(OSError):
        os.unlink(STATE)


def hold(on):
    """The sleep policy's inhibit file, with this service's PID (it drops
    the file itself if the service is gone)."""
    path = hold_path()
    if not on:
        with contextlib.suppress(OSError):
            os.unlink(path)
        return
    if not os.path.isdir(os.path.dirname(path)):
        return
    with contextlib.suppress(OSError):
        with open(path, 'w') as f:
            f.write(f'{os.getpid()}\n')
        os.chmod(path, 0o644)


class Stop(Exception):
    """SIGTERM or SIGINT: out of any wait at once (select would go on)."""


def run_reader():
    """op13-motion until it ends: its lines into STATE. True if it ever
    reported (it opened the detector)."""
    env = dict(os.environ, LD_LIBRARY_PATH=LIBRARY)
    env.pop('LIBSSC_SUSPEND_MODE', None)
    # Unbuffered: select sees every line still to read.
    proc = subprocess.Popen([READER], stdout=subprocess.PIPE, env=env, bufsize=0)
    fd = proc.stdout.fileno()
    reported, moving, held_until, pending, moved = False, None, None, b'', 0.0
    try:
        while True:
            timeout = None if held_until is None else max(0, held_until - time.monotonic())
            ready, _, _ = select.select([fd], [], [], timeout)
            if held_until is not None and time.monotonic() >= held_until:
                hold(False)
                held_until = None
            if not ready:
                continue
            chunk = os.read(fd, 4096)
            if not chunk:
                break
            *lines, pending = (pending + chunk).split(b'\n')
            for line in lines:
                word = line.decode(errors='replace').strip()
                if word not in ('still', 'moving'):
                    print(f'op13-motion: {word}', flush=True)
                    continue
                reported = True
                now = word == 'moving'
                if now == moving:
                    continue
                if now and moving is not None:
                    hold(True)
                    held_until = time.monotonic() + MOVE_HOLD
                moving, since = now, boottime()
                if moving:
                    moved = since
                write_state(moving, since, moved)
                print(f'{time.strftime("%H:%M:%S")} {word}', flush=True)
    finally:
        hold(False)
        clear_state()
        if proc.poll() is None:
            proc.send_signal(signal.SIGTERM)
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
    return reported


def main():
    def on_signal(*_):
        raise Stop()
    signal.signal(signal.SIGTERM, on_signal)
    signal.signal(signal.SIGINT, on_signal)
    wait = RETRY_FIRST
    try:
        while True:
            try:
                reported = run_reader()
            except OSError as error:
                print(f'op13-motion: {error}', flush=True)
                reported = False
            # The detector closed (the sensor hub restarted) or never opened.
            wait = RETRY_FIRST if reported else min(wait * 2, RETRY_MAX)
            print(f'op13-motion ended; again in {wait} s', flush=True)
            time.sleep(wait)
    except Stop:
        pass
    return 0


if __name__ == '__main__':
    sys.exit(main())
