#!/bin/sh
# as-desktop.sh COMMAND ARGS... (on the phone, as root): COMMAND as the
# desktop shell's account (or root before creating one) with
# the shell's environment: its Mesa, QML import path, Wayland display,
# runtime directory. The UI tests' way into the desktop.
shell=$(pgrep -f '^(/usr/bin/)?quickshell -n -d -p /[^ ]*/\.config/quickshell/omarchy-mobile/shell\.qml$' | head -1)
[ -n "$shell" ] || { echo "no desktop shell" >&2; exit 1; }
uid=$(stat -c %u /proc/"$shell")
gid=$(stat -c %g /proc/"$shell")
set -- env -i $(tr '\0' '\n' < /proc/"$shell"/environ | grep -E '^[A-Za-z_][A-Za-z0-9_]*=' | grep -vE '^(PWD|OLDPWD|SHLVL|_)=') "$@"
[ "$uid" = 0 ] && exec "$@"
exec setpriv --reuid="$uid" --regid="$gid" --init-groups "$@"
