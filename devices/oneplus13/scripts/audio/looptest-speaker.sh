#!/bin/bash
# looptest-speaker.sh DIR LABEL: DSP loopback in speaker mode with the
# speaker bundles in /root/op13-dev/voice-bench/DIR (temporary links and
# marker, restored at the end); records the RX splitter, prints the envelope.
A=/usr/local/lib/omarchy-mobile/oneplus13/call-audio.py; P=/sys/module/snd_q6apm/parameters
F=/proc/1/root/lib/firmware/qcom/sm8750/voice-v1; M=/opt/oneplus13-audio/voice-stock-shape-speaker
for d in rx tx; do ln -sf /run/arch/root/op13-dev/voice-bench/$1/voice-$d.bin $F/voice-$d-speaker.bin; done
touch $M
dmesg -C
python3 $A loopback >/dev/null; sleep 2
python3 $A speaker on; sleep 3
dmesg | grep -E "error|Error|-110" | cut -c16-120 | head -5
echo "back ends: $(cat /sys/module/q6apm_lpass_dais/parameters/skip_graph_dai) $(cat /sys/module/q6apm_lpass_dais/parameters/skip_graph_dai2) speaker=$(cat $P/voice_speaker)"
echo "2 4561 3" > $P/voice_tap; amixer -c0 -q cset name="MultiMedia3 Mixer TX_CODEC_DMA_TX_3" 1
(arecord -D hw:0,2 -f S16_LE -r 48000 -c 2 -d 20 /run/loop-$2.wav >/dev/null 2>&1 &)
sleep 3; python3 /root/op13-dev/pulse.py 12; sleep 6
amixer -c0 -q cset name="MultiMedia3 Mixer TX_CODEC_DMA_TX_3" 0; echo "0 0 0" > $P/voice_tap
python3 $A stop >/dev/null
for d in rx tx; do ln -sf /run/arch/opt/oneplus13-audio/firmware/qcom/sm8750/voice-v1/voice-$d-speaker.bin $F/voice-$d-speaker.bin; done
rm -f $M
python3 -c "
import wave,array,math
w=wave.open('/run/loop-$2.wav');a=array.array('h',w.readframes(w.getnframes()))
fs=48000; n=fs//5*2
env=[int(math.sqrt(sum(x*x for x in a[i:i+n:8])/(n/8))) for i in range(0,len(a)-n,n)]
print('envelope (0.2 s):', ' '.join(map(str,env)))"
