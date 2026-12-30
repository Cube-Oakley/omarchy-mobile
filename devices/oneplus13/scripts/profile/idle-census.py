#!/usr/bin/env python3
"""idle-census.py [SECONDS]: what runs while nothing should (run as root).

Over the window: CPU time and context switches per thread (wakeups), GPU
time per DRM client (fdinfo drm-engine-gpu), and the system's wakeup-ish
counters (interrupts by source, total context switches)."""
import os, sys, time, collections

def threads():
    out = {}
    for pid in os.listdir('/proc'):
        if not pid.isdigit(): continue
        try: pcomm = open(f'/proc/{pid}/comm').read().strip()
        except OSError: continue
        try: tids = os.listdir(f'/proc/{pid}/task')
        except OSError: continue
        for tid in tids:
            try:
                st = open(f'/proc/{pid}/task/{tid}/stat').read().rsplit(')', 1)[1].split()
                comm = open(f'/proc/{pid}/task/{tid}/comm').read().strip()
                sw = 0
                for line in open(f'/proc/{pid}/task/{tid}/status'):
                    if line.startswith(('voluntary_ctxt_switches', 'nonvoluntary_ctxt_switches')): sw += int(line.split()[1])
                out[(pid, tid)] = (pcomm, comm, int(st[11]) + int(st[12]), sw)
            except (OSError, IndexError, ValueError): pass
    return out

def gpu():
    out = {}
    for pid in os.listdir('/proc'):
        if not pid.isdigit(): continue
        try: fds = os.listdir(f'/proc/{pid}/fdinfo')
        except OSError: continue
        seen = set()
        for fd in fds:
            try: text = open(f'/proc/{pid}/fdinfo/{fd}').read()
            except OSError: continue
            if 'drm-engine-gpu' not in text: continue
            info = dict(l.split(':', 1) for l in text.splitlines() if ':' in l)
            cid = info.get('drm-client-id', '').strip()
            if cid in seen: continue
            seen.add(cid)
            ns = int(info['drm-engine-gpu'].split()[0])
            try: comm = open(f'/proc/{pid}/comm').read().strip()
            except OSError: comm = pid
            out[(pid, cid)] = (comm, ns)
    return out

def io():
    out = {}
    for pid in os.listdir('/proc'):
        if not pid.isdigit(): continue
        try:
            info = dict(l.split(':', 1) for l in open(f'/proc/{pid}/io').read().splitlines())
            comm = open(f'/proc/{pid}/comm').read().strip()
        except OSError: continue
        out[pid] = (comm, int(info['write_bytes']), int(info['syscw']))
    return out

def irqs():
    out = {}
    for line in open('/proc/interrupts').read().splitlines()[1:]:
        parts = line.split()
        if not parts: continue
        name = parts[0].rstrip(':')
        counts = [int(x) for x in parts[1:] if x.isdigit()]
        out[name + ' ' + ' '.join(p for p in parts[1 + len(counts):])[-40:]] = sum(counts)
    return out

secs = float(sys.argv[1]) if len(sys.argv) > 1 else 60
hz = os.sysconf('SC_CLK_TCK')
t1, g1, i1, o1 = threads(), gpu(), irqs(), io()
time.sleep(secs)
t2, g2, i2, o2 = threads(), gpu(), irqs(), io()
rows = []
for key, (pcomm, comm, cpu, sw) in t2.items():
    a = t1.get(key)
    if not a: continue
    rows.append((cpu - a[2], sw - a[3], pcomm, comm, key))
print(f'== threads over {secs:.0f} s: CPU ms, wakeups/s (top by CPU)')
for cpu, sw, pcomm, comm, key in sorted(rows, reverse=True)[:25]:
    print(f'{cpu * 1000 / hz:8.0f} ms {sw / secs:7.1f}/s  {pcomm}/{comm} [{key[0]}/{key[1]}]')
print('== top by wakeups')
for cpu, sw, pcomm, comm, key in sorted(rows, key=lambda r: -r[1])[:20]:
    print(f'{cpu * 1000 / hz:8.0f} ms {sw / secs:7.1f}/s  {pcomm}/{comm} [{key[0]}/{key[1]}]')
procs = collections.Counter(); pw = collections.Counter()
for cpu, sw, pcomm, comm, key in rows: procs[(key[0], pcomm)] += cpu; pw[(key[0], pcomm)] += sw
print('== processes by CPU')
for (pid, name), cpu in procs.most_common(15): print(f'{cpu * 1000 / hz:8.0f} ms {pw[(pid, name)] / secs:7.1f}/s  {name} [{pid}]')
print('== GPU time by client')
for key, (comm, ns) in sorted(g2.items(), key=lambda kv: -(kv[1][1] - g1.get(kv[0], (0, kv[1][1]))[1])):
    d = ns - g1.get(key, (comm, ns))[1]
    if d > 0: print(f'{d / 1e6:8.1f} ms  {comm} [{key[0]} client {key[1]}]')
print('== disk writes (bytes to storage, write calls)')
for pid, (comm, wb, sc) in sorted(o2.items(), key=lambda kv: -(kv[1][1] - o1.get(kv[0], kv[1])[1]))[:10]:
    a = o1.get(pid)
    if a and (wb - a[1] or sc - a[2]): print(f'{(wb - a[1]) / 1024:8.0f} KiB {(sc - a[2]) / secs:6.1f} writes/s  {comm} [{pid}]')
print('== interrupts/s')
for name, n in sorted(((k, v - i1.get(k, v)) for k, v in i2.items()), key=lambda kv: -kv[1])[:15]:
    if n: print(f'{n / secs:8.1f}  {name}')
