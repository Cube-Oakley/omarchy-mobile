#!/bin/bash
# Optional audio: AudioReach graphs on the running ADSP, WCD9395 microphones,
# AW882xx speaker amps, then the session's PipeWire. Run in the Arch root after
# the desktop starts. One attempt per boot; a failure leaves audio off.
set -euo pipefail
[[ $(cat /etc/omarchy-mobile-oneplus13-root) == oneplus13-cph2655-v1 ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == 'OnePlus 13 CPH2655 Omarchy USB probe' ]]
[[ $(tr -d '\0' </sys/firmware/devicetree/base/sound/compatible) == oneplus,cph2655-sndcard ]]
base=/opt/oneplus13-audio
# The package's release, or a later one with its own module tree in it
# (root/lib/modules/RELEASE, probe21 and later).
[[ $(cat "$base/KERNELRELEASE") == "$(uname -r)" || -f $base/root/lib/modules/$(uname -r)/modules.dep ]]
(cd "$base" && sha256sum --quiet -c SHA256SUMS)
[[ $(cat /sys/class/remoteproc/remoteproc0/state) == running ]]
mkdir /run/oneplus13-audio-started || {
    echo 'Audio startup already attempted this boot; inspect the log.' >&2
    exit 1
}
# The kernel's firmware loader sees the recovery root: expose the board
# topology and the amps' profile file from the verified package.
fw=/proc/1/root/lib/firmware
mkdir -p "$fw/qcom/sm8750"
for pair in qcom/sm8750/OnePlus-13-tplg.bin aw882xx_acf.bin; do
    target=/run/arch$base/firmware/$pair
    if [[ -e $fw/$pair || -L $fw/$pair ]]; then
        [[ $(readlink "$fw/$pair") == "$target" ]]
    else
        ln -s "$target" "$fw/$pair"
    fi
done
# A private module tree: udev in this root never autoloads these, so nothing
# here can race the separately packaged Wi-Fi and Bluetooth builds.
mp() { modprobe -d "$base/root" "$@"; }
mp pinctrl-sm8650-lpass-lpi
mp snd-soc-lpass-rx-macro
mp snd-soc-lpass-tx-macro
mp snd-soc-lpass-va-macro
mp snd-soc-lpass-wsa-macro
mp soundwire-qcom
mp snd-soc-wcd939x-sdw
mp snd-soc-wcd939x
mp i2c-qcom-geni
[[ ! -s $base/amp-module ]] || mp "$(cat "$base/amp-module")"
mp apr
# Opt-in development voice profiles. Both the bundles and this marker belong
# to the verified private package; no stock calibration is shipped in source.
q6apm_args=()
if [[ -f $base/voice-enabled ]]; then
    mkdir -p "$fw/qcom/sm8750/voice-v1"
    for direction in rx tx rx-speaker tx-speaker; do
        if [[ $direction == *-speaker &&
              ! -f $base/firmware/qcom/sm8750/voice-v1/voice-$direction.bin ]]; then
            continue
        fi
        ln -sfn "/run/arch$base/firmware/qcom/sm8750/voice-v1/voice-$direction.bin" \
            "$fw/qcom/sm8750/voice-v1/voice-$direction.bin"
    done
    q6apm_args+=(voice_firmware=qcom/sm8750/voice-v1)
fi
# Optional combined speaker/VI graph owns the amplifier-feedback endpoint.
# Keep disabled until its private calibration and bounded trials pass.
if [[ -f $base/speaker-protection-enabled ]]; then
    case $(cat "$base/speaker-protection-enabled") in
        cph2655-speaker-v1) ;;
        cph2655-speaker-nlc-v1)
            /usr/local/lib/omarchy-mobile/oneplus13/start-native-dsp-audio.sh ;;
        *) echo 'Unknown speaker profile' >&2; exit 1 ;;
    esac
    [[ -s $base/firmware/qcom/sm8750/speaker-v1/protection.bin ]]
    mkdir -p "$fw/qcom/sm8750/speaker-v1"
    ln -sfn "/run/arch$base/firmware/qcom/sm8750/speaker-v1/protection.bin" \
        "$fw/qcom/sm8750/speaker-v1/protection.bin"
    q6apm_args+=(speaker_firmware=qcom/sm8750/speaker-v1/protection.bin)
fi
mp snd-q6apm "${q6apm_args[@]}"
mp q6apm-lpass-dais
mp q6apm-dai
mp q6prm-clocks
mp snd-soc-sc8280xp
mp snd-usb-audio
for n in {1..30}; do
    grep -q 'OnePlus-13' /proc/asound/cards 2>/dev/null && break
    sleep 1
done
grep -q 'OnePlus-13' /proc/asound/cards
# The amps' level: UCM's BootSequence says 6 dB under the stock profile (959
# of 1023, 0.094 dB steps), but nothing runs it under PipeWire, and the
# driver's default is 12 dB under. The loudness filter (audio/pipewire) adds
# average loudness with its peaks held under this.
card=$(awk '/OnePlus-13/ {print $1; exit}' /proc/asound/cards)
for amp in Top Bottom; do
    amixer -c "$card" -q cset name="$amp PCM Playback Volume" 959 ||
        echo "$amp amp level not set"
done
echo 'Sound card ready'
