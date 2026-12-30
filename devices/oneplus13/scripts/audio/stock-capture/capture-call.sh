#!/system/bin/sh
# Root capture around one stock call: GPR packets (strace on the audio HAL),
# logcat, kernel log. Usage: capture-call.sh NUMBER SECONDS
num=$1; secs=${2:-30}
out=/data/local/tmp/cap; rm -rf $out; mkdir -p $out
hal=$(pidof audiohalservice.qti)
logcat -c; logcat -b all -v threadtime > $out/logcat.txt 2>&1 &
lc=$!
dmesg -w > $out/dmesg.txt 2>&1 &
dm=$!
/data/local/tmp/strace -f -p $hal -P /dev/aud_pasthru_adsp -P /dev/msm_audio_ion -xx -s 65535 -tt -T -o $out/gpr.trace 2>$out/strace.err &
st=$!
sleep 4
echo "dial $(date +%T.%N)" > $out/marks.txt
am start -a android.intent.action.CALL -d "tel:$num" > $out/am.txt 2>&1
sleep $secs
echo "hangup $(date +%T.%N)" >> $out/marks.txt
input keyevent KEYCODE_ENDCALL
sleep 5
kill $st; sleep 1; kill $lc $dm
echo "done $(date +%T.%N)" >> $out/marks.txt
ls -la $out
