#!/usr/bin/env python3
# lab-tombstoned.py: stock's tombstoned inside the camera lab, for debugging,
# so a crashing provider or APS worker leaves a tombstone (backtrace,
# registers) in /run/cam-hal/data/tombstones instead of just "failed to
# connect to tombstoned". Run it in the lab's namespaces (it ends with them):
#
#   nsenter -t $(cat /run/cam-hal-logs/lab.pid) -m -p -r -w lab-tombstoned.py
#
# It creates the three sockets stock's tombstoned.rc has init create. libcutils
# accepts a control socket only if it is bound at /dev/socket/NAME, so they are
# bound from inside the chroot. The APS worker's private /dev overlay binds
# /dev/socket through (aps-sdk-probe-lab.sh): a socket reached through
# overlayfs refuses connections.
import os
import socket

root = '/run/cam-hal'
for d in ('dev/socket', 'data/tombstones', 'data/anr'):
    os.makedirs(f'{root}/{d}', exist_ok=True)
os.chmod(f'{root}/data/tombstones', 0o1777)
os.chmod(f'{root}/data/anr', 0o1777)
env = dict(os.environ)
keep, names = [], []
outside = os.open('/', os.O_RDONLY | os.O_DIRECTORY)
os.chroot(root)
os.chdir('/')
for name in ('tombstoned_crash', 'tombstoned_intercept', 'tombstoned_java_trace'):
    path = f'/dev/socket/{name}'
    try:
        os.unlink(path)
    except FileNotFoundError:
        pass
    s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    s.bind(path)
    os.chmod(path, 0o666)
    os.set_inheritable(s.fileno(), True)
    keep.append(s)
    env['ANDROID_SOCKET_' + name] = str(s.fileno())
    names.append('ANDROID_SOCKET_' + name)
os.fchdir(outside)
os.chroot('.')
os.chdir('/')
env['ENTER_KEEP'] = ' '.join(names)
env['ENTER_LIBS'] = '/system/lib64:/system_ext/lib64'
enter = '/opt/oneplus13-camera-stock/bin/enter-android'
os.execve(enter, [enter, root, '/system/bin/tombstoned'], env)
