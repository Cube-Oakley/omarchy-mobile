#!/bin/bash
# hires-seq.sh WORD... (phone, the harness app of camtest.sh): a photo per
# word, h with the 50 MP chip on (in bright light from the full readout,
# else APS's own upscale), p with it off: each photo's size and seconds from
# the shutter, then each stock job's failures, shots, APS crashes (segv) and
# plans the collector refused. The photos are copied to
# /tmp/camtest/seq-WORD.jpg and removed from the roll.
A=/root/op13-dev/as-shell.sh; Q=/tmp/camtest/shell.qml
i() { $A quickshell ipc -p $Q call camera "$@" 2>/dev/null; }
P=/root/Pictures/Camera; start=$(date +%s.%N)
ready() { for k in $(seq 80); do [[ "$(i state) $(i processing)" == preview*stock* ]] && break; sleep 0.25; done; }
shot() {
	local n=$(find $P -newermt @$start -name "*.jpg" | wc -l) t0=$(date +%s.%N)
	i capture >/dev/null
	for k in $(seq 250); do [ $(find $P -newermt @$start -name "*.jpg" | wc -l) -gt $n ] && break; sleep 0.1; done
	local f=$(ls -t $P/*.jpg | head -1)
	[ $(find $P -newermt @$start -name "*.jpg" | wc -l) -gt $n ] || f=
	[ -n "$f" ] && cp "$f" /tmp/camtest/seq-$1.jpg
	echo "$1 after $(python3 -c "print(round($(date +%s.%N)-$t0,1))") s: $(file -b "$f" 2>/dev/null | grep -o "precision 8, [0-9x]*") [$(i processing)]"
}
i hires false >/dev/null 2>&1
$A bash /tmp/camtest/camtest.sh start >/dev/null
for k in $(seq 120); do [[ "$(i state) $(i processing)" == preview*stock* ]] && break; sleep 0.5; done
for w in "$@"; do
	want=false; [[ $w == h* ]] && want=true
	[[ $(i hires $want) == $want ]] || true
	sleep 2; ready; shot $w; sleep 2
done
i hires false >/dev/null
bash /tmp/camtest/camtest.sh stop >/dev/null
find $P -newermt @$start -type f -delete
L=/run/cam-hal/data/local/omarchy-aps
for j in $(ls -td $L/app_photo_*[0-9a-f] | head -3); do echo "$(basename $j) failed=[$(cat $j/failed 2>/dev/null | tr "\n" " ")] captures=$(ls $j | grep -c "^capture-") segv=$(grep -c Segmentation $j/process.log 2>/dev/null) unsupported=$(ls -d $j*.raw 2>/dev/null | while read r; do cat $r/unsupported-plan 2>/dev/null; done | tr "\n" " ")"; done
