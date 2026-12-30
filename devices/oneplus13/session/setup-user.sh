#!/bin/bash
# setup-user.sh prepare|switch|rollback (as root on the OnePlus 13): the
# desktop's own account, mobile (devices/oneplus13/docs/user-session.md).
#   prepare   the account (uid 1001, groups for the seat, display, audio,
#             input and wheel; password locked), the old default account
#             alarm locked and renamed android-system (uid 1000 stays
#             Android's system uid), root's desktop data copied into
#             /home/mobile (root's copies stay as a backup), and the device
#             adapters there replaced with root-entry.sh (pkexec and
#             oneplus13-root). Nothing switches: run again to refresh
#             (before the switch only; after it, prepare --force).
#   switch    /etc/omarchy-mobile/session names mobile; the next boot starts
#             the desktop as mobile.
#   adapters  only the device adapters again (after root-entry.sh changes).
#   rollback  remove that file; the next boot starts root's desktop again.
# Install oneplus13-root, the rules and the scripts first (session/install.sh).
set -euo pipefail
user=${OP13_USER:-mobile} uid=1001
if [[ ! $user =~ ^[a-z_][a-z0-9_-]{0,30}$ || $user == root || $user == alarm || $user == android-system ]]; then
    echo "Choose an unprivileged OP13_USER for the desktop" >&2
    exit 2
fi
home=/home/$user
base=/usr/local/lib/omarchy-mobile/oneplus13
case ${1:-} in
    prepare)
        if id "$user" >/dev/null 2>&1 && [[ $(id -u "$user") != "$uid" || $(getent passwd "$user" | cut -d: -f6) != "$home" ]]; then
            echo "Refusing to repurpose an existing account with a different UID or home" >&2
            exit 1
        fi
        # After the switch the account's files are the live ones: copying
        # root's (older) over them would undo the owner's changes.
        if [[ -f /etc/omarchy-mobile/session && ${2:-} != --force ]]; then
            echo "the desktop already runs as $user: prepare would copy root's older files over its own (--force to do it anyway)" >&2
            exit 1
        fi
        ;;
    switch)
        [[ $(id -u "$user") == "$uid" && -d $home/.config/omarchy-mobile ]] || { echo 'prepare first' >&2; exit 1; }
        [[ -x /usr/local/sbin/oneplus13-root && -f /etc/polkit-1/rules.d/50-omarchy-mobile.rules ]] ||
            { echo 'install the root entry point and rules first' >&2; exit 1; }
        mkdir -p /etc/omarchy-mobile
        printf 'user=%s\n' "$user" >/etc/omarchy-mobile/session
        sync
        echo "The next boot starts the desktop as $user (rollback: $0 rollback)"
        exit 0
        ;;
    adapters) ;;	# below: only the device adapters again
    rollback)
        rm -f /etc/omarchy-mobile/session
        sync
        echo "The next boot starts root's desktop"
        exit 0
        ;;
    *) echo "Usage: $0 prepare [--force]|adapters|switch|rollback" >&2; exit 2 ;;
esac

if [[ $1 == adapters ]]; then
    id "$user" >/dev/null
else
# The account.
groups=wheel,video,render,audio,input,seat,lp,uucp,network
if ! id "$user" >/dev/null 2>&1; then
    useradd -u "$uid" -U -m -k /dev/null -c "Mobile user" -s /bin/bash -G "$groups" "$user"
else
    usermod -a -G "$groups" "$user"
fi
passwd -l "$user" >/dev/null
# Arch Linux ARM's default account (a known password): locked, no shell, no
# home, renamed. Its uid 1000 is Android's system uid, which the fingerprint
# service's Android programs use; no person may get it.
if id alarm >/dev/null 2>&1; then
    usermod -L -s /usr/bin/nologin alarm
    usermod -l android-system -d / alarm
    groupmod -n android-system alarm 2>/dev/null || true
fi

# Root's desktop data. Android's files (Waydroid's data) keep their owners:
# the container sees them under its own uids.
install -d -o "$user" -g "$user" -m 0700 "$home"
for dir in .config .local .cache Pictures; do
    [[ -e /root/$dir ]] || continue
    rsync -aHX --info=stats0 --exclude=.local/share/waydroid "/root/$dir" "$home/"
done
chown -R "$user:$user" "$home/.config" "$home/.local" "$home/.cache" "$home/Pictures" 2>/dev/null || true
if [[ -d /root/.local/share/waydroid ]]; then
    rsync -aHX --info=stats0 /root/.local/share/waydroid "$home/.local/share/"
    chown "$user:$user" "$home/.local/share/waydroid"
fi
for dir in Videos Music Documents Downloads; do install -d -o "$user" -g "$user" "$home/$dir"; done
# Paths inside the copied files that named root's home: settings, Android
# apps' launcher entries (their icons), the voices' venvs (pip's shebang).
grep -rlIZ --exclude-dir=waydroid --exclude-dir=__pycache__ -e '/root/' \
        "$home/.config" "$home/.local/state" "$home/.local/share" 2>/dev/null |
    xargs -0 -r sed -i "s#/root/#$home/#g"

fi

# The device adapters: root's programs through pkexec (root-entry.sh).
adapters=$home/.config/omarchy-mobile
for name in suspend reboot display-hook call-audio nfc ble-wake wifi vpn-tunnel; do
    rm -f "$adapters/$name"
    install -o "$user" -g "$user" -m 0755 "$base/root-entry.sh" "$adapters/$name"
done
install -o "$user" -g "$user" -m 0755 "$base/desktop-prepare.sh" "$adapters/session-prepare"
sync
[[ $1 == adapters ]] && echo "Adapters installed for $user" || echo "Prepared $user ($home); switch with: $0 switch"
