# gap-sum.py PID FILES...: per gap (>14 ms, while moving) the busy threads
# and their hottest stacks.
import sys, json, os, subprocess, collections
pid = sys.argv[1]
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
cache = {}
def resolve(addrs):
    todo = [a for a in addrs if a not in cache]
    if todo:
        out = subprocess.run(['eu-addr2line', '-p', pid, '-f', '-C'] + ['0x' + a for a in todo], capture_output=True, text=True).stdout.split('\n')
        for i, a in enumerate(todo):
            name = out[2 * i] if 2 * i < len(out) else '??'
            if name.startswith('??'):
                v = int(a, 16)
                for lo, hi, off, lib in maps:
                    if lo <= v < hi: name = f'{lib.rsplit("/", 1)[-1]}+{v - lo + off:x}'; break
            cache[a] = name
    return [cache[a] for a in addrs]
for base in sys.argv[2:]:
    frames = json.load(open(base + '.frames'))
    start = float(open(base + '.start').read().strip() or 0)
    rows = [l.split() for l in open(base + '.txt') if l.strip()]
    print(f'== {base}: {len(frames)} frames')
    for a, b in zip(frames, frames[1:]):
        gap = b[0] - a[0]
        if gap <= 14: continue
        lo, hi = start + a[0], start + b[0]
        busy = collections.Counter(); stacks = collections.defaultdict(collections.Counter)
        for r in rows:
            if lo <= int(r[0]) <= hi:
                busy[r[1]] += 1
                user = [x for x in r[2:] if len(x) <= 12][:int(os.environ.get('DEPTH', '9'))]
                stacks[r[1]][' < '.join(n[:50] for n in resolve(user))] += 1
        print(f' gap {gap} ms at {a[0]} (t {a[1]}): ' + ', '.join(f'{names.get(t, t)}/{t[-3:]} {c / 2:.0f}ms' for t, c in busy.most_common(4)))
        for t, c in busy.most_common(2):
            for st, n in stacks[t].most_common(2): print(f'    {names.get(t, t)[:10]} {n / 2:.0f}ms {st}')
