#!/usr/bin/env python3
"""Functional soak on the OnePlus 13: the phone's everyday paths, over and
over (test only; the Pixel's devices/pixel7pro/scripts/ui-tests/function-soak.py
with the desktop account's paths, no lock and no radio steps).

  function-soak.py [ROUNDS] [STEP...]   on the phone as root

STEPS (default all): display ambient apps camera report
Each step runs once a round and checks its outcome: the screen state asked
for; each app's window showing (and how soon: the launcher's GPU pulse), its
window closing and its process ending (AppExit); the camera's live
picture and a photo; the shell answering throughout. Kernel messages at
warning level or worse during a step are logged with it. Results:
/root/op13-dev/soak/function-soak.log. The screen is left on the always-on
display.

Needs /root/op13-dev/as-desktop.sh (ui-tests/as-desktop.sh: the desktop
shell's account and environment). The desktop's account is the one
/etc/omarchy-mobile/session names (root without it); its photos from the
camera step are removed again.
"""
import glob
import json
import os
import pwd
import re
import subprocess
import sys
import time


def session_account():
    try:
        with open('/etc/omarchy-mobile/session') as f:
            found = re.search(r'^user=([a-z_][a-z0-9_-]*)$', f.read(), re.M)
        return pwd.getpwnam(found.group(1)) if found else pwd.getpwnam('root')
    except (OSError, KeyError):
        return pwd.getpwnam('root')


ACCOUNT = session_account()
HOME = ACCOUNT.pw_dir
TOOLS = '/root/op13-dev'
SHELL = f'{HOME}/.config/quickshell/omarchy-mobile/shell.qml'
CAMERA = f'{HOME}/.config/quickshell/omarchy-mobile-apps/camera/shell.qml'
RUNTIME = f'/run/user/{ACCOUNT.pw_uid}'
SCREEN = f'{RUNTIME}/omarchy-mobile/screen'
BACK = f'{RUNTIME}/omarchy-mobile/back'
LOG = f'{TOOLS}/soak/function-soak.log'
PHOTOS = f'{HOME}/Pictures/Camera'
APPS = ['calculator', 'clock', 'notes', 'contacts', 'calendar', 'remote', 'files']


class Failed(Exception):
    pass


def run(*cmd, timeout=30):
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    return r.returncode, r.stdout.strip()


def desk(*cmd, timeout=30):
    return run(f'{TOOLS}/as-desktop.sh', *cmd, timeout=timeout)


def ipc(target, fn, *args, path=SHELL):
    code, out = desk('quickshell', 'ipc', '-p', path, 'call', target, fn, *args, timeout=15)
    if code:
        raise Failed(f'{target}.{fn} did not answer')
    return out


def hypr_json(what):
    code, out = desk('hyprctl', what, '-j', timeout=10)
    if code:
        raise Failed(f'hyprctl {what} failed')
    return json.loads(out)


def display(action):
    code, _ = desk(f'{HOME}/.local/bin/omarchy-mobile-display', action, timeout=30)
    if code:
        raise Failed(f'display {action} exited {code}')


def screen():
    try:
        with open(SCREEN) as f:
            return f.read().strip()
    except OSError:
        return ''


def until(check, seconds, what):
    start = time.monotonic()
    while True:
        if check():
            return time.monotonic() - start
        if time.monotonic() - start > seconds:
            raise Failed(what)
        time.sleep(0.1)


def dpms_on():
    return all(m.get('dpmsStatus') for m in hypr_json('monitors'))


def ensure_lit():
    if screen() != 'on' or not dpms_on():
        display('on')
        until(lambda: screen() == 'on' and dpms_on(), 10, 'screen did not light')


def windows():
    return {c['address']: c for c in hypr_json('clients') if c.get('mapped', True)}


def app_processes(app):
    code, out = run('pgrep', '-f', f'^(/usr/bin/)?quickshell -n -d -p {HOME}/.config/quickshell/omarchy-mobile-apps/{app}/')
    return out.split() if out else []


def back():
    os.makedirs(os.path.dirname(BACK), exist_ok=True)
    with open(BACK, 'w') as f:
        f.write(f'{time.time_ns()}\n')


def step_display():
    ensure_lit()
    display('off')
    until(lambda: screen() == 'off' and not dpms_on(), 10, 'screen did not go dark')
    time.sleep(2)
    display('on')
    took = until(lambda: screen() == 'on' and dpms_on(), 10, 'screen did not light again')
    return f'lit in {took:.1f} s'


def step_ambient():
    ensure_lit()
    display('ambient')
    until(lambda: screen() == 'ambient', 10, 'always-on display did not show')
    time.sleep(3)
    display('on')
    took = until(lambda: screen() == 'on' and dpms_on(), 10, 'screen did not leave the always-on display')
    return f'back in {took:.1f} s'


def open_app(app, seconds=6):
    before = windows()
    if ipc('mobile', 'launchApp', app) != 'true':
        raise Failed(f'{app}: unknown app')
    new = {}

    def opened():
        new.update({a: c for a, c in windows().items() if a not in before})
        return bool(new)
    return until(opened, seconds, f'{app}: no window'), new


def close_app(app, new, gesture=False):
    """Closes the app's window (the back gesture where it closes the app, as
    the camera's does on its viewfinder; else as the app switcher does)."""
    if gesture:
        back()
    else:
        for address in new:
            desk('hyprctl', 'dispatch', f'hl.dsp.window.close({{window = "address:{address}"}})', timeout=10)
    until(lambda: not set(new) & set(windows()), 8, f'{app}: window did not close')
    # AppExit: the process ends with the window (Qt's exit can hang; the
    # helper ends it three seconds on).
    until(lambda: not app_processes(app), 8, f'{app}: process stayed')


def step_apps():
    ensure_lit()
    times = []
    for app in APPS:
        took, new = open_app(app)
        times.append(f'{app} {took:.1f}')
        time.sleep(1)
        close_app(app, new)
    return 'shown in ' + ', '.join(times)


def step_camera():
    ensure_lit()
    start = time.time()
    took, new = open_app('camera', 8)
    until(lambda: desk('quickshell', 'ipc', '-p', CAMERA, 'call', 'camera', 'state', timeout=10)[1].startswith('preview'),
          10, 'camera: no live picture')
    live = time.time() - start
    ipc('camera', 'capture', path=CAMERA)

    def photos():
        return [p for p in glob.glob(f'{PHOTOS}/IMG_*.jpg') if os.path.getmtime(p) > start]
    until(photos, 15, 'camera: no photo saved')
    close_app('camera', new, gesture=True)
    # The soak's photo is no one's: out of the owner's gallery again.
    for path in photos():
        os.unlink(path)
    return f'window {took:.1f} s, live {live:.1f} s, photo saved'


def step_report():
    meminfo = dict(line.split(':', 1) for line in open('/proc/meminfo'))
    available = int(meminfo['MemAvailable'].split()[0]) // 1024
    processes = len([p for p in os.listdir('/proc') if p.isdigit()])
    _, hyprland = run('pgrep', '-x', 'Hyprland')
    _, provider = run('pgrep', '-f', '^/system/bin/linker64 /vendor/bin/hw/vendor.qti.camera.provider-service_64')
    return f'{available} MB available, {processes} processes, Hyprland {hyprland}, camera HAL {provider or "none"}'


STEPS = {'display': step_display, 'ambient': step_ambient, 'apps': step_apps,
         'camera': step_camera, 'report': step_report}


def warnings_since(mark):
    code, out = run('dmesg', '--level=emerg,alert,crit,err,warn', timeout=10)
    lines = []
    for line in out.splitlines():
        try:
            stamp = float(line.split(']', 1)[0].strip('[ '))
        except ValueError:
            continue
        text = line.split(']', 1)[1]
        if stamp > mark and 'CAM_' not in text and 'ath12k' not in text:
            lines.append(text.strip()[:160])
    return lines


def uptime():
    return float(open('/proc/uptime').read().split()[0])


def main():
    rounds = int(sys.argv[1]) if len(sys.argv) > 1 else 10
    names = sys.argv[2:] or list(STEPS)
    os.makedirs(os.path.dirname(LOG), exist_ok=True)
    failures = 0
    with open(LOG, 'a') as log:
        def say(text):
            log.write(text + '\n')
            log.flush()
        say(f'== {time.strftime("%F %T")} {rounds} rounds: {" ".join(names)}')
        for n in range(1, rounds + 1):
            for name in names:
                mark = uptime()
                try:
                    result = 'ok ' + STEPS[name]()
                except Exception as error:  # noqa: BLE001 - every failure is logged
                    failures += 1
                    result = f'FAILED {error}'
                say(f'{time.strftime("%T")} round {n} {name}: {result}')
                for line in warnings_since(mark)[:5]:
                    say(f'    kernel: {line}')
        say(f'== done: {failures} failures')
    try:
        display('ambient')
    except Failed:
        pass
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
