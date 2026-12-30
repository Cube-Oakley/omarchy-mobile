#!/bin/bash
# install-motion.sh: whether the phone is moving, on the OnePlus 13, from the
# laptop. Builds adapter/sensors/op13-motion.c on the phone against the
# sensor stack's own libssc (/var/tmp/libssc-light, the library in
# /opt/oneplus13-sensors, which asks the hub to wake the phone for events),
# installs it in /opt/oneplus13-sensors/motion with SHA256SUMS and the
# service (adapter/sensors/oneplus13-motion.py), and starts it. The session
# starts it at boot (native-persistent-session.sh).
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
S=$here/out/native-probe17/arch-session/ssh
B=/usr/local/lib/omarchy-mobile/oneplus13
$S 'cat > /var/tmp/op13-motion.c' <"$here/adapter/sensors/op13-motion.c"
$S "cat > $B/oneplus13-motion.py.new" <"$here/adapter/sensors/oneplus13-motion.py"
$S 'bash -s' <<'SCRIPT'
set -euo pipefail
B=/usr/local/lib/omarchy-mobile/oneplus13
src=/var/tmp/libssc-light
cmp "$src/build/src/libssc.so.2" /opt/oneplus13-sensors/libssc.so.2
glib=$(pkg-config --cflags --libs glib-2.0 gio-2.0 gobject-2.0)
gcc -O2 -Wall -o /var/tmp/op13-motion /var/tmp/op13-motion.c \
    -I"$src/src" -I"$src/build/src" -L"$src/build/src" -lssc $glib
dest=/opt/oneplus13-sensors/motion
mkdir -p "$dest"
install -m755 /var/tmp/op13-motion "$dest/op13-motion"
(cd "$dest" && sha256sum op13-motion >SHA256SUMS)
python3 -m py_compile "$B/oneplus13-motion.py.new"
install -m755 "$B/oneplus13-motion.py.new" "$B/oneplus13-motion.py" && rm "$B/oneplus13-motion.py.new"
pkill -f '^python3 /usr/local/lib/omarchy-mobile/oneplus13/oneplus13-motion.py' || true
setsid -f python3 "$B/oneplus13-motion.py" >>/run/oneplus13-motion.log 2>&1 </dev/null
sync
cat "$dest/SHA256SUMS"
SCRIPT
