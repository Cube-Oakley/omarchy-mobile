#!/usr/bin/env python3
"""OnePlus 13 GNSS: the modem's location engine as an NMEA socket.

The receiver is in the modem, behind the QMI location service (LOC) on QRTR.
This daemon serves NMEA lines on a Unix socket (/run/gnss-share.sock, the path
and plain-line protocol of postmarketOS's gnss-share, which GeoClue's NMEA
source reads) and runs a GNSS session only while at least one client is
connected: with none, the engine is stopped.

The modem's LOC service needs, before anything else, the client's interface
revision and, when registering for events, the client type "framework"
(AFW); without it every registration is refused (InvalidArgument). It does not
produce NMEA itself (NotSupported), so GGA and RMC are built from its position
reports. Locations are never logged.
"""
import math
import os
import select
import signal
import socket
import struct
import subprocess
import time

SOCKET = '/run/gnss-share.sock'
LOC = 16
AF_QIPCRTR = getattr(socket, 'AF_QIPCRTR', 42)
LOOKUP = '/opt/oneplus13-modem/bin/qrtr-lookup'
LOOKUP_ENV = {'LD_LIBRARY_PATH': '/opt/oneplus13-modem/lib'}
REVISION = 0xA0
CLIENT_AFW = 1
EVENT_POSITION = 0x1
SESSION = 1
STALL = 30           # seconds without a report before the session restarts


def log(msg):
    print(time.strftime('%T'), msg, flush=True)


def tlv(kind, fmt, *values):
    body = struct.pack('<' + fmt, *values)
    return struct.pack('<BH', kind, len(body)) + body


def parse(body):
    tlvs, i = {}, 0
    while i + 3 <= len(body):
        kind, size = struct.unpack_from('<BH', body, i)
        tlvs[kind] = body[i + 3:i + 3 + size]
        i += 3 + size
    return tlvs


def find_loc():
    out = subprocess.run([LOOKUP], capture_output=True, text=True, env=LOOKUP_ENV,
                         timeout=10).stdout
    for line in out.splitlines():
        f = line.split()
        if len(f) >= 5 and f[0] == str(LOC):
            return int(f[3]), int(f[4])
    return None


class Loc:
    """One QMI LOC client over QRTR, its session started."""

    def __init__(self, addr):
        self.addr, self.txn = addr, 0
        self.sock = socket.socket(AF_QIPCRTR, socket.SOCK_DGRAM)
        self.pending = []
        self.started = False
        self.unlock_from = self.unlock_to = None
        try:
            for msg, body in ((0x20, tlv(1, 'I', REVISION)),
                              (0x21, tlv(1, 'Q', EVENT_POSITION) + tlv(0x11, 'I', CLIENT_AFW))):
                self.checked_request(msg, body)
            # Fresh modem boots restore the engine's "all" lock from EFS.
            # Permit mobile-initiated sessions only, preserving any MT lock.
            lock = self.engine_lock()
            if lock in (2, 4):  # MI -> none; all -> MT
                self.unlock_from, self.unlock_to = lock, {2: 1, 4: 3}[lock]
                self.indication(0x3a, tlv(1, 'I', self.unlock_to))
            self.checked_request(0x22, tlv(1, 'B', SESSION) +
                                 tlv(0x10, 'I', 1) + tlv(0x13, 'I', 1000))
            self.started = True
        except BaseException:
            self.close()
            raise

    def checked_request(self, msg, body=b''):
        result = self.request(msg, body)
        if result != (0, 0):
            raise OSError(f'LOC request {msg:#x} failed: {result}')

    def indication(self, msg, body=b''):
        # LOC lock operations acknowledge the request first, then report the
        # actual operation result in an indication (possibly arriving first).
        self.pending = [p for p in self.pending
                        if len(p) < 7 or p[0] != 4 or struct.unpack_from('<H', p, 3)[0] != msg]
        self.checked_request(msg, body)
        end = time.monotonic() + 5
        while True:
            for index, data in enumerate(self.pending):
                if len(data) < 7:
                    continue
                kind, _, mid, size = struct.unpack_from('<BHHH', data)
                if kind != 4 or mid != msg or size > len(data) - 7:
                    continue
                self.pending.pop(index)
                fields = parse(data[7:7 + size])
                if fields.get(1) != bytes(4):
                    raise OSError(f'LOC indication {msg:#x} failed')
                return fields
            remaining = end - time.monotonic()
            if remaining <= 0:
                raise OSError(f'LOC indication {msg:#x} timed out')
            self.sock.settimeout(remaining)
            self.pending.append(self.sock.recv(65536))

    def engine_lock(self):
        value = self.indication(0x3b).get(0x10, b'')
        if len(value) != 4 or struct.unpack('<I', value)[0] not in (1, 2, 3, 4):
            raise OSError('Invalid LOC engine-lock response')
        return struct.unpack('<I', value)[0]

    def request(self, msg, body=b''):
        self.txn = self.txn % 0xffff + 1
        self.sock.sendto(struct.pack('<BHHH', 0, self.txn, msg, len(body)) + body, self.addr)
        end = time.monotonic() + 5
        while time.monotonic() < end:
            self.sock.settimeout(max(0.05, end - time.monotonic()))
            try:
                data, _ = self.sock.recvfrom(65536)
            except socket.timeout:
                break
            if len(data) < 7:
                continue
            kind, txn, mid, size = struct.unpack_from('<BHHH', data)
            if size > len(data) - 7:
                continue
            if kind == 2 and txn == self.txn and mid == msg:
                result = parse(data[7:7 + size]).get(2)
                return struct.unpack('<HH', result) if result and len(result) == 4 else None
            self.pending.append(data)
        return None

    def close(self):
        try:
            if self.started:
                self.checked_request(0x23, tlv(1, 'B', SESSION))
        except OSError as error:
            log(f'cannot stop session: {error}')
        finally:
            self.started = False
            try:
                # Do not overwrite a lock choice made by another LOC client.
                if self.unlock_from is not None and self.engine_lock() == self.unlock_to:
                    self.indication(0x3a, tlv(1, 'I', self.unlock_from))
            except OSError as error:
                log(f'cannot restore engine lock: {error}')
            finally:
                self.unlock_from = self.unlock_to = None
                self.sock.close()


def checksum(sentence):
    value = 0
    for ch in sentence.encode():
        value ^= ch
    return f'${sentence}*{value:02X}\r\n'


def angle(value, positive, negative, width):
    hemisphere = positive if value >= 0 else negative
    value = abs(value)
    degrees = int(value)
    minutes = (value - degrees) * 60
    return f'{degrees:0{width}d}{minutes:07.4f}', hemisphere


def nmea(report):
    """GGA and RMC for a successful position report, else nothing."""
    t = parse(report)
    if t.get(1) != b'\0\0\0\0' or 0x10 not in t or 0x11 not in t or 0x25 not in t:
        return b''
    lat = struct.unpack('<d', t[0x10])[0]
    lon = struct.unpack('<d', t[0x11])[0]
    if not (math.isfinite(lat) and math.isfinite(lon)):
        return b''
    stamp = struct.unpack('<Q', t[0x25])[0] / 1000
    when = time.gmtime(stamp)
    hms = time.strftime('%H%M%S', when) + f'.{int(stamp * 100) % 100:02d}'
    lat_s, ns = angle(lat, 'N', 'S', 2)
    lon_s, ew = angle(lon, 'E', 'W', 3)
    used = t[0x2c][0] if 0x2c in t and t[0x2c] else 0
    hdop = struct.unpack('<fff', t[0x24])[1] if len(t.get(0x24, b'')) == 12 else 0.0
    msl = struct.unpack('<f', t[0x1b])[0] if 0x1b in t else None
    ellipsoid = struct.unpack('<f', t[0x1a])[0] if 0x1a in t else None
    alt = f'{msl:.1f},M' if msl is not None else ','
    sep = f'{ellipsoid - msl:.1f},M' if msl is not None and ellipsoid is not None else ','
    speed = struct.unpack('<f', t[0x18])[0] * 1.943844 if 0x18 in t else 0.0
    course = f'{struct.unpack("<f", t[0x20])[0]:.1f}' if 0x20 in t else ''
    gga = f'GPGGA,{hms},{lat_s},{ns},{lon_s},{ew},1,{used:02d},{hdop:.1f},{alt},{sep},,'
    rmc = (f'GPRMC,{hms},A,{lat_s},{ns},{lon_s},{ew},{speed:.1f},{course},'
           f'{time.strftime("%d%m%y", when)},,,A')
    return (checksum(gga) + checksum(rmc)).encode()


def main():
    probe = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        probe.connect(SOCKET)
        log('another instance serves the socket; exiting')
        return
    except OSError:
        pass
    finally:
        probe.close()
    try:
        os.unlink(SOCKET)
    except FileNotFoundError:
        pass
    server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    server.bind(SOCKET)
    os.chmod(SOCKET, 0o666)
    server.listen(8)
    clients, loc, last, retry = [], None, 0.0, 0.0
    log(f'listening on {SOCKET}')
    try:
        while True:
            if clients and loc is None and time.monotonic() >= retry:
                addr = find_loc()
                try:
                    if addr is None:
                        raise OSError('no location service (modem down?)')
                    loc = Loc(addr)
                    last = time.monotonic()
                    log(f'session started for {len(clients)} client(s)')
                except OSError as error:
                    log(f'cannot start: {error}')
                    loc, retry = None, time.monotonic() + 10
            if not clients and loc is not None:
                loc.close()
                loc = None
                log('no clients; engine stopped')
            if loc is not None and time.monotonic() - last > STALL:
                log('no reports; restarting the session')
                loc.close()
                loc = None
                continue
            watch = [server] + clients + ([loc.sock] if loc else [])
            ready, _, _ = select.select(watch, [], [], 1)
            for sock in ready:
                if sock is server:
                    conn, _ = server.accept()
                    conn.setblocking(False)
                    clients.append(conn)
                    log(f'client connected ({len(clients)})')
                elif loc is not None and sock is loc.sock:
                    loc.pending.append(loc.sock.recv(65536))
                else:
                    try:
                        gone = not sock.recv(4096)
                    except OSError:
                        gone = True
                    if gone:
                        clients.remove(sock)
                        sock.close()
                        log(f'client left ({len(clients)})')
            if loc is None:
                continue
            for data in loc.pending:
                if len(data) < 7:
                    continue
                kind, _, mid, size = struct.unpack_from('<BHHH', data)
                if kind != 4 or mid != 0x24:
                    continue
                last = time.monotonic()
                lines = nmea(data[7:7 + size])
                for conn in list(clients):
                    try:
                        if lines:
                            conn.sendall(lines)
                    except OSError:
                        clients.remove(conn)
                        conn.close()
            loc.pending.clear()
    finally:
        if loc is not None:
            loc.close()
        for conn in clients:
            conn.close()
        server.close()
        os.unlink(SOCKET)



if __name__ == '__main__':
    def terminate(_signum, _frame):
        raise SystemExit(0)
    signal.signal(signal.SIGTERM, terminate)
    signal.signal(signal.SIGINT, terminate)
    main()
