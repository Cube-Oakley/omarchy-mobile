#!/usr/bin/env python3
"""OnePlus 13 native hostless DSP voice adapter. Never creates/answers a call.

start/stop/mute on|off/speaker on|off are the shared phone.py adapter API.
loopback starts the local vocoder test instead of the modem voice VSID.
Uses a private worker so all temporary mixer/server changes unwind together.
"""
import fcntl
import json
import os
from pathlib import Path
import selectors
import signal
import socket
import subprocess
import sys
import time

RUN = Path('/run/oneplus13-voice')
SOCKET = RUN / 'control.sock'
PARAMS = Path('/sys/module/snd_q6apm/parameters')
HOLDER = Path('/usr/local/lib/omarchy-mobile/oneplus13/voice-hold')
ECNS_MARKER = Path('/opt/oneplus13-audio/voice-ecns-enabled')
# Stock-shaped bundles own their hardware endpoints (I2S RX and codec DMA TX3
# inside the voice graphs, as stock); the native back ends must not open
# graphs of their own on those interfaces then. One marker for the handset
# bundles, one for the speaker bundles (else the native-back-end kind).
STOCK_SHAPE_MARKER = Path('/opt/oneplus13-audio/voice-stock-shape')
SPEAKER_STOCK_SHAPE_MARKER = Path('/opt/oneplus13-audio/voice-stock-shape-speaker')
DAIS = Path('/sys/module/q6apm_lpass_dais/parameters')
GRAPHLESS = {'skip_graph_dai': 18, 'skip_graph_dai2': 120}  # SECONDARY_MI2S_RX, TX_CODEC_DMA_TX_3
# The desktop's audio servers: its account's (oneplus13-root passes the
# session's runtime folder and home; root's own session without them).
RUNTIME = Path(os.environ.get('XDG_RUNTIME_DIR') or '/run/user/0')
ENV = dict(os.environ, HOME=os.environ.get('OMARCHY_MOBILE_SESSION_HOME') or '/root',
           XDG_RUNTIME_DIR=str(RUNTIME), DBUS_SESSION_BUS_ADDRESS=f'unix:path={RUNTIME}/bus')


def as_session(argv):
    """argv run as the account that owns the session's runtime folder."""
    owner = RUNTIME.stat()
    if owner.st_uid == 0:
        return argv
    return ['setpriv', f'--reuid={owner.st_uid}', f'--regid={owner.st_gid}', '--init-groups'] + argv
ROUTE = {
    'SECONDARY_MI2S_RX Audio Mixer MultiMedia1': '0',
    'SECONDARY_MI2S_RX Audio Mixer MultiMedia2': '0',
    'MultiMedia3 Mixer TX_CODEC_DMA_TX_3': '0',
    'MultiMedia4 Mixer TX_CODEC_DMA_TX_3': '0',
    'SECONDARY_MI2S_RX Audio Mixer MultiMedia5': '1',
    'MultiMedia6 Mixer TX_CODEC_DMA_TX_3': '1',
    'Top Profile Set': 'Receiver', 'Top PCM Playback Volume': '959',
    'Bottom PCM Playback Volume': '0', 'ADC1 MUX': 'CH1_AMIC1',
    'ADC1_MIXER Switch': '1', 'ADC1 Switch': '1', 'ADC1 Volume': '10',
    'TX0 MODE': 'ADC_NORMAL', 'TX DEC0 MUX': 'SWR_MIC',
    'TX SMIC MUX0': 'SWR_MIC0', 'TX_AIF1_CAP Mixer DEC0': '1',
    'TX_AIF1_CAP Mixer DEC1': '0', 'TX_DEC0 Volume': '100',
}
ECNS_ROUTE = {
    'ADC1 Volume': '6', 'TX_DEC0 Volume': '84',
    'ADC2 MUX': 'CH2_AMIC5', 'ADC2_MIXER Switch': '1', 'ADC2 Switch': '1',
    'ADC2 Volume': '6', 'TX1 MODE': 'ADC_NORMAL', 'TX DEC1 MUX': 'SWR_MIC',
    'TX SMIC MUX1': 'SWR_MIC1', 'TX_AIF1_CAP Mixer DEC1': '1', 'TX_DEC1 Volume': '84',
}

def command(*args):
    return subprocess.run(args, text=True, capture_output=True, timeout=8, check=True).stdout

def mixer(name, value=None):
    if value is not None:
        command('amixer', '-c', '0', '-q', 'cset', 'name=' + name, str(value))
        return
    for line in command('amixer', '-c', '0', 'cget', 'name=' + name).splitlines():
        if line.strip().startswith(': values='):
            return line.split('=', 1)[1].strip()
    raise RuntimeError('No mixer value for ' + name)

def parameter(name, value):
    (PARAMS / name).write_text(str(value))

def audio_servers():
    """Only this native root session's known audio-server processes."""
    result = []
    for proc in Path('/proc').iterdir():
        if not proc.name.isdecimal(): continue
        try:
            if proc.stat().st_uid != 0: continue
            args = proc.joinpath('cmdline').read_bytes().split(b'\0')
            exe = proc.joinpath('exe').resolve().name
            if exe not in ('pipewire', 'wireplumber', 'pipewire-pulse'): continue
            invoked = Path(os.fsdecode(args[0])).name
            kind = invoked if invoked in ('pipewire', 'wireplumber', 'pipewire-pulse') else exe
            filtered = kind == 'pipewire' and b'filter-chain.conf' in args
            result.append((int(proc.name), 'filter-chain' if filtered else kind))
        except (OSError, RuntimeError): pass
    return result

def restore_servers(kinds):
    if 'pipewire' in kinds:
        kinds |= {'wireplumber', 'pipewire-pulse'}
    for kind in ('pipewire', 'wireplumber', 'pipewire-pulse', 'filter-chain'):
        if kind not in kinds: continue
        argv = ['pipewire', '-c', 'filter-chain.conf'] if kind == 'filter-chain' else [kind]
        # Logged in root's /run: the session's own folder is its account's.
        with open('/run/oneplus13-call-audio-' + kind + '.log', 'ab') as log:
            subprocess.Popen(as_session(argv), stdin=subprocess.DEVNULL, stdout=log, stderr=log,
                             env=ENV, start_new_session=True)
        time.sleep(.5)

def request(action, value=None):
    with socket.socket(socket.AF_UNIX) as sock:
        # A speaker change closes/reopens the calibrated DSP graphs.
        sock.settimeout(18)
        sock.connect(str(SOCKET))
        sock.sendall(json.dumps({'action': action, 'value': value}).encode() + b'\n')
        data = bytearray()
        while b'\n' not in data and len(data) < 4096:
            block = sock.recv(4096 - len(data))
            if not block: break
            data.extend(block)
        result = json.loads(data)
        if not result.get('ok'): raise RuntimeError(result.get('error', 'Voice request failed'))
        return result

def stop_holder(child):
    if child and child.poll() is None:
        child.terminate()
        try: child.wait(timeout=20)
        except subprocess.TimeoutExpired: child.kill(); child.wait()
    if child and child.stdout: child.stdout.close()

def stop_and_wait():
    """A stop is complete only after routes and audio servers are restored."""
    deadline = time.monotonic() + 18
    try: request('stop')
    except (FileNotFoundError, ConnectionRefusedError): pass
    try: lock = open(RUN / 'worker.lock', 'a')
    except FileNotFoundError: return {'ok': True, 'ready': False}
    with lock:
        while True:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except BlockingIOError:
                if time.monotonic() >= deadline:
                    raise TimeoutError('Voice shutdown has not finished restoring audio')
                time.sleep(.05)
    return {'ok': True, 'ready': False}

def start_holder(stereo):
    argv = [str(HOLDER)] + (['--stereo'] if stereo else []) + ['--hold']
    child = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, bufsize=0)
    try:
        with selectors.DefaultSelector() as selector:
            selector.register(child.stdout, selectors.EVENT_READ)
            deadline = time.monotonic() + 12
            pending = bytearray()
            while time.monotonic() < deadline:
                if not selector.select(.2):
                    if child.poll() is not None: break
                    continue
                block = os.read(child.stdout.fileno(), 4096)
                if not block: break
                pending.extend(block)
                while b'\n' in pending:
                    raw, _, rest = pending.partition(b'\n'); pending = bytearray(rest)
                    line = raw.decode(errors='replace')
                    print(line, flush=True)
                    if 'Voice RX/TX and hardware back ends started' in line:
                        return child
        raise RuntimeError('DSP voice did not become ready')
    except BaseException:
        stop_holder(child)
        raise

def device_route(speaker, ecns, loopback):
    # Runs before every graph open: graph-less back ends for stock-shaped
    # graphs, native ones for the old kind (ECNS speaker graphs are reopened).
    if STOCK_SHAPE_MARKER.is_file():
        stock = not (ecns and speaker) or SPEAKER_STOCK_SHAPE_MARKER.is_file()
        for name, dai in GRAPHLESS.items():
            (DAIS / name).write_text(str(dai if stock else -1))
    if ecns:
        parameter('voice_speaker', int(speaker))
        # Stock speakerphone uses AMIC5 first, then AMIC1.
        mixer('TX SMIC MUX0', 'SWR_MIC1' if speaker else 'SWR_MIC0')
        mixer('TX SMIC MUX1', 'SWR_MIC0' if speaker else 'SWR_MIC1')
    mixer('Top Profile Set', 'Music' if speaker else 'Receiver')
    mixer('Top PCM Playback Volume', 800 if loopback else 959)
    mixer('Bottom PCM Playback Volume', (800 if loopback else 959) if speaker else 0)

def worker(loopback):
    RUN.mkdir(mode=0o700, exist_ok=True)
    lock = open(RUN / 'worker.lock', 'a')
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    snapshot, params, dais, killed = {}, {}, {}, set()
    child = None
    server = socket.socket(socket.AF_UNIX)
    def terminate(_signum, _frame): raise SystemExit(0)
    signal.signal(signal.SIGTERM, terminate)
    signal.signal(signal.SIGINT, terminate)
    state = {'ok': True, 'ready': False, 'mode': 'loopback' if loopback else 'call',
             'mute': False, 'speaker': False, 'volume': 4}
    ecns = ECNS_MARKER.is_file()
    route = ROUTE | (ECNS_ROUTE if ecns else {})
    try:
        SOCKET.unlink(missing_ok=True)
        server.bind(str(SOCKET)); os.chmod(SOCKET, 0o600); server.listen(4)
        snapshot = {name: mixer(name) for name in route}
        names = ['voice_vsid', 'voice_mute', 'voice_volume'] + (['voice_speaker'] if ecns else [])
        params = {name: (PARAMS / name).read_text() for name in names}
        dais = {name: (DAIS / name).read_text() for name in GRAPHLESS}
        for pid, kind in audio_servers():
            try: os.kill(pid, signal.SIGTERM); killed.add(kind)
            except ProcessLookupError: pass
        deadline = time.monotonic() + 3
        while audio_servers() and time.monotonic() < deadline: time.sleep(.05)
        if audio_servers(): raise RuntimeError('Audio servers did not release the card')
        parameter('voice_vsid', '0x12006000' if loopback else '0x11c05000')
        parameter('voice_mute', '0'); parameter('voice_volume', '4')
        for name, value in route.items(): mixer(name, value)
        device_route(False, ecns, loopback)
        child = start_holder(ecns)
        state['ready'] = True
        server.settimeout(.3)
        while child.poll() is None:
            try: connection, _ = server.accept()
            except socket.timeout: continue
            stopping = False
            with connection:
                connection.settimeout(2)
                try:
                    data = bytearray()
                    while b'\n' not in data and len(data) < 1024:
                        block = connection.recv(1024 - len(data))
                        if not block: break
                        data.extend(block)
                    req = json.loads(data)
                    action, value = req.get('action'), req.get('value')
                    if action == 'stop': stopping = True
                    elif action == 'mute' and value in ('on', 'off'):
                        parameter('voice_mute', int(value == 'on')); state['mute'] = value == 'on'
                    elif action == 'speaker' and value in ('on', 'off'):
                        enabled = value == 'on'
                        if ecns and enabled != state['speaker']:
                            stop_holder(child); child = None; state['ready'] = False
                            try:
                                device_route(enabled, True, loopback)
                                child = start_holder(True)
                            except Exception as change_error:
                                # Keep the previous route usable if the new graph fails.
                                try:
                                    device_route(state['speaker'], True, loopback)
                                    child = start_holder(True); state['ready'] = True
                                except Exception as rollback_error:
                                    stopping = True
                                    raise RuntimeError('Voice route change and recovery failed: ' +
                                                       str(rollback_error)) from change_error
                                raise
                            state['ready'] = True
                        elif not ecns:
                            device_route(enabled, False, loopback)
                        state['speaker'] = enabled
                    elif action == 'volume' and type(value) is int and 0 <= value <= 9:
                        parameter('voice_volume', value); state['volume'] = value
                    elif action != 'status': raise ValueError('Invalid voice command')
                    reply = dict(state)
                except Exception as error: reply = {'ok': False, 'error': str(error)}
                try: connection.sendall(json.dumps(reply).encode() + b'\n')
                except OSError: pass  # The caller may time out during graph recovery.
            if stopping: break
        else: raise RuntimeError('DSP voice holder exited unexpectedly')
    finally:
        # No new control request may race teardown; keep the lock until done.
        server.close(); SOCKET.unlink(missing_ok=True)
        stop_holder(child)
        for name, value in reversed(list(snapshot.items())):
            try: mixer(name, value)
            except Exception as error: print('restore mixer:', name, error, flush=True)
        for name, value in params.items():
            try: parameter(name, value)
            except OSError as error: print('restore parameter:', name, error, flush=True)
        for name, value in dais.items():
            try: (DAIS / name).write_text(value)
            except OSError as error: print('restore back end:', name, error, flush=True)
        restore_servers(killed)
        lock.close()

def main():
    args = sys.argv[1:]
    if args and args[0] == '_worker': return worker(args[1:] == ['loopback'])
    if not args or args[0] not in ('start', 'loopback', 'stop', 'status', 'mute', 'speaker', 'volume'):
        raise ValueError('Usage: call-audio start|stop|status|loopback|mute on/off|speaker on/off|volume 0..9')
    action = args[0]
    if action in ('start', 'loopback'):
        if len(args) != 1: raise ValueError('Unexpected arguments')
        try:
            state = request('status')
            if state['mode'] != ('loopback' if action == 'loopback' else 'call'):
                raise RuntimeError('A different voice mode is already running')
            print(json.dumps(state)); return
        except (OSError, json.JSONDecodeError): pass
        RUN.mkdir(mode=0o700, exist_ok=True)
        with open(RUN / 'worker.log', 'ab') as log:
            proc = subprocess.Popen([sys.executable, str(Path(__file__).resolve()), '_worker',
                                     'loopback' if action == 'loopback' else 'call'],
                                    stdin=subprocess.DEVNULL, stdout=log, stderr=log, start_new_session=True)
        deadline = time.monotonic() + 16
        while time.monotonic() < deadline and proc.poll() is None:
            try:
                state = request('status')
                if state['ready']: print(json.dumps(state)); return
            except (OSError, json.JSONDecodeError): pass
            time.sleep(.1)
        if proc.poll() is None: proc.terminate()
        raise RuntimeError('Voice startup failed; see /run/oneplus13-voice/worker.log')
    if action in ('mute', 'speaker'):
        if len(args) != 2 or args[1] not in ('on', 'off'): raise ValueError('Expected on or off')
        value = args[1]
    elif action == 'volume':
        if len(args) != 2 or not args[1].isdigit() or not 0 <= int(args[1]) <= 9:
            raise ValueError('Expected volume 0..9')
        value = int(args[1])
    else:
        if len(args) != 1: raise ValueError('Unexpected arguments')
        value = None
    if action == 'stop':
        print(json.dumps(stop_and_wait())); return
    try: print(json.dumps(request(action, value)))
    except (FileNotFoundError, ConnectionRefusedError):
        if action == 'status': print(json.dumps({'ok': True, 'ready': False})); return
        raise RuntimeError('No call audio is running')

if __name__ == '__main__':
    try: main()
    except Exception as error:
        print(str(error), file=sys.stderr); sys.exit(1)
