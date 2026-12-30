#!/bin/bash
# Test only: every Mesa BO allocation in the shell through an open and a
# swipe home.
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
A=/root/op13-dev/as-desktop.sh
Q="qs ipc -p $session_home/.config/quickshell/omarchy-mobile/shell.qml call mobile"
P=$(pgrep -f "^quickshell -n -d -p $session_home/.config/quickshell/omarchy-mobile/shell.qml")
here=$(dirname "$(readlink -f "$0")")
lib=$(grep -oE "/[^ ]*libgallium[^ ]*" /proc/$P/maps | head -1)
base=$(awk '/libgallium/ && $3 == "00000000" {split($1, a, "-"); print a[1]; exit}' /proc/$P/maps)
off=$(nm "$lib" | awk '$3 == "_fd_bo_new" {print $1}')
addr=$(printf '%x' $((0x$base + 0x$off)))
"$here/tbp" $P $addr 9 > /tmp/alloc.txt 2>/tmp/alloc.err &
sleep 0.3
echo "open $(date +%s%3N)"; $A $Q openFromHome omarchy-mobile-webapp-x-com >/dev/null
sleep 4
echo "home $(date +%s%3N)"; $A $Q swipeHome >/dev/null
wait
cat /tmp/alloc.err; wc -l < /tmp/alloc.txt
