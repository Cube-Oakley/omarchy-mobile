#!/bin/bash
# viz-rate.sh PATTERN: VizCompositorThread wakeups/s of the browser process matching PATTERN
P=$(pgrep -f "^/opt/omarchy-webengine/bin/omarchy-mobile-browser.*$1" | head -1)
for t in /proc/$P/task/*; do
  [ "$(cat $t/comm)" = VizCompositorTh ] || continue
  a=$(grep -h ctxt $t/status | awk '{s+=$2} END {print s}'); sleep 3
  b=$(grep -h ctxt $t/status | awk '{s+=$2} END {print s}'); echo "viz $(( (b - a) / 3 ))/s"
done
