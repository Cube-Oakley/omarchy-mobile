#!/usr/bin/env python3
"""Bug reports from the phone (the Bugs app): what went wrong, in the owner's
words, and the phone's state at that moment, for whoever reads them later at
a computer. Kept in ~/.local/share/omarchy-mobile/bugs: bugs.jsonl (one
report a line: id, time, text, done) and a folder per report with the logs
and state it captured as it was saved (the tails of the session's logs, what
plays and holds the phone up, the radios, the battery), so a report written
minutes after the fact still has the moment in it.

  add            the report's text on stdin; prints {ok, id}
  list           {ok, bugs: [...]}, newest first
  done ID        marks it dealt with (or undone: done ID no)
  delete ID      removes it and its capture
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

HOME = Path.home()
DATA = Path(os.environ.get('XDG_DATA_HOME') or HOME / '.local/share') / 'omarchy-mobile/bugs'
STATE = Path(os.environ.get('XDG_STATE_HOME') or HOME / '.local/state') / 'omarchy-mobile'
RUNTIME = Path(os.environ.get('XDG_RUNTIME_DIR') or f'/run/user/{os.getuid()}')
INDEX = DATA / 'bugs.jsonl'

# Log tails worth having for most reports: the sleep policy and its battery
# history, notifications, the always-on clock's looks, audio,
# the browser and the shell's own restarts.
LOGS = {
    'sleep.log': (STATE / 'sleep.log', 40),
    'battery-history.jsonl': (STATE / 'battery-history.jsonl', 40),
    'notifications.log': (STATE / 'notifications.log', 40),
    'ambient.log': (STATE / 'ambient.log', 60),
    'browser-events.log': (STATE / 'browser-events.log', 40),
    'mpris-proxy.log': (STATE / 'mpris-proxy.log', 40),
    'shell-watchdog.log': (STATE / 'shell-watchdog.log', 20),
    'wireplumber.log': (RUNTIME / 'wireplumber.log', 60),
    'keyboard.log': (STATE / 'keyboard.log', 20),
}
# The phone's state now: each command's output, a few seconds at most.
COMMANDS = {
    'uptime': ['uptime'],
    'audio-streams': ['pactl', 'list', 'short', 'sink-inputs'],
    'audio-sinks': ['pactl', 'list', 'short', 'sinks'],
    'players': ['playerctl', '-a', 'metadata', '--format', '{{playerName}} {{status}} {{title}}'],
    'bluetooth': ['bluetoothctl', 'devices', 'Connected'],
    'network': ['nmcli', '-t', '-f', 'NAME,TYPE,DEVICE', 'connection', 'show', '--active'],
    'radios': ['nmcli', 'radio'],
    'addresses': ['ip', '-br', 'addr'],
    'windows': ['hyprctl', 'clients', '-j'],
    'sleep-inhibitors': ['ls', '-la', str(RUNTIME / 'omarchy-mobile-sleep-inhibit')],
    'processes': ['ps', '-eo', 'pid,etime,time,pcpu,rss,args', '--sort=-pcpu'],
}


def read_tail(path, lines):
    try:
        with open(path, 'rb') as f:
            f.seek(0, os.SEEK_END)
            size = f.tell()
            f.seek(max(0, size - 200_000))
            return b'\n'.join(f.read().split(b'\n')[-lines - 1:]).decode(errors='replace')
    except OSError:
        return None


def capture(folder):
    """The logs' tails and the phone's state into FOLDER."""
    folder.mkdir(parents=True, exist_ok=True)
    for name, (path, lines) in LOGS.items():
        text = read_tail(path, lines)
        if text:
            (folder / name).write_text(text)
    env = dict(os.environ, LC_ALL='C')
    for name, argv in COMMANDS.items():
        if not shutil.which(argv[0]):
            continue
        try:
            result = subprocess.run(argv, capture_output=True, text=True, timeout=4, env=env)
            out = (result.stdout or '') + (result.stderr or '')
        except (OSError, subprocess.SubprocessError) as error:
            out = f'{argv[0]}: {error}'
        (folder / f'{name}.txt').write_text(out[:200_000])
    battery = {}
    for supply in Path('/sys/class/power_supply').glob('*'):
        for key in ('capacity', 'status', 'online', 'current_now', 'charge_counter'):
            try:
                battery[f'{supply.name}/{key}'] = (supply / key).read_text().strip()
            except OSError:
                pass
    tunnel = read_tail(Path('/run/omarchy-mobile-vpn/state'), 5)
    (folder / 'state.json').write_text(json.dumps({
        'time': time.time(), 'boottime': time.clock_gettime(time.CLOCK_BOOTTIME),
        'battery': battery, 'tunnel': tunnel,
        'screen': read_tail(RUNTIME / 'omarchy-mobile/screen', 3),
    }, indent=1))


def load():
    bugs = []
    try:
        for line in INDEX.read_text().splitlines():
            try:
                bugs.append(json.loads(line))
            except ValueError:
                pass
    except OSError:
        pass
    return bugs


def store(bugs):
    DATA.mkdir(parents=True, exist_ok=True)
    temp = INDEX.with_suffix('.new')
    temp.write_text(''.join(json.dumps(b) + '\n' for b in bugs))
    temp.replace(INDEX)


def main(argv):
    if argv == ['add']:
        text = sys.stdin.read().strip()
        if not text:
            return {'ok': False, 'error': 'Write what went wrong first'}
        ident = time.strftime('%Y%m%d-%H%M%S')
        bugs = load()
        bugs.append({'id': ident, 'time': time.time(), 'text': text, 'done': False})
        store(bugs)
        try:
            capture(DATA / ident)
        except OSError as error:
            return {'ok': True, 'id': ident, 'warning': f'saved, but the capture failed: {error}'}
        return {'ok': True, 'id': ident}
    if argv == ['list']:
        return {'ok': True, 'bugs': sorted(load(), key=lambda b: b.get('time', 0), reverse=True)}
    if len(argv) in (2, 3) and argv[0] == 'done':
        bugs = load()
        for bug in bugs:
            if bug.get('id') == argv[1]:
                bug['done'] = not (len(argv) == 3 and argv[2] == 'no')
        store(bugs)
        return {'ok': True}
    if len(argv) == 2 and argv[0] == 'delete':
        store([b for b in load() if b.get('id') != argv[1]])
        if argv[1] and '/' not in argv[1] and (DATA / argv[1]).is_dir():
            shutil.rmtree(DATA / argv[1], ignore_errors=True)
        return {'ok': True}
    return {'ok': False, 'error': __doc__.strip().split('\n\n')[-1]}


if __name__ == '__main__':
    print(json.dumps(main(sys.argv[1:])))
