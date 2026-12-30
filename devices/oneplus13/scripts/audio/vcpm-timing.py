#!/usr/bin/env python3
"""Send VCPM_PARAM_ID_TIMING_INFO (v1) for a VSID through snd-q6apm's
voice_debug_cfg, with TX/RX references LEAD_MS ahead of the Qtimer.
  vcpm-timing.py [LEAD_MS=200] [VFR_MODE=0] [VSID=11c05000] [PID=0800135f]"""
import subprocess, sys
lead = int(sys.argv[1]) if len(sys.argv) > 1 else 200
mode = int(sys.argv[2]) if len(sys.argv) > 2 else 0
vsid = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x11C05000
pid = int(sys.argv[4], 16) if len(sys.argv) > 4 else 0x0800135F
now = int(subprocess.run(['/root/op13-dev/voice-bench/qtimer'], capture_output=True, text=True).stdout.split()[0])
ref = now + lead * 1000
lo, hi = ref & 0xffffffff, ref >> 32
if pid == 0x0800135F:   # TIMING_INFO: u64 version, then the v1 payload
    words = [1, 0, vsid, mode, lo, hi, lo, hi, 20000, 0, 0, 0, 0, 0]
else:                   # TIMING_REFERENCES: vfr_mode, vsid, tx u64, rx u64, cycle
    words = [mode, vsid, lo, hi, lo, hi, 20000, 0]
size = (len(words) - (1 if pid != 0x0800135F else 0)) * 4 if pid != 0x0800135F else 56
cmd = 'tx 4 %08x %x 0 ' % (pid, size if pid == 0x0800135F else 28) + ' '.join('%x' % w for w in words)
print('now', now, 'ref', ref, cmd)
with open('/sys/module/snd_q6apm/parameters/voice_debug_cfg', 'w') as f:
    f.write(cmd)
