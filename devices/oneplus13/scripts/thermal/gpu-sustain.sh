#!/bin/bash
# gpu-sustain.sh SECONDS: GStreamer GL mandelbrot at 4K with readback (GPU
# bound) for SECONDS, logging GPU clock and limit, GPU and skin temperature,
# battery and the skin guard every 10 s.
secs=${1:-300}
log=/var/log/oneplus13/gpu-sustain.log
export __EGL_VENDOR_LIBRARY_FILENAMES=/opt/oneplus13-mesa/share/glvnd/egl_vendor.d/50_mesa.json
export LD_LIBRARY_PATH=/opt/oneplus13-mesa/lib GBM_BACKENDS_PATH=/opt/oneplus13-mesa/lib/gbm
export XDG_RUNTIME_DIR=/run/user/0 GST_GL_WINDOW=surfaceless GST_GL_PLATFORM=egl
iio() { for l in /sys/bus/iio/devices/iio:device*/in_temp*_label; do [ "$(cat $l)" = "$1" ] && echo $(( $(cat ${l%_label}_input) / 100 )); done; }
gpu_t() { m=0; for z in /sys/class/thermal/thermal_zone*; do case $(cat $z/type) in gpuss*) t=$(cat $z/temp); [ $t -gt $m ] && m=$t;; esac; done; echo $((m / 100)); }
G=/sys/class/devfreq/3d00000.gpu
: >$log
timeout "$secs" gst-launch-1.0 -q gltestsrc pattern=mandelbrot ! \
    'video/x-raw(memory:GLMemory),width=3840,height=2160,framerate=1000/1' ! \
    gldownload ! fakesink sync=false >/tmp/gpu-sustain-gst.log 2>&1 &
gst=$!
while kill -0 $gst 2>/dev/null; do
    echo "$(cut -d' ' -f1 /proc/uptime) gpu=$(( $(cat $G/cur_freq) / 1000000 ))/$(( $(cat $G/max_freq) / 1000000 )) gpu_t=$(gpu_t) skin=$(iio pm8550_skin_therm) bat=$(cat /sys/class/power_supply/qcom-battmgr-bat/temp) uA=$(cat /sys/class/power_supply/qcom-battmgr-bat/current_now) guard=$(tail -1 /run/oneplus13-skin-guard.log | cut -c1-70)" >>$log
    sync -f $log
    sleep 10
done
wait $gst; echo "done rc=$? $(cut -d' ' -f1 /proc/uptime) $(tail -2 /tmp/gpu-sustain-gst.log | tr '\n' ' ')" >>$log
sync -f $log
