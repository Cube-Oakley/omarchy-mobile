#!/bin/sh
# IPv6 stays off mobile data while a Wi-Fi (or other link) without IPv6 is
# the phone's network, as on Android, where apps use the default network's
# addresses only. A home Wi-Fi with IPv4 alone left mobile data's IPv6 route
# the only one, so every dual-stack site (Reddit's images and videos, Google,
# Cloudflare) went over the cellular radio on Wi-Fi: 116 MB of 130 in an
# hour (October 20), at the plan's and the battery's cost, and nothing at all
# once the carrier sent its data to a "resume your plan" page. An
# unreachable IPv6 default between the two (Wi-Fi's 600, mobile's 700) fails
# those connections at once, so they go over IPv4 on the Wi-Fi; a Wi-Fi with
# its own IPv6 route still wins over it, and a socket bound to the mobile
# interface (MMS) still gets mobile's route.
# Installed as /etc/NetworkManager/dispatcher.d/56-omarchy-mobile-ipv6.
case $2 in
    up|down|dhcp4-change|dhcp6-change|connectivity-change|reapply) ;;
    *) exit 0 ;;
esac
mobile='^(rmnet|qmapmux|wwan|ccmni)'
# The IPv4 network in use: the default route with the lowest metric.
primary=$(ip -4 route show default | awk '{
    dev = ""; metric = 0
    for (i = 1; i < NF; i++) { if ($i == "dev") dev = $(i + 1); if ($i == "metric") metric = $(i + 1) }
    if (dev != "" && (best == "" || metric + 0 < low)) { best = dev; low = metric + 0 }
} END { print best }')
# An IPv6 default of its own on a link that is not mobile data.
own6=$(ip -6 route show default | awk '$1 == "default" && $2 == "via" {
    for (i = 1; i < NF; i++) if ($i == "dev") print $(i + 1)
}' | grep -Ev "$mobile" | head -n 1)
if [ -n "$primary" ] && ! printf '%s\n' "$primary" | grep -Eq "$mobile" && [ -z "$own6" ]; then
    ip -6 route replace unreachable default metric 650 proto static
else
    ip -6 route del unreachable default metric 650 2>/dev/null
fi
exit 0
