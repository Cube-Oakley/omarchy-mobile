#!/usr/bin/env python3
"""flowsniff.py IFACE SECONDS: headers only (no payloads) of the packets on a
raw-IP interface (rmnet/qmap), grouped by flow: direction, protocol, remote
address and port, local port; count, bytes, and the median gap between
packets. For finding what keeps waking the phone over mobile data."""
import socket
import statistics
import struct
import sys
import time

iface, seconds = sys.argv[1], float(sys.argv[2])
s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(0x0003))
s.bind((iface, 0))
s.settimeout(0.5)
flows = {}
end = time.monotonic() + seconds
while time.monotonic() < end:
    try:
        data, addr = s.recvfrom(65535)
    except socket.timeout:
        continue
    out = addr[2] == socket.PACKET_OUTGOING
    v = data[0] >> 4
    if v == 4:
        ihl = (data[0] & 15) * 4
        proto = data[9]
        src, dst = socket.inet_ntop(socket.AF_INET, data[12:16]), socket.inet_ntop(socket.AF_INET, data[16:20])
        l4 = data[ihl:]
    elif v == 6:
        proto = data[6]
        src, dst = socket.inet_ntop(socket.AF_INET6, data[8:24]), socket.inet_ntop(socket.AF_INET6, data[24:40])
        l4 = data[40:]
    else:
        continue
    sport = dport = 0
    if proto in (6, 17) and len(l4) >= 4:
        sport, dport = struct.unpack('!HH', l4[:4])
    remote, rport, lport = (dst, dport, sport) if out else (src, sport, dport)
    key = ('out' if out else 'in', {6: 'tcp', 17: 'udp', 1: 'icmp', 58: 'icmp6'}.get(proto, str(proto)), remote, rport, lport)
    f = flows.setdefault(key, [0, 0, []])
    f[0] += 1
    f[1] += len(data)
    f[2].append(time.monotonic())
rows = []
for key, (n, size, times) in flows.items():
    gaps = [b - a for a, b in zip(times, times[1:])]
    rows.append((n, key, size, round(statistics.median(gaps), 1) if gaps else None))
for n, key, size, gap in sorted(rows, reverse=True)[:40]:
    print(f'{n:5d} {size:8d} B  gap {gap!s:>6}  {" ".join(map(str, key))}')
