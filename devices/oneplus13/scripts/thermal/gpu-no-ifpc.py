#!/usr/bin/env python3
"""gpu-no-ifpc.py SECONDS [NODE]: hold msm's sysprof at 1 on the GPU for
SECONDS. The GMU then keeps the GPU out of inter-frame power collapse
(IFPC) until the file descriptor closes; perf counters are preserved too.
Needs CAP_SYS_ADMIN."""
import fcntl, os, struct, sys, time
DRM_IOCTL_MSM_SET_PARAM = 0x40186441      # DRM_IOW(0x40 + 0x01, 24 bytes)
MSM_PIPE_3D0, MSM_PARAM_SYSPROF = 0x10, 0x0b
node = sys.argv[2] if len(sys.argv) > 2 else '/dev/dri/renderD128'
fd = os.open(node, os.O_RDWR)
fcntl.ioctl(fd, DRM_IOCTL_MSM_SET_PARAM, struct.pack('<IIQII', MSM_PIPE_3D0, MSM_PARAM_SYSPROF, 1, 0, 0))
print(f'sysprof 1 held on {node}', flush=True)
time.sleep(float(sys.argv[1]))
os.close(fd)
