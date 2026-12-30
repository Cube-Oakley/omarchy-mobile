#!/bin/sh
# The always-on VPN (vpn.py auto): at each change of the phone's networks, up
# away from home and down on a home Wi-Fi. NetworkManager runs this as root,
# so it runs a root-owned copy of vpn.py, never the account's own. In the
# background: the dispatcher waits for its scripts, and a connect takes
# seconds. One run at a time, each from the state then; the VPN's own
# vpn-up and vpn-down change nothing.
# Installed as /etc/NetworkManager/dispatcher.d/55-omarchy-mobile-vpn, with
# vpn.py as /usr/local/lib/omarchy-mobile/omarchy-mobile-vpn (root, 0755).
case $2 in
    up|down|connectivity-change) ;;
    *) exit 0 ;;
esac
vpn=/usr/local/lib/omarchy-mobile/omarchy-mobile-vpn
[ -x "$vpn" ] || exit 0
setsid -f flock -w 300 /run/omarchy-mobile-vpn.lock timeout 240 "$vpn" auto "$2 ${1:-}" \
    >>/run/omarchy-mobile-vpn.log 2>&1 </dev/null
