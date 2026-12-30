#!/bin/bash
# Test only: the shell's GPU memory (total, purgeable) every ~10 ms through
# an open then a swipe home, printing changes.
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
A=/root/op13-dev/as-desktop.sh
Q="qs ipc -p $session_home/.config/quickshell/omarchy-mobile/shell.qml call mobile"
P=$(pgrep -f "^quickshell -n -d -p $session_home/.config/quickshell/omarchy-mobile/shell.qml")
fd=$(for f in /proc/$P/fdinfo/*; do grep -q "drm-client-id:.15$" $f 2>/dev/null && echo ${f##*/} && break; done)
[ -n "$fd" ] || fd=$(for f in /proc/$P/fdinfo/*; do grep -q "^drm-total" $f 2>/dev/null && echo ${f##*/} && break; done)
python3 - $P $fd <<'PY' &
import sys, time
pid, fd = sys.argv[1:]
t0 = time.time(); last = None
while time.time() - t0 < 9:
    v = {}
    for l in open(f'/proc/{pid}/fdinfo/{fd}'):
        k, _, x = l.partition(':')
        if k in ('drm-total-memory', 'drm-purgeable-memory', 'drm-resident-memory'):
            n, unit = x.split()
            v[k[4:7]] = int(n) // (1024 if unit == 'KiB' else 1)
    cur = (v.get('tot'), v.get('pur', 0))
    if cur != last:
        print(f'{(time.time()-t0)*1000:6.0f} total {cur[0]:5d} MiB purgeable {cur[1]:4d} MiB')
        last = cur
    time.sleep(0.01)
PY
sleep 0.2
echo "open at $(date +%s%3N)"; $A $Q openFromHome omarchy-mobile-webapp-x-com >/dev/null
sleep 4
echo "home"; $A $Q swipeHome >/dev/null
wait
