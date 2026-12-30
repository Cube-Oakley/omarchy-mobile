#!/bin/bash
# cambright.sh SENSOR [GAIN-FRACTION-DIVISOR]: max exposure, analogue gain at max/DIV on the sensor subdev
E=$(media-ctl -d /dev/media0 -p | grep -oE "$1 [0-9]+-[0-9a-f]+" | head -1)
SD=$(media-ctl -d /dev/media0 -e "$E")
v4l2-ctl -d "$SD" -l | grep -iE "exposure|gain|blank|link_freq|pixel_rate"
MX=$(v4l2-ctl -d "$SD" -l | grep -E "^ *exposure " | grep -oE "max=[0-9]+" | cut -d= -f2)
GX=$(v4l2-ctl -d "$SD" -l | grep -E "analogue_gain" | grep -oE "max=[0-9]+" | cut -d= -f2)
[ -n "$MX" ] && v4l2-ctl -d "$SD" -c exposure=$MX
[ -n "$GX" ] && v4l2-ctl -d "$SD" -c analogue_gain=$((GX / ${2:-2}))
v4l2-ctl -d "$SD" -l | grep -iE "^ *exposure |analogue_gain"
