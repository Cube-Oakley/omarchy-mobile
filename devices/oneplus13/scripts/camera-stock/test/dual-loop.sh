#!/bin/bash
# dual-loop.sh N SECONDS (phone, the harness app of camtest.sh): N dual-view
# recordings (split, then pip, in turn) of SECONDS each, the kernel's Iris
# messages after each.
A=/root/op13-dev/as-shell.sh
i() { $A quickshell ipc -p /tmp/camtest/shell.qml call camera "$@" 2>/dev/null; }
P=/root/Pictures/Camera
start=$(date +%s.%N)
$A bash /tmp/camtest/camtest.sh start >/dev/null
for k in $(seq 120); do case "$(i state)" in preview*) break;; esac; sleep 0.5; done
i dual split >/dev/null; sleep 5
for n in $(seq $1); do
	layout=split; (( n % 2 )) || layout=pip
	i dual $layout >/dev/null; sleep 2
	for k in $(seq 40); do case "$(i state)" in preview*) break;; esac; sleep 0.25; done
	t0=$(date +%s.%N); i shutter >/dev/null; sleep $2; i shutter >/dev/null
	for k in $(seq 60); do f=$(find $P -newermt @$t0 -name "*.mp4" | head -1); [ -n "$f" ] && [ -s "$f" ] && break; sleep 0.25; done
	sleep 1
	echo "$n $layout: $(basename "$f" 2>/dev/null) $(stat -c %s "$f" 2>/dev/null) bytes; iris: $(dmesg | awk -v m=$mark '{t=$2; gsub(/[\[\]]/,"",$1); } 1' | grep -c "qcom-iris") msgs"
	rm -f "$f"
done
i dual off >/dev/null
bash /tmp/camtest/camtest.sh stop >/dev/null
find $P -newermt @$start -type f -delete
dmesg | grep "qcom-iris" | tail -10
