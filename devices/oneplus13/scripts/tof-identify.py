#!/usr/bin/env python3
"""Bounded ToF identity, RAM firmware and optional ranging probe.

Requires the diagnostic ToF power module and i2c-dev. The kernel also enforces
a 30-second power deadline; this probe releases power even on I2C failure.
Ranging requires --range-seconds and uses stock timing settings. No factory
calibration or nonvolatile-write command is implemented.
"""
import argparse
import ctypes
import fcntl
import hashlib
import json
import os
import time
from pathlib import Path

I2C_RDWR = 0x0707
POWER = Path('/sys/devices/platform/tof-power/enabled')
FIRMWARE_SHA256 = 'b3763648d037f975186338df36f94894787c6632390f3fed25f6892c5f5fee58'


class Message(ctypes.Structure):
    _fields_ = [('addr', ctypes.c_uint16), ('flags', ctypes.c_uint16),
                ('length', ctypes.c_uint16), ('buffer', ctypes.c_void_p)]


class Transfer(ctypes.Structure):
    _fields_ = [('messages', ctypes.POINTER(Message)), ('count', ctypes.c_uint32)]


def read_register(fd, address, register, length):
    wb = ctypes.create_string_buffer(bytes([register]), 1)
    rb = ctypes.create_string_buffer(length)
    messages = (Message * 2)(
        Message(address, 0, 1, ctypes.cast(wb, ctypes.c_void_p)),
        Message(address, 1, length, ctypes.cast(rb, ctypes.c_void_p)))
    fcntl.ioctl(fd, I2C_RDWR, Transfer(messages, 2))
    return rb.raw


def write_register(fd, address, register, data):
    payload = bytes([register]) + bytes(data)
    wb = ctypes.create_string_buffer(payload, len(payload))
    messages = (Message * 1)(Message(address, 0, len(payload), ctypes.cast(wb, ctypes.c_void_p)))
    fcntl.ioctl(fd, I2C_RDWR, Transfer(messages, 1))


def firmware_records(blob):
    """Validate the complete Intel HEX image before any device writes."""
    base, end, eof, records = None, 0x20000000, False, []
    for line in blob.decode('ascii').splitlines():
        if not line.startswith(':') or eof:
            raise ValueError('Malformed HEX record or data after EOF')
        rec = bytes.fromhex(line[1:])
        if len(rec) < 5 or len(rec) != rec[0] + 5 or sum(rec) & 255:
            raise ValueError('Invalid HEX length or checksum')
        address, kind, data = int.from_bytes(rec[1:3], 'big'), rec[3], rec[4:-1]
        if kind == 0:
            if base != 0x20000000 or not data or len(data) > 128:
                raise ValueError('Invalid RAM firmware data record')
            absolute = base + address
            if absolute < end or absolute + len(data) > 0x20010000:
                raise ValueError('Overlapping or out-of-range RAM record')
            records.append((address, data))
            end = absolute + len(data)
        elif kind == 4 and address == 0 and len(data) == 2:
            base = int.from_bytes(data, 'big') << 16
            if base != 0x20000000:
                raise ValueError('Firmware outside sensor RAM')
        elif kind == 5 and address == 0 and len(data) == 4:
            if not 0x20000000 <= int.from_bytes(data, 'big') < 0x20010000:
                raise ValueError('Invalid firmware entry point')
        elif kind == 1 and address == 0 and not data:
            eof = True
        else:
            raise ValueError('Unsupported HEX record')
    if not eof or not records:
        raise ValueError('Incomplete firmware image')
    return records


def boot_command(fd, command, data=b'', response=True):
    if command not in (0x11, 0x14, 0x41, 0x43) or len(data) > 128:
        raise ValueError('Unsupported RAM-loader command')
    packet = bytes([command, len(data)]) + data
    packet += bytes([(~sum(packet)) & 255])
    write_register(fd, 0x41, 8, packet)
    if not response:
        return
    end = time.monotonic() + .2
    while time.monotonic() < end:
        status, size = read_register(fd, 0x41, 8, 2)
        if status >= 0x10:
            time.sleep(.001)
            continue
        if status or size > 128:
            raise OSError(f'RAM-loader command {command:#x} failed: {status:#x}')
        reply = read_register(fd, 0x41, 8, size + 3)
        if reply[:2] != bytes([status, size]) or sum(reply) & 255 != 255:
            raise OSError('RAM-loader response checksum failed')
        return
    raise TimeoutError('RAM-loader command timed out')


def load_ram(fd, records):
    if read_register(fd, 0x41, 0xe3, 2) != bytes([7, 3]):
        raise RuntimeError('Expected the captured TOF8801 revision')
    if read_register(fd, 0x41, 0, 1) != b'\x80':
        raise RuntimeError('Expected fresh sensor bootloader')
    write_register(fd, 0x41, 0xe0, b'\x01')
    end = time.monotonic() + 1
    while read_register(fd, 0x41, 0xe0, 1) != b'\x41':
        if time.monotonic() > end:
            raise TimeoutError('Sensor CPU not ready')
        time.sleep(.002)
    boot_command(fd, 0x14, b'\x29')
    next_address = None
    for address, data in records:
        if address != next_address:
            boot_command(fd, 0x43, address.to_bytes(2, 'little'))
        boot_command(fd, 0x41, data)
        next_address = address + len(data)
    boot_command(fd, 0x11, response=False)
    end = time.monotonic() + 1
    while time.monotonic() < end:
        time.sleep(.01)
        app = read_register(fd, 0x41, 0, 2)
        if app[0] == 0xc0:
            return {'ram_firmware': True, 'app_id': hex(app[0]), 'major_version': app[1],
                    'uploaded_bytes': sum(len(data) for _, data in records)}
    raise TimeoutError('Sensor application did not start')


def range_samples(fd, seconds, calibration=None):
    if seconds not in range(1, 6):
        raise ValueError('Ranging must be bounded to 1–5 seconds')
    if read_register(fd, 0x41, 0, 2) != bytes([0xc0, 3]):
        raise RuntimeError('Expected the verified stock application v3')
    # v2-compatible extended command: no external calibration/state, default
    # algorithm and GPIO, no delay/noise override, 66 ms, 900k iterations.
    if calibration is not None and len(calibration) != 14:
        raise ValueError('Factory calibration must be exactly 14 bytes')
    capture = bytes([0, 0, 1 if calibration else 0, 0, 0, 0, 0, 66, 0x84, 3,
                     2 if calibration else 3])
    samples, previous = [], None
    try:
        write_register(fd, 0x41, 0xe1, b'\xff')
        write_register(fd, 0x41, 0xe2, b'\x01')
        if calibration is not None:
            write_register(fd, 0x41, 0x20, calibration)
        write_register(fd, 0x41, 6, capture)
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            time.sleep(.01)
            status = read_register(fd, 0x41, 0x1d, 1)[0]
            if status >= 0x10:
                raise OSError(f'Sensor application error: {status:#x}')
            pending = read_register(fd, 0x41, 0xe1, 1)[0]
            if pending & 1:
                frame = read_register(fd, 0x41, 0x1d, 11)
                if frame[1] != 0x55:
                    raise OSError('Unexpected result register contents')
                result = frame[3:]
                if result[0] != previous:
                    previous = result[0]
                    samples.append({'result_status': result[1] >> 6,
                                    'confidence': result[1] & 63,
                                    'distance_raw': int.from_bytes(result[2:4], 'little')})
                write_register(fd, 0x41, 0xe1, bytes([pending]))
    finally:
        try:
            write_register(fd, 0x41, 0x10, b'\xff')
        finally:
            write_register(fd, 0x41, 0xe2, b'\x00')
    # With algImmediateInterrupt disabled (stock alg=0), status 0 means
    # an uninterrupted result; status 3 belongs to the other algorithm mode.
    confident = [s for s in samples if s['confidence'] and s['result_status'] == 0]
    return {'frames': len(samples), 'with_confidence': len(confident),
            'result_status_counts': {i: sum(s['result_status'] == i for s in samples) for i in range(4)},
            'confidence_min': min((s['confidence'] for s in samples), default=None),
            'confidence_max': max((s['confidence'] for s in samples), default=None),
            'distance_mm_min': min((s['distance_raw'] for s in confident), default=None),
            'distance_mm_max': max((s['distance_raw'] for s in confident), default=None),
            'factory_calibration_loaded': calibration is not None,
            'distance_accuracy_verified': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--firmware', type=Path, help='Load only the pinned stock firmware into RAM')
    parser.add_argument('--range-seconds', type=int, choices=range(1, 6),
                        help='Also sample range results for a bounded period')
    parser.add_argument('--factory-calibration', type=Path, help='Original 14-byte handset calibration')
    parser.add_argument('--calibration-sha256', help='Expected digest from the original private backup')
    args = parser.parse_args()
    if Path('/etc/omarchy-mobile-oneplus13-root').read_text().strip() != 'oneplus13-cph2655-v1':
        raise RuntimeError('Expected the OnePlus 13 native root')
    calibration = None
    if bool(args.factory_calibration) != bool(args.calibration_sha256):
        parser.error('Factory calibration requires its expected SHA256')
    if args.factory_calibration:
        calibration = args.factory_calibration.read_bytes()
        if len(calibration) != 14 or hashlib.sha256(calibration).hexdigest() != args.calibration_sha256:
            raise ValueError('Factory calibration differs from its original backup')
        if not args.range_seconds:
            parser.error('Factory calibration is only used with --range-seconds')
    if args.range_seconds and not args.firmware:
        parser.error('--range-seconds requires the pinned --firmware')
    records = None
    if args.firmware:
        blob = args.firmware.read_bytes()
        if hashlib.sha256(blob).hexdigest() != FIRMWARE_SHA256:
            raise ValueError('Firmware differs from the verified CPH2655 capture')
        records = firmware_records(blob)
    lock = os.open('/run/oneplus13-tof.lock', os.O_CREAT | os.O_RDWR | os.O_CLOEXEC, 0o600)
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    adapters = [p for p in Path('/sys/bus/i2c/devices').glob('i2c-*')
                if (p / 'of_node').resolve().name == 'i2c@988000']
    if len(adapters) != 1:
        raise RuntimeError('Expected exactly one enabled I2C hub 2 adapter')
    if POWER.read_text().strip() != '0':
        raise RuntimeError('ToF is already powered; stop its current user first')
    fd = os.open('/dev/' + adapters[0].name, os.O_RDWR | os.O_CLOEXEC)
    try:
        POWER.write_text('1\n')
        for addr in (0x41, 0x42):
            try:
                status = read_register(fd, addr, 0xe0, 1)[0]
                ident = read_register(fd, addr, 0xe3, 2)
                app = read_register(fd, addr, 0, 2)
                print(json.dumps({'address': hex(addr), 'cpu_status': hex(status),
                                  'chip_id': hex(ident[0]), 'revision': hex(ident[1]),
                                  'app_id': hex(app[0]), 'app_version': app[1]}), flush=True)
            except OSError as error:
                print(json.dumps({'address': hex(addr), 'error': str(error)}), flush=True)
        if records is not None:
            print(json.dumps(load_ram(fd, records)), flush=True)
        if args.range_seconds:
            print(json.dumps(range_samples(fd, args.range_seconds, calibration)), flush=True)
    finally:
        try:
            POWER.write_text('0\n')
        finally:
            os.close(fd)
            os.close(lock)


if __name__ == '__main__':
    main()
