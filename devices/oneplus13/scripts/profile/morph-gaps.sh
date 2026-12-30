#!/bin/bash
# Test only: profile an action N times; for each motion gap over 14 ms, what
# the shell's threads did in it (user leaf frames).
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
A=/root/op13-dev/as-desktop.sh
Q="qs ipc -p $session_home/.config/quickshell/omarchy-mobile/shell.qml call mobile"
here=$(dirname "$(readlink -f "$0")")
P=$(pgrep -f "^quickshell -n -d -p $session_home/.config/quickshell/omarchy-mobile/shell.qml")
for i in $(seq 1 ${2:-3}); do
  for act in open home; do
    "$here/tsamp" $P 2.4 2000 > /tmp/gp-$act-$i.txt 2>/dev/null &
    sleep 0.1
    if [ $act = open ]; then $A $Q openFromHome omarchy-mobile-webapp-x-com >/dev/null; else $A $Q swipeHome >/dev/null; fi
    wait
    $A $Q frameStats > /tmp/gp-$act-$i.frames
    $A $Q frameStart > /tmp/gp-$act-$i.start
    sleep 2
  done
done
