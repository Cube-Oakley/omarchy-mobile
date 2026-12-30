#!/bin/sh
# sudo with the lock screen's PIN or password on the OnePlus 13, from the
# host over the phone's root SSH:
#
#   sh devices/oneplus13/session/install-lock-sudo.sh
#
# sudo itself is Arch's package (pacman -U of the mirror's file, as the
# phone's database has it). Installs lock-secret-auth (the Pixel's), the
# sudoers drop-in (its prompt) and /etc/pam.d/sudo, after checking them
# (visudo, python3, the session account's password field locked: Arch's
# pam_unix takes an empty one, and PAM falls through to it after a wrong
# PIN). The previous files are kept in /root/*.before-lock. Root SSH stays
# the way back.
set -eu
dev=$(cd "$(dirname "$0")/.." && pwd)
ssh=${SSH:-$dev/out/native-probe17/arch-session/ssh}
"$ssh" 'cat > /root/lock-secret-auth.new' < "$dev/../pixel7pro/session/lock-secret-auth.py"
"$ssh" 'cat > /root/pam-sudo.new' < "$dev/session/pam-sudo"
"$ssh" 'cat > /root/sudoers.new' < "$dev/session/sudoers"
"$ssh" 'set -e
command -v sudo >/dev/null || { echo "sudo is not installed" >&2; exit 1; }
user=$(sed -n "s/^user=//p" /etc/omarchy-mobile/session)
[ -n "$user" ] || { echo "no session user" >&2; exit 1; }
field=$(getent shadow "$user" | cut -d: -f2)
case $field in
    "!"*|"*"*) ;;
    *) echo "$user has a usable or empty password; lock it first (passwd -l $user)" >&2; exit 1 ;;
esac
python3 -m py_compile /root/lock-secret-auth.new
visudo -cf /root/sudoers.new >/dev/null
keep() { [ ! -e "$1" ] || [ -e "$2" ] || cp -a "$1" "$2"; }
keep /etc/pam.d/sudo /root/pam-sudo.before-lock
keep /etc/sudoers.d/omarchy-mobile /root/sudoers.before-lock
install -d -m 0755 /usr/local/lib/omarchy-mobile
install -o root -g root -m 0755 /root/lock-secret-auth.new /usr/local/lib/omarchy-mobile/lock-secret-auth
install -o root -g root -m 0440 /root/sudoers.new /etc/sudoers.d/omarchy-mobile.new
mv /etc/sudoers.d/omarchy-mobile.new /etc/sudoers.d/omarchy-mobile
install -o root -g root -m 0644 /root/pam-sudo.new /etc/pam.d/sudo.new
mv /etc/pam.d/sudo.new /etc/pam.d/sudo
sync
echo "installed; try: sudo -k; sudo true (as $user, in a terminal)"'
echo "To undo: put /root/pam-sudo.before-lock back as /etc/pam.d/sudo."
