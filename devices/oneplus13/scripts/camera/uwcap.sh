#!/bin/bash
# uwcap.sh N OUT: link csiphy1 -> csid0 -> vfe0_rdi0 at the sensor's format, capture N frames.
M="media-ctl -d /dev/media0"
fmt=$($M --get-v4l2 '"s5kjn5 3-002d":0' | grep -oE 'fmt:[A-Z0-9_]+/[0-9]+x[0-9]+' | head -1 | cut -d: -f2)
$M -l '"msm_csiphy1":1->"msm_csid0":0[1],"msm_csid0":1->"msm_vfe0_rdi0":0[1]'
for p in '"msm_csiphy1":0' '"msm_csid0":0' '"msm_csid0":1' '"msm_vfe0_rdi0":0'; do $M -V "$p[fmt:$fmt field:none]"; done
w=${fmt#*/}; h=${w#*x}; w=${w%x*}
timeout 10 v4l2-ctl -d "$($M -e msm_vfe0_video0)" --set-fmt-video=width=$w,height=$h,pixelformat=pGAA \
    --stream-mmap --stream-count="${1:-3}" --stream-to="${2:-/dev/null}" 2>&1 | tail -2
