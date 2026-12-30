#!/usr/bin/env python3
"""USB connector overheat guard for the OnePlus 13 (stock's usbtemp v2).

A wet or dirty USB-C connector can heat up while charging. Stock's OPLUS
charger cuts the input when the connector thermistor (PMIH0108's
usb_therm) runs hot against the battery, and keeps it off until the cable
is unplugged (oplus,support_usbtemp_protect_v2 in stock's device tree):

  - battery below 50 C: connector at 57 C or more and 7 C or more above the
    battery; battery at 50 C or more: 69 C and 12 C (15 C from 60 C);
  - or the connector rising 3 C or more within a short window (stock counts
    30 or 20 of its fast samples; here 10 s, and only from 45 C).

The charger input is stopped by writing 0 to the battery manager's USB
input current limit (kernel/power/0002 makes it writable): the firmware
then keeps the input off until the cable is replugged, which is stock's
recovery too. Without that patch the guard only reports what it would do.

It also holds the battery at the shell's charge limit (Settings > Battery),
since it owns the input limit: the shell writes the percentage to
LIMIT_FILE, as to a charger's charge_control_end_threshold. At the limit the
input drops to a 50 mA trickle (the firmware's step; less reads as 0, and an
explicit 0 latches the input off until a replug), so the battery slowly
discharges with the screen on and barely moves asleep (about 39 mA); 2 %
below the limit the input goes back to what it was. The firmware keeps a
limit written to it across cables (and takes no write to withdraw it), so a
hold outlasts an unplug: the next cable starts at the trickle until the
battery is 2 % under the limit, then gets the input from before (a
computer port, when the hold began on another kind, its own 500 mA; on
October 21 a laptop stayed at the trickle and the phone drained on it).

And it raises the input on computer ports: the firmware takes a port it
detects as SDP (a computer's data port) at USB 2.0's 500 mA and charges at
about 35 mA with the screen on, although a USB-C port may offer 1.5 or
3 A (the laptop's offers 3 A). The phone sees no Type-C current
advertisement here, so the guard tries 1.5 A on such a port and goes back
to 500 mA until a replug if VBUS sags under 4.5 V for 3 s (a port that
cannot supply it).

    oneplus13-usbtemp-guard.py [--once]   (--once prints the inputs and exits)
"""
import collections
import glob
import json
import os
import pwd
import signal
import sys
import time

USB = '/sys/class/power_supply/qcom-battmgr-usb'
BAT = '/sys/class/power_supply/qcom-battmgr-bat'
LIMIT_DIR = '/run/omarchy-mobile/charge-limit/oneplus13-usb'
LIMIT_FILE = os.path.join(LIMIT_DIR, 'charge_control_end_threshold')
SESSION = '/etc/omarchy-mobile/session'   # the desktop's account (root without it)
TRICKLE = 50000                # uA: the firmware's smallest non-zero step
RESUME_BELOW = 2               # percent under the limit
LIMIT_EVERY = 10.0             # seconds between charge-limit checks
HOLD_STATE = '/run/oneplus13-charge-limit.hold'   # the input before holding, and the port type
POLL = 1.0
# Without a cable nothing can heat the connector: a plug is noticed within
# this (each look reads the battery manager on the ADSP; a look a second,
# unplugged, woke it for nothing, October 21).
UNPLUGGED_POLL = 5.0
RISE_WINDOW = 10.0
RISE = 3.0
RISE_FROM = 45.0
SDP_DEFAULT = 500000           # uA: the firmware's limit on an SDP port
SDP_BOOST = 1500000            # uA: what the guard tries there
SAG_VOLTS = 4500000            # uV: VBUS under this while boosted...
SAG_SECONDS = 3.0              # ...for this long: back to SDP_DEFAULT


def read(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return None


def connector():
    """PMIH0108 usb_therm (C), or None."""
    for label in glob.glob('/sys/bus/iio/devices/iio:device*/in_temp*_label'):
        if read(label) == 'pmih010x_usb_therm':
            value = read(label[:-len('_label')] + '_input')
            return int(value) / 1000 if value and value.lstrip('-').isdigit() else None
    return None


def battery():
    """Battery temperature (C) from battery management, or None."""
    value = read(f'{BAT}/temp')
    return int(value) / 10 if value and value.lstrip('-').isdigit() else None


def limits(batt):
    """(connector limit, gap to the battery) by stock's battery bands."""
    if batt is None:
        return 57.0, 12.0          # stock's gap without a battery temperature
    if batt < 50:
        return 57.0, 7.0
    return 69.0, 15.0 if batt >= 60 else 12.0


def overheated(usb, batt, history):
    """Why the input should stop, or None. history: deque of (time, C)."""
    if usb is None:
        return None
    limit, gap = limits(batt)
    reference = batt if batt is not None else 25.0
    if usb >= limit and usb - reference >= gap:
        return f'connector {usb:.1f} C, battery {batt} C (limit {limit:.0f} C, gap {gap:.0f} C)'
    if usb >= RISE_FROM and history:
        oldest = min(c for _, c in history)
        if usb - oldest >= RISE:
            return f'connector rose {usb - oldest:.1f} C in {RISE_WINDOW:.0f} s to {usb:.1f} C'
    return None


def writable():
    """Whether the limit can be written (root passes os.access on sysfs
    regardless, so look at the attribute's mode)."""
    try:
        return bool(os.stat(f'{USB}/input_current_limit').st_mode & 0o200)
    except OSError:
        return False


def stop_input():
    if not writable():
        return False
    try:
        with open(f'{USB}/input_current_limit', 'w') as f:
            f.write('0')
    except OSError:
        return False
    return True


def set_input(microamps):
    try:
        with open(f'{USB}/input_current_limit', 'w') as f:
            f.write(str(microamps))
    except OSError:
        return False
    return True


def usb_type():
    """The detected port type (the bracketed one in usb_type), or None."""
    value = read(f'{USB}/usb_type') or ''
    start, end = value.find('['), value.find(']')
    return value[start + 1:end] if 0 <= start < end else None



def session_account():
    """The desktop's account (/etc/omarchy-mobile/session, "user=NAME"), else root."""
    name = 'root'
    try:
        for line in open(SESSION):
            if line.startswith('user='):
                name = line.strip()[5:] or 'root'
                break
    except OSError:
        pass
    try:
        return pwd.getpwnam(name)
    except KeyError:
        return pwd.getpwnam('root')

class PortBoost:
    """1.5 A instead of 500 mA on a computer port that holds its voltage."""

    def __init__(self):
        self.state = None            # None, 'boosted' or 'done' (until unplugged)
        self.sag_since = None

    def unplugged(self):
        self.state = None
        self.sag_since = None

    def check(self, now, holding):
        if self.state == 'done' or holding or not writable():
            return
        if self.state is None:
            if usb_type() != 'SDP':
                return
            limit = read(f'{USB}/input_current_limit')
            if limit == str(SDP_BOOST):
                self.state = 'boosted'       # a restarted guard keeps watching
            elif limit == str(SDP_DEFAULT):
                if set_input(SDP_BOOST):
                    self.state = 'boosted'
                    print(f'computer port: input {SDP_DEFAULT // 1000} mA -> '
                          f'{SDP_BOOST // 1000} mA', flush=True)
            return
        if read(f'{USB}/input_current_limit') != str(SDP_BOOST):
            self.state = 'done'          # changed by someone else (a trip, the charge limit)
            return
        volts = read(f'{USB}/voltage_now')
        if volts and volts.isdigit() and int(volts) < SAG_VOLTS:
            self.sag_since = self.sag_since or now
            if now - self.sag_since >= SAG_SECONDS and set_input(SDP_DEFAULT):
                self.state = 'done'
                print(f'computer port: VBUS {int(volts) / 1e6:.2f} V at {SDP_BOOST // 1000} mA, '
                      f'back to {SDP_DEFAULT // 1000} mA until replugged', flush=True)
        else:
            self.sag_since = None


class ChargeLimit:
    """Hold the battery at the shell's limit with a trickle input."""

    def __init__(self):
        # The input limit before holding and the port it was on; a guard
        # that restarts mid-hold finds them in HOLD_STATE, rather than
        # taking the trickle for normal.
        held = (read(HOLD_STATE) or '').split()
        self.normal = int(held[0]) if held and held[0].isdigit() else None
        self.port = held[1] if len(held) > 1 else None
        account = session_account()
        # The shell's saved limit, in the desktop's account's state: read as
        # data (a number in bounds), never run.
        try:
            with open(os.path.join(account.pw_dir, '.local/state/omarchy-mobile/charge-limit.json')) as f:
                saved = json.load(f).get('limit')
        except (OSError, ValueError, AttributeError):
            saved = 100
        if not (isinstance(saved, int) and 50 <= saved <= 100):
            saved = 100
        try:
            os.makedirs(LIMIT_DIR, exist_ok=True)
            if not os.path.exists(LIMIT_FILE):
                with open(LIMIT_FILE, 'w') as f:
                    f.write(f'{saved}\n')
            # That account's Settings writes it (as to a charger's
            # charge_control_end_threshold).
            os.chown(LIMIT_FILE, 0, account.pw_gid)
            os.chmod(LIMIT_FILE, 0o664)
        except OSError:
            pass

    def limit(self):
        value = read(LIMIT_FILE)
        return int(value) if value and value.isdigit() and 50 <= int(value) <= 100 else 100

    def hold(self, normal):
        self.normal = normal
        self.port = usb_type()
        try:
            with open(HOLD_STATE, 'w') as f:
                f.write(f'{normal} {self.port}\n')
        except OSError:
            pass

    def release(self):
        self.normal = None
        self.port = None
        try:
            os.unlink(HOLD_STATE)
        except OSError:
            pass

    def restore(self):
        """The input to go back to: the one from before the hold, or a
        computer port's own 500 mA when the hold began on another kind
        (the boost then tries more)."""
        if usb_type() == 'SDP' and self.port != 'SDP':
            return SDP_DEFAULT
        return self.normal

    def check(self):
        if not writable():
            return
        limit = self.limit()
        capacity = read(f'{BAT}/capacity')
        if capacity is None or not capacity.isdigit():
            return
        capacity = int(capacity)
        if self.normal is None and limit < 100 and capacity >= limit:
            current = read(f'{USB}/input_current_limit')
            normal = int(current) if current and current.isdigit() else 0
            if normal > TRICKLE and set_input(TRICKLE):
                self.hold(normal)
                print(f'charge limit {limit} %: holding at {capacity} % '
                      f'(input {normal // 1000} mA -> {TRICKLE // 1000} mA)', flush=True)
        elif self.normal is not None and (limit >= 100 or capacity <= limit - RESUME_BELOW):
            restore = self.restore()
            if set_input(restore):
                print(f'charge limit {limit} %: charging again at {capacity} % '
                      f'(input {restore // 1000} mA)', flush=True)
                self.release()


def main():
    if '--once' in sys.argv:
        usb, batt = connector(), battery()
        print(f'connector {usb} C, battery {batt} C, input online {read(USB + "/online")}, '
              f'limits {limits(batt)}, writable {writable()}')
        return
    running = True

    def stop(*_):
        nonlocal running
        running = False
    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    history = collections.deque()
    tripped = False
    charge_limit = ChargeLimit()
    boost = PortBoost()
    next_limit = 0.0
    print(f'usbtemp guard: connector {connector()} C, battery {battery()} C, '
          f'input limit writable {writable()}', flush=True)
    while running:
        now = time.monotonic()
        online = read(f'{USB}/online') == '1'
        usb = connector()
        if not online:
            tripped = False          # stock's recovery: the cable was unplugged
            history.clear()
            boost.unplugged()        # (a charge-limit hold stays: the firmware keeps the trickle)
        elif not tripped:
            while history and now - history[0][0] > RISE_WINDOW:
                history.popleft()
            reason = overheated(usb, battery(), history)
            if reason:
                tripped = True
                done = stop_input()
                print(('charger input stopped: ' if done else
                       'would stop the charger input (limit not writable): ') +
                      reason + '; replug the cable to resume', flush=True)
            elif usb is not None:
                history.append((now, usb))
            if not tripped:
                boost.check(now, charge_limit.normal is not None)
            if not tripped and now >= next_limit:
                next_limit = now + LIMIT_EVERY
                charge_limit.check()
        time.sleep(POLL if online else UNPLUGGED_POLL)
    # Stopping (a restart, shutdown): leave the input as it was found.
    if charge_limit.normal is not None and set_input(charge_limit.restore()):
        charge_limit.release()


if __name__ == '__main__':
    main()
