#!/bin/bash
# usb-sleep-test.sh soft|unplug [SECONDS [ambient]]: does USB come back after a suspend
# with the controller bound and no host (the shell's own sleeps, unplugged)?
# October 18: after one such sleep a replug got no answer (the laptop:
# "device not accepting address, error -71") until a forced restart. The other
# sleep tests unbind dwc3-qcom first and rebind it after, so they never ran
# this path.
#   soft    the cable stays in; the gadget soft-disconnects for the sleep
#   unplug  start it over USB, pull the cable; it sleeps 10 s after the cable
#           is out, then waits (10 minutes) for the cable to come back
# ambient sleeps under the always-on clock with minute ticks, as the shell's
# own loop does (the failed sleep's way; the panel stays powered through it).
# Logs the controller's registers (debugfs regdump), its link state and the
# USB GDSCs' idle time (did genpd cut them?) before and after, then waits 30 s
# for the gadget to be configured again; if it is not, rebinds dwc3-qcom
# (which the other tests show brings USB back) and logs that too. Run
# detached (setsid nohup ... &), as root.
mode=${1:-soft} secs=${2:-30} screen=${3:-off}
log=/var/log/oneplus13/usb-sleep-$mode-$screen-$(date +%m%d-%H%M%S).log
U=/sys/class/udc/a600000.usb
DBG=/proc/1/root/sys/kernel/debug
REGS='^(GCTL|GSTS|GUSB2PHYCFG\(0\)|DCFG|DCTL|DEVTEN|DSTS|GEVNTCOUNT\(0\)) '
mkdir -p /var/log/oneplus13
say() { echo "$(date +%T) $*" >>"$log"; sync -f "$log"; }
regs() { grep -E "$REGS" $DBG/usb/a600000.usb/regdump | awk '{printf "%s=%s ", $1, $3}'; }
gdsc() { for g in gcc_usb30_prim_gdsc gcc_usb3_phy_gdsc; do printf '%s %s idle=%s ' $g "$(cat $DBG/pm_genpd/$g/current_state)" "$(cat $DBG/pm_genpd/$g/total_idle_time)"; done; }
# The USB PHY's 1.2 V rail (L3G, shared with the DSI and UFS PHYs and the
# CSIPHYs): stock holds it in HPM while awake; here its mode follows the
# consumers' load votes, and the PHY driver votes none.
l3g() {
    local r
    for r in /sys/class/regulator/regulator.*; do
        [[ $(cat $r/name) == vreg_l3g_1p2 ]] && { echo "$(cat $r/opmode) $(cat $r/requested_microamps)uA"; return; }
    done
}
panel() { local P=/sys/module/panel_oneplus_aa569/parameters; echo "$(cat $P/ambient 2>/dev/null)/$(cat $P/ambient_hold 2>/dev/null)"; }
state() { echo "udc=$(cat $U/state) link=$(cat $DBG/usb/a600000.usb/link_state 2>/dev/null) vbus=$(cat /sys/class/power_supply/qcom-battmgr-usb/online) l3g=$(l3g) ambient/hold=$(panel)"; }
# Polls every half second for N seconds; logs each change of the link state.
configured() {
    local last= now
    for _ in $(seq $(($1 * 2))); do
        now="$(cat $U/state) $(cat $DBG/usb/a600000.usb/link_state 2>/dev/null)"
        [[ $now != "$last" ]] && say "  now: $now; $(regs)"
        last=$now
        [[ $(cat $U/state) == configured ]] && return 0
        sleep 0.5
    done
    return 1
}
usb_address() {
    ip link set usb0 up 2>/dev/null
    ip addr show usb0 2>/dev/null | grep -q 10.77.13.1 || ip addr add 10.77.13.1/30 dev usb0 2>/dev/null
}
say "start: $mode, $secs s; $(state)"
say "  regs: $(regs)"
say "  gdsc: $(gdsc)"
if [[ $mode == unplug ]]; then
    for _ in $(seq 600); do
        [[ $(cat /sys/class/power_supply/qcom-battmgr-usb/online) == 0 ]] && break
        sleep 1
    done
    say "unplugged: $(state)"
    say "  regs: $(regs)"
    sleep 10
    say "unplugged 10 s: $(state)"
else
    echo disconnect >$U/soft_connect
    sleep 3
    say "soft-disconnected: $(state)"
fi
say "  regs: $(regs)"
# As the shell does: the desktop's account (session-user.sh) runs its display
# helper and its suspend adapter (through pkexec, which clears the
# environment: the charger is allowed through the file, for this test only).
source /usr/local/lib/omarchy-mobile/oneplus13/session-user.sh
"${as_user[@]}" "$session_home/.local/bin/omarchy-mobile-display" $screen >/dev/null 2>&1
sleep 5
say "screen $(cat $session_runtime/omarchy-mobile/screen 2>/dev/null): $(state)"
mark=$(dmesg | tail -1 | sed -E 's/^\[ *([0-9]+\.[0-9]+)\].*/\1/')
tick=; [[ $screen == ambient ]] && tick=$session_runtime/omarchy-mobile-minute-tick
touch /run/oneplus13-suspend-allow-charging
result=$("${as_user[@]}" OMARCHY_MOBILE_MINUTE_TICK=$tick \
    "$session_home/.config/omarchy-mobile/suspend" --keep-dark --wake-after "$secs" 2>&1)
rm -f /run/oneplus13-suspend-allow-charging
say "adapter ($session_user): $result"
say "resumed: $(state)"
say "  regs: $(regs)"
say "  gdsc: $(gdsc)"
dmesg | awk -v u="$mark" 'match($0, /^\[ *[0-9]+\.[0-9]+\]/) { if (substr($0, 2, RLENGTH - 2) + 0 > u) print }' |
    grep -iE 'usb|dwc3|udc|gadget|phy|repeater|PM: suspend' | head -30 | sed 's/^/  kernel: /' >>"$log"
if [[ $mode == unplug ]]; then
    for _ in $(seq 600); do
        [[ $(cat /sys/class/power_supply/qcom-battmgr-usb/online) == 1 ]] && break
        sleep 1
    done
    say "plugged again: $(state)"
else
    echo connect >$U/soft_connect
    say "soft-connected: $(state)"
fi
if configured 30; then
    usb_address
    say "USB came back: $(state)"
    say "  regs: $(regs)"
else
    say "USB did not come back in 30 s: $(state)"
    say "  regs: $(regs)"
    dmesg | awk -v u="$mark" 'match($0, /^\[ *[0-9]+\.[0-9]+\]/) { if (substr($0, 2, RLENGTH - 2) + 0 > u) print }' |
        grep -iE 'usb|dwc3|udc|gadget|phy|repeater' | tail -15 | sed 's/^/  kernel: /' >>"$log"
    echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/unbind
    sleep 2
    echo a600000.usb >/sys/bus/platform/drivers/dwc3-qcom/bind
    configured 30 && usb_address
    say "after rebinding dwc3-qcom: $(state)"
fi
say "done"
