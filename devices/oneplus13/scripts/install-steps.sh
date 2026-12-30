#!/bin/bash
# install-steps.sh: step counting on the OnePlus 13, from the laptop.
#
# Builds on the phone, beside the sensor stack's own libssc (which stays as
# it is): libssc from the phone's tree (/var/tmp/libssc-light: upstream
# 54dd13e with 0001 and 0002) plus 0003 (opt-in no-wakeup delivery) in
# /var/tmp/libssc-steps, and adapter/sensors/op13-pedometer.c against it.
# Installs both in /opt/oneplus13-sensors/steps with SHA256SUMS, the service
# (adapter/sensors/oneplus13-steps.py) and its system-bus policy, and starts
# it. The session starts it at boot (native-persistent-session.sh). Counting
# itself stays off until Settings > Activity turns it on.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
S=$here/out/native-probe17/arch-session/ssh
B=/usr/local/lib/omarchy-mobile/oneplus13
$S 'cat > /var/tmp/libssc-0003.patch' <"$here/adapter/userspace/libssc/0003-optional-no-wakeup-delivery.patch"
$S 'cat > /var/tmp/op13-pedometer.c' <"$here/adapter/sensors/op13-pedometer.c"
$S "cat > $B/oneplus13-steps.py && chmod 755 $B/oneplus13-steps.py" <"$here/adapter/sensors/oneplus13-steps.py"
$S 'bash -s' <<'EOF'
set -euo pipefail
src=/var/tmp/libssc-steps
rm -rf "$src" && mkdir "$src"
(cd /var/tmp/libssc-light && tar --exclude='./build*' -cf - .) | tar -C "$src" -xf -
(cd "$src" && patch -p1 </var/tmp/libssc-0003.patch)
python3 /var/tmp/pydeps/meson-1.12.1/meson.py setup "$src/build" "$src" >/tmp/libssc-steps-setup.log
ninja -C "$src/build" >/tmp/libssc-steps-build.log
glib=$(pkg-config --cflags --libs glib-2.0 gio-2.0 gobject-2.0)
gcc -O2 -Wall -o /var/tmp/op13-pedometer /var/tmp/op13-pedometer.c \
    -I"$src/src" -I"$src/build/src" -L"$src/build/src" -lssc $glib
dest=/opt/oneplus13-sensors/steps
mkdir -p "$dest"
install -m755 /var/tmp/op13-pedometer "$dest/op13-pedometer"
install -m644 "$src/build/src/libssc.so.2" "$dest/libssc.so.2"
(cd "$dest" && sha256sum op13-pedometer libssc.so.2 >SHA256SUMS)
cat >/etc/dbus-1/system.d/org.omarchy.Mobile.Steps.conf <<'XML'
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <policy user="root">
    <allow own="org.omarchy.Mobile.Steps"/>
  </policy>
  <policy context="default">
    <allow send_destination="org.omarchy.Mobile.Steps"/>
  </policy>
</busconfig>
XML
dbus-send --system --type=method_call --dest=org.freedesktop.DBus / org.freedesktop.DBus.ReloadConfig
pkill -f '^python3 /usr/local/lib/omarchy-mobile/oneplus13/oneplus13-steps.py' || true
setsid -f python3 /usr/local/lib/omarchy-mobile/oneplus13/oneplus13-steps.py \
    >>/run/oneplus13-steps.log 2>&1 </dev/null
sync
cat "$dest/SHA256SUMS"
EOF
