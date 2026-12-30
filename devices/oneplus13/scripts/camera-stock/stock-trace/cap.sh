#!/system/bin/sh
# Stock camera trace (run as root, survives the cable being pulled): all log
# buffers to files, and media.camera dumps (streams, operation mode, the last
# request's metadata, CamX's own dump) while a camera device is open.
O=/data/local/tmp/trace
mkdir -p $O
echo $$ > $O/cap.pid
logcat -G 256M
logcat -b all -c
logcat -b all -v threadtime -f $O/logcat.txt -r 262144 -n 60 &
echo $! > $O/logcat.pid
end=$(( $(date +%s) + ${1:-3600} ))
n=0
while [ $(date +%s) -lt $end ] && [ ! -f $O/stop ]; do
    f=$O/dump-$(date +%H%M%S)-$n.txt
    dumpsys media.camera > $f 2>&1
    if grep -qE "Device status: (ACTIVE|CONFIGURED)" $f; then
        gzip $f; n=$((n + 1))
    else
        rm -f $f; sleep 1
    fi
done
kill $(cat $O/logcat.pid)
echo done > $O/finished
