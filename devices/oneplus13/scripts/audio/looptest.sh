#!/bin/bash
# looptest.sh shape|installed LABEL: DSP vocoder loopback with vibration pulses near
# the microphone, recording the RX stream splitter (loopback only: never in a call).
A=/usr/local/lib/omarchy-mobile/oneplus13/call-audio.py; P=/sys/module/snd_q6apm/parameters
F=/proc/1/root/lib/firmware/qcom/sm8750/voice-v1; L=/sys/module/q6apm_lpass_dais/parameters
if [ "$1" = shape ]; then
  for d in rx tx; do ln -sf /run/arch/root/op13-dev/voice-bench/stock-shape/voice-$d.bin $F/voice-$d.bin; done
  echo 18 > $L/skip_graph_dai; echo 120 > $L/skip_graph_dai2
fi
dmesg -C
python3 $A loopback >/dev/null; sleep 3
dmesg | grep -E "persistent|error" | cut -c16-120
echo "2 4561 3" > $P/voice_tap; amixer -c0 -q cset name="MultiMedia3 Mixer TX_CODEC_DMA_TX_3" 1
(arecord -D hw:0,2 -f S16_LE -r 48000 -c 2 -d 20 /run/loop-$2.wav >/dev/null 2>&1 &)
sleep 3; python3 /root/op13-dev/pulse.py 12; sleep 6
amixer -c0 -q cset name="MultiMedia3 Mixer TX_CODEC_DMA_TX_3" 0; echo "0 0 0" > $P/voice_tap
python3 $A stop >/dev/null
for d in rx tx; do ln -sf /run/arch/opt/oneplus13-audio/firmware/qcom/sm8750/voice-v1/voice-$d.bin $F/voice-$d.bin; done
echo -1 > $L/skip_graph_dai; echo -1 > $L/skip_graph_dai2
python3 -c "
import wave,array,math
w=wave.open('/run/loop-$2.wav');a=array.array('h',w.readframes(w.getnframes()))
fs=48000; n=fs//5*2
env=[int(math.sqrt(sum(x*x for x in a[i:i+n:8])/(n/8))) for i in range(0,len(a)-n,n)]
print('envelope (0.2 s):', ' '.join(map(str,env)))"
