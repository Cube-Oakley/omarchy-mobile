#!/bin/sh
# The hotspot's way out: masquerade the hotspot's clients (NetworkManager's
# shared network, 10.42.0.0/24 by default) onto mobile data. The kernel has
# no nf_tables and Arch's iptables is the nf_tables one, so NetworkManager's
# firewall is off (NetworkManager-oneplus13.conf) and this adds the rules with
# legacy iptables while the hotspot is up; NetworkManager itself enables
# forwarding on the hotspot and mobile data interfaces. The NAT modules
# (kernel/hotspot.config) live in the private module tree and load only for
# the hotspot; with it down the tables go, so no packet is tracked.
# Installed as /etc/NetworkManager/dispatcher.d/52-oneplus13-hotspot; the
# hotspot is the connection omarchy-mobile-hotspot makes.
[ "$CONNECTION_ID" = omarchy-hotspot ] || exit 0
modules=/opt/oneplus13-audio/root
subnet=$(printf '%s' "${IP4_ADDRESS_0%% *}" | sed -n 's#^\([0-9.]*\)\.[0-9]*/24$#\1.0/24#p')
[ -n "$subnet" ] || subnet=10.42.0.0/24
nat="POSTROUTING -s $subnet ! -d $subnet -j MASQUERADE"
# Mobile data's MTU (1472 on rmnet) is below Wi-Fi's 1500: clamp new TCP
# connections to the path, or large downloads stall on dropped segments.
mss="FORWARD -s $subnet -p tcp --tcp-flags SYN,RST SYN -j TCPMSS --clamp-mss-to-pmtu"
mss_back="FORWARD -d $subnet -p tcp --tcp-flags SYN,RST SYN -j TCPMSS --clamp-mss-to-pmtu"
case "$2" in
    up)
        for m in iptable_nat iptable_mangle xt_MASQUERADE xt_TCPMSS xt_tcpudp; do
            modprobe -d "$modules" "$m" || exit 1
        done
        iptables-legacy -t nat -C $nat 2>/dev/null || iptables-legacy -t nat -A $nat
        iptables-legacy -t mangle -C $mss 2>/dev/null || iptables-legacy -t mangle -A $mss
        iptables-legacy -t mangle -C $mss_back 2>/dev/null || iptables-legacy -t mangle -A $mss_back
        ;;
    down|pre-down)
        [ -d /sys/module/iptable_nat ] || exit 0
        while iptables-legacy -t nat -C $nat 2>/dev/null; do
            iptables-legacy -t nat -D $nat
        done
        for rule in "$mss" "$mss_back"; do
            while iptables-legacy -t mangle -C $rule 2>/dev/null; do
                iptables-legacy -t mangle -D $rule
            done
        done
        # Unloading a table drops its hooks (and conntrack's) unless
        # something else still has rules in it.
        for table in nat mangle; do
            iptables-legacy -t $table -S | grep -q '^-A' || rmmod iptable_$table 2>/dev/null
        done
        ;;
esac
exit 0
