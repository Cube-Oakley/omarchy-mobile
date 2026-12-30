#!/bin/bash
# install.sh (from the host, over the phone's root SSH): the pieces of the
# OnePlus 13's account desktop (devices/oneplus13/docs/user-session.md): the root
# entry point and its rules, the session scripts that start the desktop as
# the account named in /etc/omarchy-mobile/session, the device adapters'
# root copies, and the camera lab's and charge guard's changes. With no
# session file every script keeps starting root's desktop, so this changes
# nothing until setup-user.sh prepare and switch.
set -euo pipefail
dev=$(cd "$(dirname "$0")/.." && pwd)
ssh=${SSH:-$dev/out/native-probe17/arch-session/ssh}
base=/usr/local/lib/omarchy-mobile/oneplus13
aps=/opt/oneplus13-camera-stock/aps
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
copy() { install -D -m "$3" "$dev/$1" "$stage/$2"; }
copy session/oneplus13-root usr/local/sbin/oneplus13-root 0755
copy session/50-omarchy-mobile.rules etc/polkit-1/rules.d/50-omarchy-mobile.rules 0644
copy session/70-omarchy-mobile.rules etc/udev/rules.d/70-omarchy-mobile.rules 0644
copy session/71-oneplus13-wifi-recover.rules etc/udev/rules.d/71-oneplus13-wifi-recover.rules 0644
copy session/setup-user.sh "${base#/}/setup-user.sh" 0755
copy scripts/session-user.sh "${base#/}/session-user.sh" 0644
copy adapter/root-entry.sh "${base#/}/root-entry.sh" 0755
copy adapter/desktop-prepare.sh "${base#/}/desktop-prepare.sh" 0755
copy adapter/suspend.py "${base#/}/suspend.py" 0755
copy adapter/reboot.sh "${base#/}/reboot.sh" 0755
copy adapter/display-hook.sh "${base#/}/display-hook.sh" 0755
copy adapter/call-audio.py "${base#/}/call-audio.py" 0755
copy adapter/nfc.py "${base#/}/nfc.py" 0755
copy adapter/wifi.py "${base#/}/wifi.py" 0755
copy adapter/thermal/oneplus13-usbtemp-guard.py "${base#/}/thermal/oneplus13-usbtemp-guard.py" 0755
copy scripts/native-persistent-session.sh "${base#/}/session.sh" 0755
for f in start-ram-desktop.sh start-ram-mobile.sh desktop-watchdog.sh waydroid-container.sh \
         waydroid-render.sh start-native-fingerprint.sh wifi-recover.sh; do
    copy "scripts/$f" "${base#/}/$f" 0755
done
copy scripts/camera-stock/aps-ready.sh "${aps#/}/aps-ready.sh" 0755
for f in aps-burst-lab.sh aps-photo-lab.sh aps-photo-supervisor.py; do
    copy "scripts/camera-stock/$f" "${aps#/}/helpers/$f" 0755
done
tar -C "$stage" -cf - . | "$ssh" "set -euo pipefail
    t=\$(mktemp -d); tar -C \"\$t\" -xf -
    # Keep the replaced files once, beside the backups of other installs.
    keep=/root/op13-dev/before-user-session
    mkdir -p \"\$keep\"
    (cd \"\$t\" && find . -type f) | while read -r f; do
        [[ -f /\$f && ! -e \$keep/\$f ]] && install -D -m 0644 /\$f \$keep/\$f
        install -D -m \$(stat -c %a \"\$t/\$f\") -o root -g root \"\$t/\$f\" /\$f.new
        mv -f /\$f.new /\$f
    done
    rm -rf \"\$t\"
    # The camera package's checksums (checked at boot).
    cd $aps
    for f in aps-ready.sh helpers/aps-burst-lab.sh helpers/aps-photo-lab.sh helpers/aps-photo-supervisor.py; do
        s=\$(sha256sum \"\$f\")
        grep -q \"  \$f\$\" SHA256SUMS && sed -i \"s|^[0-9a-f]\\{64\\}  \$f\$|\$s|\" SHA256SUMS
    done
    sha256sum -c --quiet SHA256SUMS
    sync
    echo installed"
