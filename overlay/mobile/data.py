#!/usr/bin/env python3
"""Data usage for Settings → Network → Data usage.

  sample           add what the interfaces moved since the last sample
  status           sample, then JSON: this billing cycle's mobile data,
                   day by day (mobile, Wi-Fi), the last cycle, Android's
                   share, the settings
  set              JSON on stdin: {"cycleDay": 1-31, "warnGB": number|null}

The kernel's byte counters start again at each boot (and when an interface
is made again), so each sample adds the growth since the one before to
today's totals, kept day by day for 400 days in
$XDG_STATE_HOME/omarchy-mobile/data-usage.json. The shell samples every few
minutes while awake; what moves while asleep is counted at the next sample.
Mobile data is the modem's network interface (qmapmux on the OnePlus 13,
rmnet or wwan elsewhere; never its parent rmnet_ipa when a mux is there),
Wi-Fi the wlan's, Android's the Waydroid bridge's (on any network).
"""
import calendar
from datetime import date, datetime, timedelta
import json
import os
from pathlib import Path
import re
import sys

STATE = Path(os.environ.get('XDG_STATE_HOME') or Path.home() / '.local/state') / 'omarchy-mobile/data-usage.json'
NET = Path('/sys/class/net')
BOOT_ID = Path('/proc/sys/kernel/random/boot_id')
KEEP_DAYS = 400
WARN_CHOICES = (None, 1, 2, 5, 10, 15, 20, 30, 50, 100)


def kinds(names):
    """Interface name -> 'mobile' | 'wifi' | 'android', for the ones counted."""
    out = {}
    mux = any(re.match(r'qmapmux', n) for n in names)
    for name in names:
        if re.match(r'(qmapmux|rmnet_data|wwan|ccmni)', name) or (re.fullmatch(r'rmnet\d+', name)):
            out[name] = 'mobile'
        elif re.match(r'rmnet_ipa', name) and not mux:
            out[name] = 'mobile'
        elif re.match(r'(wlp|wlan)', name):
            out[name] = 'wifi'
        elif name == 'waydroid0':
            out[name] = 'android'
    return out


def read_counters(net=NET):
    counters = {}
    names = [path.name for path in net.iterdir()] if net.is_dir() else []
    for name, kind in kinds(names).items():
        try:
            rx = int((net / name / 'statistics/rx_bytes').read_text())
            tx = int((net / name / 'statistics/tx_bytes').read_text())
        except (OSError, ValueError):
            continue
        counters[name] = (kind, rx, tx)
    return counters


def load(path=STATE):
    try:
        data = json.loads(path.read_text())
    except (OSError, ValueError):
        data = {}
    if not isinstance(data, dict):
        data = {}
    data.setdefault('days', {})
    data.setdefault('counters', {})
    cycle = data.get('cycleDay')
    data['cycleDay'] = cycle if type(cycle) is int and 1 <= cycle <= 31 else 1
    data['warnGB'] = data.get('warnGB') if data.get('warnGB') in WARN_CHOICES else None
    return data


def save(data, path=STATE):
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_suffix('.tmp')
    temp.write_text(json.dumps(data, separators=(',', ':')))
    temp.replace(path)


def sample(data, counters, boot, today):
    """Adds each interface's growth since the last sample to today."""
    last = data['counters'] if data.get('boot') == boot else {}
    day = data['days'].setdefault(today.isoformat(), {})
    seen = {}
    for name, (kind, rx, tx) in counters.items():
        before = last.get(name)
        if isinstance(before, list) and len(before) == 2 and rx >= before[0] and tx >= before[1]:
            drx, dtx = rx - before[0], tx - before[1]
        else:
            # A new boot, or the interface made again: all of it is new.
            drx, dtx = rx, tx
        if drx or dtx:
            totals = day.setdefault(kind, [0, 0])
            totals[0] += drx
            totals[1] += dtx
        seen[name] = [rx, tx]
    data['boot'] = boot
    data['counters'] = seen
    oldest = (today - timedelta(days=KEEP_DAYS)).isoformat()
    data['days'] = {key: value for key, value in data['days'].items() if key >= oldest and value}
    return data


def cycle_start(today, cycle_day):
    """The day the billing cycle containing today began (a reset day past a
    month's end falls on its last day)."""
    def on(year, month):
        return date(year, month, min(cycle_day, calendar.monthrange(year, month)[1]))
    start = on(today.year, today.month)
    if start > today:
        year, month = (today.year, today.month - 1) if today.month > 1 else (today.year - 1, 12)
        start = on(year, month)
    return start


def next_start(start, cycle_day):
    year, month = (start.year, start.month + 1) if start.month < 12 else (start.year + 1, 1)
    return date(year, month, min(cycle_day, calendar.monthrange(year, month)[1]))


def total(days, first, end, kind):
    out = 0
    for key, value in days.items():
        if first.isoformat() <= key < end.isoformat():
            out += sum(value.get(kind, [0, 0]))
    return out


def status(data, today):
    start = cycle_start(today, data['cycleDay'])
    end = next_start(start, data['cycleDay'])
    previous = cycle_start(start - timedelta(days=1), data['cycleDay'])
    days = []
    day = start
    while day < end:
        value = data['days'].get(day.isoformat(), {})
        days.append({'date': day.isoformat(), 'mobile': sum(value.get('mobile', [0, 0])),
                     'wifi': sum(value.get('wifi', [0, 0])), 'future': day > today})
        day += timedelta(days=1)
    today_value = data['days'].get(today.isoformat(), {})
    return {
        'ok': True,
        'cycleDay': data['cycleDay'],
        'warnGB': data['warnGB'],
        'cycleStart': start.isoformat(),
        'cycleEnd': (end - timedelta(days=1)).isoformat(),
        'resetsIn': (end - today).days,
        'mobile': total(data['days'], start, end, 'mobile'),
        'wifi': total(data['days'], start, end, 'wifi'),
        'android': total(data['days'], start, end, 'android'),
        'today': {'mobile': sum(today_value.get('mobile', [0, 0])), 'wifi': sum(today_value.get('wifi', [0, 0]))},
        'lastCycle': total(data['days'], previous, start, 'mobile'),
        'days': days,
        'since': min(data['days']) if data['days'] else today.isoformat(),
    }


def boot_id():
    try:
        return BOOT_ID.read_text().strip()
    except OSError:
        return ''


def main(argv=None, stdin=None, path=STATE, net=NET, today=None):
    argv = sys.argv[1:] if argv is None else argv
    today = today or datetime.now().date()
    data = load(path)
    action = argv[0] if argv else 'status'
    if action == 'set':
        incoming = json.load(sys.stdin if stdin is None else stdin)
        if not isinstance(incoming, dict) or set(incoming) - {'cycleDay', 'warnGB'}:
            raise ValueError('Unknown data usage setting')
        if 'cycleDay' in incoming:
            if type(incoming['cycleDay']) is not int or not 1 <= incoming['cycleDay'] <= 31:
                raise ValueError('The reset day is a day of the month')
            data['cycleDay'] = incoming['cycleDay']
        if 'warnGB' in incoming:
            if incoming['warnGB'] not in WARN_CHOICES:
                raise ValueError('Warning level not offered')
            data['warnGB'] = incoming['warnGB']
        save(data, path)
        return status(data, today)
    if action not in ('sample', 'status'):
        raise ValueError('sample | status | set')
    sample(data, read_counters(net), boot_id(), today)
    save(data, path)
    return {'ok': True} if action == 'sample' else status(data, today)


if __name__ == '__main__':
    try:
        print(json.dumps(main()))
    except (OSError, ValueError) as error:
        print(json.dumps({'ok': False, 'error': str(error)}))
        sys.exit(1)
