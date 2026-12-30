#!/bin/bash
# known-places-test.sh (on the phone, as root, on the cable, screen off, on
# the home network HOME_CON): Settings' Wi-Fi switches end to end, through
# the desktop account's path (omarchy-mobile-wifi, pkexec, wifi.py).
#  1. Radio off: parked at once ("off"); the lit screen leaves it; radio on
#     boots the chip and joins.
#  2. Known places on, nothing learned: off the network (its autoconnect
#     paused) the chip parks "away"; the lit screen leaves it parked; no
#     timed look is due.
#  3. The home tower learned: a sleep entry looks (the tower is known) and
#     joins; then the lit screen path too.
#  4. Private scanning on and off: the drop-in and NetworkManager's config.
# Everything is put back (switches off, places forgotten). Log:
# /var/log/oneplus13/known-places-*.log.
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh || exit 1
set -uo pipefail
: "${HOME_CON:?Set HOME_CON to the saved Wi-Fi connection to test}"
export HOME_CON
log=/var/log/oneplus13/known-places-$(date +%m%d-%H%M%S).log
base=/usr/local/lib/omarchy-mobile/oneplus13
run_desktop() { /root/op13-dev/as-desktop.sh "$@"; }
wifi() { run_desktop "$session_home/.local/bin/omarchy-mobile-wifi" "$@"; }
say() { echo "$(date +%T) $*" | tee -a "$log"; }
state() { say "  active='$(nmcli -g NAME connection show --active | grep -v -e Mobile -e waydroid | tr '\n' ' ')' park=$(cat /sys/module/ath12k/parameters/peach_park) record='$(cat /run/oneplus13-wifi-parked 2>/dev/null)' nm=$(nmcli -g GENERAL.STATE device show wlp1s0) radio=$(nmcli radio wifi)"; }
py() { python3 -c "import sys; sys.path.insert(0, '$base'); import suspend; $1"; }
joined() {  # on the home network itself (the hotspot is "connected" too)
    for _ in $(seq 1 ${1:-30}); do
        [[ $(nmcli -g GENERAL.STATE,GENERAL.CONNECTION device show wlp1s0 | tr '\n' ' ') == "100 (connected) $HOME_CON " ]] && return 0
        sleep 1
    done
    return 1
}
cleanup() {
    nmcli connection modify "$HOME_CON" connection.autoconnect yes
    wifi device-set <<<'{"args": ["known-places", "off"]}' >/dev/null
    wifi device-set <<<'{"args": ["forget-places"]}' >/dev/null
    wifi device-set <<<'{"args": ["scan-privacy", "off"]}' >/dev/null
    [[ $(cat /sys/module/ath12k/parameters/peach_park) == Y ]] && wifi radio <<<'{"enabled": true}' >/dev/null
    nmcli radio wifi on
    nmcli device set wlp1s0 autoconnect yes
    # By name: "nmcli device connect" takes any profile for the device, the
    # hotspot's too when the home network is not in a scan yet (October 21).
    nmcli connection down omarchy-hotspot >/dev/null 2>&1
    nmcli --wait 40 connection up "$HOME_CON" >/dev/null
    joined 30 && say "cleanup: back on $HOME_CON" || say "cleanup: NOT back on a network"
    sync
}
trap cleanup EXIT

say "1. radio off and on"
say "  off: $(wifi radio <<<'{"enabled": false}')"
state
say "  lit screen: $($base/suspend.py --wifi-back)"
state
t=$(date +%s.%N)
say "  on: $(wifi radio <<<'{"enabled": true}')"
joined 30 && say "  joined in $(awk "BEGIN{printf \"%.1f\", $(date +%s.%N) - $t}") s" || say "  NOT joined"
state

say "2. known places on, nothing learned, off the network"
wifi device-set <<<'{"args": ["forget-places"]}' >/dev/null
# Off the network the way leaving it is: no user disconnect (NetworkManager
# blocks a network the user disconnected from joining by itself again).
nmcli connection modify "$HOME_CON" connection.autoconnect no
nmcli radio wifi off; nmcli radio wifi on
say "  switch: $(wifi device-set <<<'{"args": ["known-places", "on"]}')"
sleep 3
py "suspend.WIFI_OFF_NETWORK.write_text(f'{__import__(\"time\").time() - 300}\n'); print(suspend.park_wifi('none'))" | sed 's/^/  park: /' | tee -a "$log"
state
say "  lit screen: $($base/suspend.py --wifi-back)"
state
say "  timed look due: $(py 'print(suspend.wifi_look_due(now=10**12))'), place look due: $(py 'print(suspend.place_look_due())')"

say "3. the home tower learned: a sleep entry looks and joins"
nmcli connection modify "$HOME_CON" connection.autoconnect yes
rm -f /run/oneplus13-wifi-place-look  # a look at this tower in an earlier run
py "print(suspend.learn_place(__import__('os').environ['HOME_CON'], suspend.serving_sites()), sorted(suspend.known_sites()))" | sed 's/^/  learned: /' | tee -a "$log"
say "  device: $(wifi device)"
say "  sleep: $(OP13_SUSPEND_ALLOW_CHARGING=1 $base/suspend.py --keep-dark --wake-after 40)"
state
say "  same tower again within 30 min: $(py 'print(suspend.place_look_due())')"
say "  lit screen while on the network: $($base/suspend.py --wifi-back)"

say "4. private scanning"
say "  on: $(wifi device-set <<<'{"args": ["scan-privacy", "on"]}')"
say "  config: $(NetworkManager --print-config 2>/dev/null | grep scan-rand)"
say "  off: $(wifi device-set <<<'{"args": ["scan-privacy", "off"]}')"
say "  config: $(NetworkManager --print-config 2>/dev/null | grep scan-rand)"
say done
