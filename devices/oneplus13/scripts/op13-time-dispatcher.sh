#!/bin/sh
# Network time when Wi-Fi or mobile data comes up, at most every six hours
# (scripts/op13-time.py keeps the clock and the RTC anchor the next boot
# restores from). In the background: the dispatcher waits for its scripts.
# Installed as /etc/NetworkManager/dispatcher.d/54-oneplus13-time.
[ "$2" = up ] || exit 0
case $1 in
    qmapmux*) ;;
    *) [ -d "/sys/class/net/$1/wireless" ] || exit 0 ;;
esac
setsid -f timeout 30 /usr/local/lib/omarchy-mobile/oneplus13/op13-time.py sync --due \
    >>/run/oneplus13-time.log 2>&1 </dev/null
