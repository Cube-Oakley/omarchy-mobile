#!/usr/bin/env python3
"""The browser's MPRIS player, checked from outside over D-Bus (README: Media).

  test-media.py run BROWSER     BROWSER (a build of main.cpp) offscreen on a
                                private session bus, with its own XDG
                                directories, opening media-test.html as a web
                                app (with Media Session, then ?plain, then
                                ?webaudio as the test dashboard, then cross-site artwork);
                                every check, then stops it
  test-media.py check [NAME]    the checks against a player already on the
                                session bus (the phone, media-test.html open
                                and playing); NAME defaults to the first
                                omarchy_browser player

The checks: the metadata (title, artist, album, length, artwork file), the
state, the position running and jumping on SetPosition and Seek (with the
Seeked signal), PlayPause, Play, Next and Previous acting on the page, and
the player leaving the bus when the page goes.
"""
import functools
import http.server
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

HERE = Path(__file__).resolve().parent
PATH = '/org/mpris/MediaPlayer2'
ROOT = 'org.mpris.MediaPlayer2'
PLAYER = 'org.mpris.MediaPlayer2.Player'
PREFIX = 'org.mpris.MediaPlayer2.omarchy_browser.'
BUS = ['--user']
failures = []


def busctl(*args, check=True):
    out = subprocess.run(['busctl', *BUS, '--json=short', *args], capture_output=True, text=True, timeout=10)
    if out.returncode and check:
        raise RuntimeError(f'busctl {" ".join(args)}: {out.stderr.strip()}')
    return json.loads(out.stdout) if out.stdout.strip() else None


def unwrap(value):
    if isinstance(value, dict) and set(value) == {'type', 'data'}:
        value = value['data']
    if isinstance(value, dict):
        return {key: unwrap(item) for key, item in value.items()}
    if isinstance(value, list):
        return [unwrap(item) for item in value]
    return value


def prop(name, key, interface=PLAYER):
    return unwrap(busctl('get-property', name, PATH, interface, key))


def call(name, method, *args):
    busctl('call', name, PATH, PLAYER, method, *args)


def players():
    out = subprocess.run(['busctl', *BUS, 'list', '--no-legend', '--acquired'], capture_output=True, text=True, timeout=10)
    return [line.split()[0] for line in out.stdout.splitlines() if line.startswith(PREFIX)]


def wait(what, test, timeout=10.0):
    end = time.monotonic() + timeout
    last = None
    while time.monotonic() < end:
        try:
            last = test()
            if last:
                return last
        except Exception as error:  # noqa: BLE001 (the player may be coming up)
            last = error
        time.sleep(0.2)
    failures.append(what)
    print(f'FAIL {what} (last: {last!r})')
    return None


def ok(what, condition, detail=''):
    print(('ok   ' if condition else 'FAIL ') + what + (f' ({detail})' if detail else ''))
    if not condition:
        failures.append(what)


def jpeg_size(data):
    """A JPEG's width and height, from its frame header."""
    if data[:2] != b'\xff\xd8':
        return None
    at = 2
    while at + 9 < len(data):
        if data[at] != 0xff:
            return None
        marker, length = data[at + 1], int.from_bytes(data[at + 2:at + 4], 'big')
        if marker in (0xc0, 0xc1, 0xc2):
            return int.from_bytes(data[at + 7:at + 9], 'big'), int.from_bytes(data[at + 5:at + 7], 'big')
        at += 2 + length
    return None


def seconds(name):
    return prop(name, 'Position') / 1e6


def check(name, plain=False, art_kind=None):
    """The checks against player NAME, playing media-test.html's first track."""
    metadata = wait('first track', lambda: (m := prop(name, 'Metadata')).get('xesam:title', '').startswith('First Light') and m)
    if not metadata:
        return
    ok('Identity', bool(prop(name, 'Identity', ROOT)), prop(name, 'Identity', ROOT))
    ok('DesktopEntry', prop(name, 'DesktopEntry', ROOT).startswith('omarchy-mobile-'), prop(name, 'DesktopEntry', ROOT))
    ok('length', abs(metadata.get('mpris:length', 0) - 95e6) < 1e6, metadata.get('mpris:length'))
    ok('trackid', metadata.get('mpris:trackid', '').startswith('/org/omarchy/browser/track/'))
    if plain:
        ok('title from the page', metadata['xesam:title'] == 'First Light - Media test', metadata['xesam:title'])
        ok('no next without a handler', prop(name, 'CanGoNext') is False)
    else:
        ok('artist', metadata.get('xesam:artist') == ['Omarchy Test'], metadata.get('xesam:artist'))
        ok('album', metadata.get('xesam:album') == 'MPRIS Checks', metadata.get('xesam:album'))
        art = wait('artwork', lambda: prop(name, 'Metadata').get('mpris:artUrl'))
        if art:
            # AVRCP's cover-art thumbnail: a 200x200 JPEG file (on the phone
            # the check runs where the file is).
            path = Path(art.removeprefix('file://'))
            size = jpeg_size(path.read_bytes()) if path.exists() else None
            ok('artwork a 200x200 JPEG' + (' (downloaded)' if art_kind else ''), size == (200, 200), f'{art} {size}')
        ok('can go next', prop(name, 'CanGoNext') is True)
    ok('can seek', prop(name, 'CanSeek') is True)
    wait('playing', lambda: prop(name, 'PlaybackStatus') == 'Playing')
    first = seconds(name)
    time.sleep(2)
    later = seconds(name)
    ok('position runs', 1.5 < later - first < 2.6, f'{first:.2f} -> {later:.2f}')

    track = prop(name, 'Metadata')['mpris:trackid']
    monitor = subprocess.Popen(['busctl', *BUS, 'monitor', '--json=short', f"--match=type='signal',member='Seeked'"],
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    time.sleep(0.5)
    call(name, 'SetPosition', 'ox', track, '30000000')
    wait('SetPosition to 30 s', lambda: 29.5 < seconds(name) < 32)
    call(name, 'Seek', 'x', '10000000')
    wait('Seek 10 s on', lambda: 39.5 < seconds(name) < 42)
    time.sleep(0.5)
    monitor.terminate()
    signals = monitor.communicate(timeout=5)[0]
    ok('Seeked signals', signals.count('"Seeked"') >= 2, f'{signals.count(chr(34) + "Seeked" + chr(34))} seen')

    call(name, 'PlayPause')
    wait('PlayPause pauses', lambda: prop(name, 'PlaybackStatus') == 'Paused')
    paused = seconds(name)
    time.sleep(1.2)
    ok('position holds while paused', abs(seconds(name) - paused) < 0.3)
    call(name, 'Play')
    wait('Play plays', lambda: prop(name, 'PlaybackStatus') == 'Playing')
    if not plain:
        call(name, 'Next')
        wait('Next', lambda: prop(name, 'Metadata').get('xesam:title') == 'Second Wind')
        wait('Next starts at 0', lambda: seconds(name) < 3)
        call(name, 'Previous')
        wait('Previous', lambda: prop(name, 'Metadata').get('xesam:title') == 'First Light')
    else:
        call(name, 'Previous')
        wait('Previous restarts', lambda: seconds(name) < 3)


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass


def serve(directory):
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Quiet, directory=str(directory)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server.server_address[1]


def run(browser):
    global BUS
    # Short names: sockets go in the runtime directory (108 bytes at most).
    work = Path(tempfile.mkdtemp(prefix='bm-'))
    env = {key: value for key, value in os.environ.items()
           if not key.startswith(('XDG_', 'QT_', 'DBUS_', 'WAYLAND_', 'GTK_')) and key != 'DISPLAY'}
    for name, folder in (('HOME', 'home'), ('XDG_CONFIG_HOME', 'config'), ('XDG_DATA_HOME', 'data'),
                         ('XDG_STATE_HOME', 'state'), ('XDG_CACHE_HOME', 'cache'), ('XDG_RUNTIME_DIR', 'run')):
        (work / folder).mkdir(mode=0o700)
        env[name] = str(work / folder)
    data = work / 'data' / 'omarchy-mobile' / 'browser'
    data.mkdir(parents=True)
    shutil.copy(HERE / 'Browser.qml', data)
    # A bus of its own, which starts no services.
    (work / 'bus.conf').write_text(
        '<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"'
        ' "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">'
        f'<busconfig><type>session</type><listen>unix:dir={work}</listen>'
        '<policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/>'
        '<allow own="*"/></policy></busconfig>')
    bus = subprocess.Popen(['dbus-daemon', f'--config-file={work / "bus.conf"}', '--nofork', '--print-address=1'],
                           stdout=subprocess.PIPE, text=True, env=env)
    address = bus.stdout.readline().strip()
    BUS = [f'--address={address}']
    env.update(DBUS_SESSION_BUS_ADDRESS=address, QT_QPA_PLATFORM='offscreen', OMARCHY_BROWSER_DIRECT='0',
               QTWEBENGINE_CHROMIUM_FLAGS='--autoplay-policy=no-user-gesture-required --disable-audio-output --disable-gpu')
    port = serve(HERE)
    art_dir = work / 'art'
    art_dir.mkdir()
    shutil.copy(HERE.parent / 'webapps' / 'grok.png', art_dir / 'cover.png')
    art_port = serve(art_dir)
    try:
        for query, plain, art_kind in (('?autoplay', False, None), ('?autoplay&plain', True, None),
                                       ('?autoplay&webaudio', False, None),
                                       (f'?autoplay&art=http://127.0.0.1:{art_port}/cover.png', False, 'png')):
            print(f'-- media-test.html{query}')
            log = open(work / 'browser.log', 'a')
            page = f'http://127.0.0.1:{port}/media-test.html{query}'
            process = subprocess.Popen([browser, '--app', page], env=env, stdout=log, stderr=log)
            name = wait('player on the bus', lambda: [n for n in players() if n.endswith(f'instance{process.pid}')])
            others = subprocess.run(['busctl', *BUS, 'list', '--no-legend', '--acquired'], capture_output=True, text=True).stdout
            ok("no player of Chromium's own", 'org.mpris.MediaPlayer2.chromium.' not in others)
            if name:
                check(name[0], plain, art_kind)
                # The page goes (a second start hands the web app another
                # address): the player leaves the bus.
                with socket.socket(socket.AF_UNIX) as other:
                    other.connect(str(work / 'run' / 'omarchy-mobile-webapp-127-0-0-1.sock'))
                    other.sendall(f'http://127.0.0.1:{port}/README.md\n'.encode())
                wait('player leaves with the page', lambda: name[0] not in players())
            process.terminate()
            process.wait(timeout=10)
    finally:
        bus.terminate()
        if not failures:
            shutil.rmtree(work, ignore_errors=True)
        else:
            print(f'(kept {work})')


def main(args):
    if len(args) == 2 and args[0] == 'run':
        run(str(Path(args[1]).resolve()))
    elif args[:1] == ['check'] and len(args) <= 2:
        name = args[1] if len(args) == 2 else (players() or [None])[0]
        if not name:
            print('no omarchy_browser player on the bus')
            return 1
        check(name)
    else:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    print('all passed' if not failures else f'{len(failures)} failed: {", ".join(failures)}')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
