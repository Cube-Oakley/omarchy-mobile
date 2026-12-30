#!/usr/bin/env python3
"""Bounded Linux NFC netlink probe; no firmware or secure-element operations.

status | on INDEX | off INDEX | poll INDEX SECONDS
Polling holds one netlink socket, then stops discovery and powers down only
if this process powered the controller up. Tag identifiers are not printed.
"""
import argparse
import json
import os
import socket
import struct
import time


def attr(kind, data):
    length = len(data) + 4
    return struct.pack('=HH', length, kind) + data + bytes(-length % 4)


def attributes(data):
    result = {}
    while data:
        if len(data) < 4:
            raise ValueError('Truncated netlink attribute')
        length, kind = struct.unpack_from('=HH', data)
        if length < 4 or length > len(data):
            raise ValueError('Invalid netlink attribute length')
        result[kind & 0x3fff] = data[4:length]
        data = data[(length + 3) & ~3:]
    return result


class NFC:
    def __init__(self):
        self.sock = socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, 16)
        self.sock.bind((0, 0))
        self.sock.settimeout(12)
        self.seq = 0
        reply = self.exchange(0x10, 3, attr(2, b'nfc\0'))
        self.family = struct.unpack('=H', reply[0][1])[0]

    def close(self):
        self.sock.close()

    def exchange(self, family, command, data=b'', dump=False):
        self.seq += 1
        payload = struct.pack('=BBH', command, 1, 0) + data
        flags = 1 | (0x300 if dump else 4)  # REQUEST + DUMP or ACK
        header = struct.pack('=IHHII', len(payload) + 16, family, flags,
                             self.seq, self.sock.getsockname()[0])
        self.sock.sendto(header + payload, (0, 0))
        replies = []
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline:
            self.sock.settimeout(max(.001, deadline - time.monotonic()))
            block, _, msg_flags, sender = self.sock.recvmsg(65536)
            if sender[0] != 0:
                continue
            if msg_flags & socket.MSG_TRUNC:
                raise ValueError('Truncated netlink datagram')
            while block:
                if len(block) < 16:
                    raise ValueError('Truncated netlink header')
                length, kind, flags, seq, _ = struct.unpack_from('=IHHII', block)
                if length < 16 or length > len(block):
                    raise ValueError('Invalid netlink message length')
                body, block = block[16:length], block[(length + 3) & ~3:]
                if seq != self.seq:
                    continue
                if kind in (2, 3):  # ERROR (including successful ACK), DONE
                    error = struct.unpack_from('=i', body)[0] if len(body) >= 4 else 0
                    if error:
                        raise OSError(-error, os.strerror(-error))
                    if flags & 0x10:
                        raise RuntimeError('NFC device inventory changed during dump')
                    return replies
                if kind != family or len(body) < 4:
                    raise ValueError('Unexpected generic-netlink response')
                replies.append(attributes(body[4:]))
        raise TimeoutError('NFC netlink request timed out')

    def devices(self):
        result = []
        for values in self.exchange(self.family, 1, dump=True):
            result.append({'index': struct.unpack('=I', values[1])[0],
                           'name': values[2].rstrip(b'\0').decode(),
                           'protocols': struct.unpack('=I', values[3])[0],
                           'on': bool(values.get(12, b'\0')[0])})
        return result

    def command(self, command, index, extra=b''):
        return self.exchange(self.family, command, attr(1, struct.pack('=I', index)) + extra)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('status', 'on', 'off', 'poll'))
    parser.add_argument('index', type=int, nargs='?')
    parser.add_argument('seconds', type=int, nargs='?')
    args = parser.parse_args()
    if args.action != 'status' and (args.index is None or not 0 <= args.index < 2**32):
        parser.error('A valid device index is required')
    if args.action == 'poll' and (args.seconds is None or not 1 <= args.seconds <= 60):
        parser.error('Polling requires 1..60 seconds')
    nfc = NFC()
    try:
        if args.action in ('on', 'off'):
            nfc.command(2 if args.action == 'on' else 3, args.index)
        elif args.action == 'poll':
            device = next(d for d in nfc.devices() if d['index'] == args.index)
            powered, polling = False, False
            try:
                if not device['on']:
                    nfc.command(2, args.index); powered = True
                nfc.command(6, args.index, attr(13, struct.pack('=I', device['protocols'])))
                polling = True
                print('Discovery started', flush=True)
                time.sleep(args.seconds)
                targets = nfc.exchange(nfc.family, 8, attr(1, struct.pack('=I', args.index)), dump=True)
                print(json.dumps({'targets_found': len(targets)}))
            finally:
                try:
                    if polling: nfc.command(7, args.index)
                finally:
                    if powered: nfc.command(3, args.index)
        print(json.dumps(nfc.devices()))
    finally:
        nfc.close()


if __name__ == '__main__':
    main()
