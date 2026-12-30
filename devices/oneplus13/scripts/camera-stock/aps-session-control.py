#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Private command-driven HAL/APS session experiment; not the installed app.

After ready-N.json, the caller atomically writes version=1\n to capture-(N+1)
or close-session inside the job directory. Commands keep mode/lens/zoom fixed.
The caller must own cancellation of the whole helper cgroup. Diagnostic dumps
are retained, so this is not yet a bounded-storage production camera service.
"""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import time
from aps_result_check import check_processing

ROOT = Path('/run/cam-hal')
MARKER = b'version=1\n'


def require_marker(path):
    if path.is_symlink() or not path.is_file() or path.stat().st_size != len(MARKER) or path.read_bytes() != MARKER:
        raise ValueError('invalid session marker: ' + str(path))


def publish(path, data=MARKER):
    temporary = path.with_name(path.name + '.tmp')
    if path.exists() or path.is_symlink():
        raise ValueError('session destination already exists: ' + str(path))
    with temporary.open('xb') as stream:
        stream.write(data)
    temporary.rename(path)


def checked_result(args, base, shot, output):
    """ready-N.json for shot N after its checked APS result."""
    check_processing((base / 'process.log').read_text(errors='replace'),
                     shots=shot, ready=True, gpu=True, night=args.mode == 'night', aihd='marked' if args.aihd == 2 else bool(args.aihd))
    with (output / 'input-wrapper-refs.tsv').open() as f:
        refs = list(csv.DictReader(f, delimiter='\t'))
    if not refs or any(r['added'] != '0' or r['stock_refs_after'] != '0' or r['closed'] != '1' for r in refs):
        raise RuntimeError('capture inputs remain owned by APS')
    jpeg = output / 'output-1.jpg'
    if jpeg.is_symlink() or not 4 <= jpeg.stat().st_size <= 64 * 1024 * 1024:
        raise ValueError('invalid session photo')
    pixels = jpeg.read_bytes()
    if not pixels.startswith(b'\xff\xd8'):
        raise ValueError('invalid session JPEG')
    return {'shot': shot, 'output': str(jpeg), 'bytes': len(pixels),
            'sha256': hashlib.sha256(pixels).hexdigest(), 'ready_ns': time.monotonic_ns()}


def run_pipeline(args, base, alive):
    """APS_PIPELINE=1: a shot counts as captured once its RAW is handed to
    APS (captured-N.json); the next shutter may then start while up to one
    earlier shot is still processing. Results (ready-N.json) stay in order."""
    def stem(shot):
        return str(base) + ('' if shot == 1 else '.shot-' + str(shot))

    def logged(shot):
        return len(re.findall(r'^APS_TIMING\tphoto-capture-ready\t[0-9]+$',
                              (base / 'process.log').read_text(errors='replace'), re.M)) >= shot

    requested = captured = 1
    done = 0
    publish(base / 'captured-1.json', (json.dumps({'shot': 1, 'ns': time.monotonic_ns()}) + '\n').encode())
    idle = time.monotonic()
    while True:
        alive()
        progress = False
        output = Path(stem(done + 1) + '.processed')
        if done < captured and (output / 'capture-ready').exists() and logged(done + 1):
            require_marker(output / 'capture-ready')
            result = checked_result(args, base, done + 1, output)
            done += 1
            publish(base / f'ready-{done}.json', (json.dumps(result) + '\n').encode())
            progress = True
        if captured < requested:
            following = Path(stem(captured + 1) + '.raw')
            marker = 'inputs-ready' if args.shared_raw else 'live-preview-ready'
            if (following / 'complete').exists() and (following / marker).exists():
                require_marker(following / marker)
                publish(Path(str(following) + '.ready'))
                captured += 1
                publish(base / f'captured-{captured}.json',
                        (json.dumps({'shot': captured, 'ns': time.monotonic_ns()}) + '\n').encode())
                progress = True
        advance, close = base / f'capture-{requested + 1}', base / 'close-session'
        if advance.exists() and close.exists():
            raise ValueError('conflicting capture and close commands')
        if captured == requested and requested - done < 2 and advance.exists():
            require_marker(advance)
            raw = Path(stem(requested) + '.raw')
            publish(raw / 'continue-session')
            publish(raw / 'stop-preview')
            requested += 1
            progress = True
        if close.exists() and captured == requested and done == requested:
            require_marker(close)
            publish(Path(stem(requested) + '.processed') / 'session-close')
            publish(Path(stem(requested) + '.raw') / 'finish-session')
            publish(base / 'session-count', (str(requested) + '\n').encode())
            return
        if progress:
            idle = time.monotonic()
        elif time.monotonic() - idle > (60 if done < captured or captured < requested else 6 * 3600):
            raise TimeoutError('pipelined session timed out')
        else:
            time.sleep(0.01)


def run(args):
    if not re.fullmatch(r'/data/local/omarchy-aps/[A-Za-z0-9_-]+', args.job):
        raise ValueError('invalid private session job')
    base = ROOT / args.job.lstrip('/')
    shot = 1

    def alive():
        for name, pid in (('worker', args.worker), ('collector', args.collector)):
            try:
                os.kill(pid, 0)
            except ProcessLookupError:
                raise RuntimeError(f'the session {name} exited') from None
        if Path(str(base) + '.raw.abort').exists():
            raise RuntimeError('session aborted')

    def wait(predicate, seconds=30):
        deadline = time.monotonic() + seconds
        while not predicate():
            alive()
            if time.monotonic() >= deadline:
                raise TimeoutError('session handoff timed out')
            time.sleep(0.02)
        alive()

    if args.prewarm_start:
        raw, output = Path(str(base) + '.raw'), Path(str(base) + '.processed')
        wait(lambda: (output / 'processor-ready').exists() and (raw / 'startup/live-preview-ready').exists())
        require_marker(output / 'processor-ready')
        require_marker(raw / 'startup/live-preview-ready')
        publish(base / 'prewarm-ready')
        advance, close = base / 'capture-1', base / 'close-session'
        # The app's resident session waits for its first shutter while open.
        wait(lambda: advance.exists() or close.exists(), 6 * 3600 if os.environ.get('APS_PIPELINE') == '1' else 60)
        if advance.exists() and close.exists():
            raise ValueError('conflicting initial capture and close commands')
        closing = close.exists()
        require_marker(close if closing else advance)
        publish(output / ('startup-close' if closing else 'startup-capture'))
        publish(raw / ('finish-startup' if closing else 'start-capture'))
        publish(raw / 'startup/stop-preview')
        if closing:
            publish(base / 'session-count', b'0\n')
        return

    if os.environ.get('APS_PIPELINE') == '1':
        return run_pipeline(args, base, alive)

    while True:
        stem = str(base) + ('' if shot == 1 else '.shot-' + str(shot))
        raw, output = Path(stem + '.raw'), Path(stem + '.processed')
        # RAW processing may overlap preview restart. Never offer another
        # capture (or close the HAL session) before both paths are ready.
        wait(lambda: (output / 'capture-ready').exists() and (raw / 'live-preview-ready').exists())
        require_marker(output / 'capture-ready')
        require_marker(raw / 'live-preview-ready')
        # Marker rename precedes stdout's timing line; let tee finish that write.
        wait(lambda: len(re.findall(r'^APS_TIMING\tphoto-capture-ready\t[0-9]+$',
                                  (base / 'process.log').read_text(errors='replace'), re.M)) >= shot)
        check_processing((base / 'process.log').read_text(errors='replace'),
                         shots=shot, ready=True, gpu=True, night=args.mode == 'night', aihd='marked' if args.aihd == 2 else bool(args.aihd))
        with (output / 'input-wrapper-refs.tsv').open() as f:
            refs = list(csv.DictReader(f, delimiter='\t'))
        if not refs or any(r['added'] != '0' or r['stock_refs_after'] != '0' or r['closed'] != '1' for r in refs):
            raise RuntimeError('capture inputs remain owned by APS')
        jpeg = output / 'output-1.jpg'
        if jpeg.is_symlink() or not 4 <= jpeg.stat().st_size <= 64 * 1024 * 1024:
            raise ValueError('invalid session photo')
        pixels = jpeg.read_bytes()
        if not pixels.startswith(b'\xff\xd8'):
            raise ValueError('invalid session JPEG')
        result = {'shot': shot, 'output': str(jpeg), 'bytes': len(pixels),
                  'sha256': hashlib.sha256(pixels).hexdigest(), 'ready_ns': time.monotonic_ns()}
        del pixels
        publish(base / f'ready-{shot}.json', (json.dumps(result) + '\n').encode())
        advance, close = base / f'capture-{shot + 1}', base / 'close-session'
        wait(lambda: advance.exists() or close.exists(), 60)
        if advance.exists() and close.exists():
            raise ValueError('conflicting capture and close commands')
        if close.exists():
            require_marker(close)
            publish(output / 'session-close')
            publish(raw / 'finish-session')
            publish(base / 'session-count', (str(shot) + '\n').encode())
            return
        require_marker(advance)
        publish(output / 'session-next')
        publish(raw / 'continue-session')
        publish(raw / 'stop-preview')
        shot += 1
        following = Path(str(base) + '.shot-' + str(shot) + '.raw')
        marker = 'inputs-ready' if args.shared_raw else 'live-preview-ready'
        wait(lambda: (following / 'complete').exists() and (following / marker).exists())
        require_marker(following / marker)
        publish(Path(str(following) + '.ready'))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('job')
    parser.add_argument('worker', type=int)
    parser.add_argument('collector', type=int)
    parser.add_argument('--mode', choices=('common', 'night'), required=True)
    parser.add_argument('--aihd', type=int, choices=(0, 1, 2), required=True)
    parser.add_argument('--prewarm-start', action='store_true')
    parser.add_argument('--shared-raw', type=int, choices=(0, 1), default=0)
    run(parser.parse_args())
