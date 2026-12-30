#!/bin/bash
# gpu-clients.sh [SECONDS] [CLIENTS]: GPU stability under several GL clients.
# Runs CLIENTS GStreamer GL mandelbrot clients at 1080p, each paced to 60 fps
# (one submit per frame, as real apps do), beside the desktop, and reports per
# client the frames shown, gaps over 0.2 s and the msm hangcheck count.
# Unpaced clients (sync=false) are not a stability test: they pile thousands
# of frames into one submit, which msm kills after 4 hangcheck periods
# (docs/hardware-support.md).
secs=${1:-60} clients=${2:-4}
export __EGL_VENDOR_LIBRARY_FILENAMES=/opt/oneplus13-mesa/share/glvnd/egl_vendor.d/50_mesa.json
export LD_LIBRARY_PATH=/opt/oneplus13-mesa/lib GBM_BACKENDS_PATH=/opt/oneplus13-mesa/lib/gbm
export XDG_RUNTIME_DIR=/run/user/0 GST_GL_WINDOW=surfaceless GST_GL_PLATFORM=egl
caps='video/x-raw(memory:GLMemory),width=1920,height=1080,framerate=60/1'
dir=$(mktemp -d)
h0=$(dmesg | grep -c 'hangcheck detected')
for i in $(seq "$clients"); do
    # identity prints a line per frame; each is stamped with the uptime.
    timeout "$secs" gst-launch-1.0 -v gltestsrc pattern=mandelbrot ! "$caps" ! gldownload ! \
        identity silent=false ! fakesink sync=true 2>&1 |
        grep --line-buffered 'last-message = chain' |
        while read -r _; do cut -d' ' -f1 /proc/uptime; done >"$dir/$i" &
done
wait
for i in $(seq "$clients"); do
    awk -v c="$i" '{ if (p && $1 - p > 0.2) g++; p = $1 }
        END { printf "client %s: %d frames, %d gaps over 0.2 s\n", c, NR, g }' "$dir/$i"
done
echo "hangcheck recoveries: $(( $(dmesg | grep -c 'hangcheck detected') - h0 ))"
rm -rf "$dir"
