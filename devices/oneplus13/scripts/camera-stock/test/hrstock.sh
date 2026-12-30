#!/bin/bash
# hrstock.sh TAG [ENV=VALUE...] (phone): stock's Hi-Res session as traced on
# October 18 (docs/camera-algorithms.md, "Stock's Hi-Res session, traced"):
# camera 2 itself, stock's stream order (CAM_STOCK_LAYOUT), stock's preview
# vendor tags from /root/op13-dev/stock-hires-preview.tags (made from a
# stock dump with scripts/camera-stock/stock-trace/request-tags.py; stock's
# data, kept off git) and three full-size RAW16 requests with stock's shot
# tags. The RAW16 goes to /run/cam-hal/data/vendor/camera/hires-TAG.raw16;
# the provider is restarted after it; prints the client's lines and the OEM
# layer's errors. Needs cam-client (out/cam-client) at
# /root/op13-dev/cam-client-hires.
tag=$1; shift
mkdir -p /tmp/camtest
L=/run/cam-hal/data/local/omarchy-aps
cp /root/op13-dev/cam-client-hires $L/cam-client-hires
pid=$(cat /run/cam-hal-logs/lab.pid)
n=$(wc -l < /run/cam-hal-logs/provider.log)
env ENTER_KEEP="CAM_TAGS CAM_MODE CAM_PHYSICAL CAM_STOCK_LAYOUT CAM_PREVIEW_TAGS CAM_CAPTURE_TAGS CAM_CAPTURE CAM_HIRES_YUV CAM_PREVIEW_STREAMS" \
    CAM_TAGS="com.oplus.is.sdk.camera.package=1" CAM_STOCK_LAYOUT=1 \
    CAM_PREVIEW_TAGS="$(cat /root/op13-dev/stock-hires-preview.tags)" \
    CAM_CAPTURE_TAGS="com.oplus.MFSRFrameNum=3,com.oplus.capture.request.num.list=3:0,com.oplus.supernight.mode=0,com.oplus.night.offline.r2y=0,com.oplus.burst.capture.type=0,org.quic.camera.CustomNoiseReduction.CustomNoiseReduction=102" \
    CAM_CAPTURE=3 ENTER_LIBS=/vendor/lib64:/system/lib64 \
    ENTER_PRELOAD="/system/lib64/omarchy-android-shim.so /system/lib64/omarchy-android-cxx-shim.so" ENTER_UID=1047 ENTER_GID=1006 "$@" \
    timeout 60 nsenter -t $pid -m -p -r -w -- /opt/oneplus13-camera-stock/bin/enter-android /run/cam-hal \
    /data/local/omarchy-aps/cam-client-hires hires ${CAM_INDEX:-2} 8 /data/vendor/camera/hires-$tag.raw16 > /tmp/camtest/hrprobe-$tag.log 2>&1
echo "$tag rc $?"
grep -v "linker\|trace file\|torch:" /tmp/camtest/hrprobe-$tag.log | grep -E "^camera|configured|viewfinder|error|wrote|full-size|Status" | head -14
tail -n +$n /run/cam-hal-logs/provider.log | grep -E "ProviderExt\].*(timedout|fail|Fail)|Fatal|SIGSEGV" | sed "s/^.*\[CAM-OEMLAYER\] //" | sort | uniq -c | head -8
ls -l /run/cam-hal/data/vendor/camera/hires-$tag.raw16 2>/dev/null
# the provider restarted for the next one (the lab loop starts it again)
old=$pid
pkill -f "^/system/bin/linker64 /vendor/bin/hw/vendor.qti.camera.provider-service_64"
for k in $(seq 90); do p=$(cat /run/cam-hal-logs/lab.pid); [ "$p" != "$old" ] && [ -f /run/omarchy-aps/ready ] && grep -qs "cameras at" /run/cam-hal-logs/bridge.log && break; sleep 2; done
sleep 8
rm -f $L/cam-client-hires
echo "lab $old -> $(cat /run/cam-hal-logs/lab.pid)"
