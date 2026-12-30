# ksum.py PROF TID FROM TO T0SHIFT: kernel callchains resolved by kallsyms
import sys, bisect, collections
rows = [l.split() for l in open(sys.argv[1]) if l.strip()]
t0 = min(int(r[0]) for r in rows)
syms = []
for l in open('/proc/kallsyms'):
    a, t, n = l.split()[:3]
    if t in 'tTwW': syms.append((int(a, 16), n))
syms.sort(); keys = [s[0] for s in syms]
def name(a):
    i = bisect.bisect_right(keys, a) - 1
    return syms[i][1] if i >= 0 else hex(a)
c = collections.Counter()
for r in rows:
    if r[1] != sys.argv[2] or not (int(sys.argv[3]) <= int(r[0]) - t0 <= int(sys.argv[4])): continue
    k = [int(a, 16) for a in r[2:] if len(a) == 16 and int(a, 16) < 0xfffffffffffff000]
    c[' < '.join(name(a) for a in k[:12])] += 1
for s, n in c.most_common(8): print(n, s, '\n')
