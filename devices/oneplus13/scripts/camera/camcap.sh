#!/bin/bash
# camcap.sh SENSOR PHY [N] [OUT] [WxH]: link msm_csiphyPHY -> csid0 -> vfe0_rdi0
# at the sensor's format (or the mode nearest WxH) and capture N frames.
# SENSOR is the sensor entity's name (s5kjn5, imx615, lyt808).
# One attempt per boot: unloading CAMSS after a failed stream can hang.
set -u
M="media-ctl -d /dev/media0"
ent=$($M -p | grep -oE "entity [0-9]+: $1 [0-9]+-[0-9a-f]+" | head -1 | sed 's/^entity [0-9]*: //')
[[ -n $ent ]] || { echo "no $1 entity" >&2; exit 1; }
if [[ -n ${5:-} ]]; then
    code=$($M --get-v4l2 "\"$ent\":0" | grep -oE 'fmt:[A-Z0-9_]+' | head -1 | cut -d: -f2)
    $M -V "\"$ent\":0[fmt:$code/$5 field:none]"
fi
fmt=$($M --get-v4l2 "\"$ent\":0" | grep -oE 'fmt:[A-Z0-9_]+/[0-9]+x[0-9]+' | head -1 | cut -d: -f2)
case ${fmt%%/*} in
    SRGGB10_1X10) fourcc=pRAA ;;
    SGRBG10_1X10) fourcc=pgAA ;;
    SGBRG10_1X10) fourcc=pGAA ;;
    SBGGR10_1X10) fourcc=pBAA ;;
    *) echo "unknown format $fmt" >&2; exit 1 ;;
esac
$M -l "\"msm_csiphy$2\":1->\"msm_csid0\":0[1],\"msm_csid0\":1->\"msm_vfe0_rdi0\":0[1]"
for p in "\"msm_csiphy$2\":0" '"msm_csid0":0' '"msm_csid0":1' '"msm_vfe0_rdi0":0'; do
    $M -V "$p[fmt:$fmt field:none]"
done
w=${fmt#*/}; h=${w#*x}; w=${w%x*}
echo "$ent $fmt via csiphy$2 -> $fourcc ${w}x$h"
timeout 10 v4l2-ctl -d "$($M -e msm_vfe0_video0)" --set-fmt-video=width=$w,height=$h,pixelformat=$fourcc \
    --stream-mmap --stream-count="${3:-3}" --stream-to="${4:-/dev/null}" 2>&1 | tail -2
