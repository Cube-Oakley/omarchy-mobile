#!/system/bin/sh
# One shot with the quiet tags monitored: arm, press the shutter, dump fast.
cd /data/local/tmp
O=/data/local/tmp/shots/$1; mkdir -p $O
dumpsys media.camera -m "$(cat tags.csv)" > /dev/null 2>&1
sleep 1
dumpsys media.camera > $O/before.txt 2>&1
input keyevent KEYCODE_VOLUME_DOWN
i=0
while [ $i -lt 24 ]; do
    dumpsys media.camera > $O/after-$i.txt 2>&1
    i=$((i + 1))
done
ls /sdcard/DCIM/Camera | tail -2 > $O/photos.txt
