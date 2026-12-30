#!/bin/sh
# ModemManager as D-Bus activates it here (no systemd; NetworkManager and the
# shell activate it on demand), with a PATH and its log in /run.
export PATH=/usr/local/sbin:/usr/local/bin:/usr/bin
# Without the modem's data-dormancy reports, which woke the phone twice for
# each exchange over mobile data (mm-quiet.c).
quiet=/usr/local/lib/omarchy-mobile/oneplus13/mm-quiet.so
[ -f "$quiet" ] && export LD_PRELOAD=$quiet
exec /usr/bin/ModemManager "$@" >>/run/ModemManager.log 2>&1 </dev/null
