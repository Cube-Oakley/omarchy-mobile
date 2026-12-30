# alloc-sum.py PID [MIN_MB]: allocations at or over MIN_MB, by time, with stacks
import sys, subprocess, os, collections
pid = sys.argv[1]; least = float(sys.argv[2]) if len(sys.argv) > 2 else 1
rows = [l.split() for l in open('/tmp/alloc.txt') if l.strip()]
names = {}
for t in os.listdir(f'/proc/{pid}/task'):
    try: names[t] = open(f'/proc/{pid}/task/{t}/comm').read().strip()
    except OSError: pass
maps = []
for l in open(f'/proc/{pid}/maps'):
    f = l.split()
    if len(f) >= 6 and 'x' in f[1]:
        lo, hi = (int(x, 16) for x in f[0].split('-'))
        maps.append((lo, hi, int(f[2], 16), f[5]))
big = [r for r in rows if int(r[2]) >= least * 1048576]
addrs = sorted({a for r in big for a in r[4:] if len(a) <= 12})
out = subprocess.run(['eu-addr2line', '-p', pid, '-f', '-C'] + ['0x' + a for a in addrs], capture_output=True, text=True).stdout.split('\n')
fn = {}
for i, a in enumerate(addrs):
    name = out[2 * i]
    if name.startswith('??'):
        v = int(a, 16)
        for lo, hi, off, lib in maps:
            if lo <= v < hi: name = f'{lib.rsplit("/", 1)[-1]}+{v - lo + off:x}'; break
    fn[a] = name
t0 = int(rows[0][0]) if rows else 0
print('all allocations', len(rows), 'total MB', sum(int(r[2]) for r in rows) / 1048576)
depth = int(os.environ.get('DEPTH', '16'))
for r in big:
    st = ' < '.join(fn.get(a, a)[:48] for a in r[4:][1:depth])
    print(f'{r[0]} {names.get(r[1], r[1])[:10]} {int(r[2]) / 1048576:.1f}MB flags {r[3]}: {st}')
