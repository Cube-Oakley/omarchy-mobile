#!/bin/bash
# SSH over Wi-Fi beside USB's (scripts/native-arch-services.sh), for when
# the cable's link is down (October 21: USB failed with the camera on). Only
# while the phone's Wi-Fi address is in a subnet named in
# /etc/omarchy-mobile/ssh-wifi (one CIDR a line: trusted networks only;
# the file stays on the phone), on that address, and only for clients in the
# same subnet, with USB's rules: root by key only, no forwarding. On any
# other network, or off Wi-Fi, it is stopped.
# Installed as /etc/NetworkManager/dispatcher.d/56-oneplus13-ssh-wifi; run
# with "wlp1s0 up" by hand to apply a change of the file.
interface=${1:-} action=${2:-}
[[ $interface == wlp1s0 ]] || exit 0
case $action in up|down|pre-down|dhcp4-change|connectivity-change) ;; *) exit 0 ;; esac
pidfile=/run/sshd-oneplus13-wifi.pid
config=/run/sshd_config.oneplus13-wifi
allowed=/etc/omarchy-mobile/ssh-wifi

stop() {
    [[ -f $pidfile ]] && kill "$(cat "$pidfile")" 2>/dev/null
    rm -f "$pidfile"
}

address=$(ip -4 -o addr show dev wlp1s0 2>/dev/null | awk '{ sub(/\/.*/, "", $4); print $4; exit }')
# The listed subnet the address is in, if any.
subnet=
if [[ $action != down && $action != pre-down && -n $address && -r $allowed ]]; then
    subnet=$(python3 - "$address" "$allowed" <<'EOF'
import ipaddress, sys
address = ipaddress.ip_address(sys.argv[1])
for line in open(sys.argv[2]):
    try:
        network = ipaddress.ip_network(line.strip(), strict=True)
    except ValueError:
        continue
    if network.version == 4 and address in network:
        print(network)
        break
EOF
)
fi
if [[ -z $subnet ]]; then
    stop
    exit 0
fi
# Already there, on this address.
if [[ -f $pidfile ]] && kill -0 "$(cat "$pidfile")" 2>/dev/null &&
   grep -qx "ListenAddress $address" "$config" 2>/dev/null; then
    exit 0
fi
stop
sed -e "s/^ListenAddress .*/ListenAddress $address/" -e "s#^PidFile .*#PidFile $pidfile#" \
    -e "s#^AllowUsers .*#AllowUsers root@$subnet#" /etc/ssh/sshd_config.oneplus13 > "$config"
printf 'MaxAuthTries 3\nLoginGraceTime 20\n' >> "$config"
/usr/bin/sshd -t -f "$config" && /usr/bin/sshd -f "$config" -E /run/sshd-oneplus13-wifi.log
