# The lab's edits to OPLUS's CameraHWConfiguration.config (odm/etc/camera),
# applied to stock's copy at every start (cam-hal-lab.sh; one in the log
# directory replaces this file for a run).
#
# 8K video needs stock's camera identity (CamX takes a 7680x4320 stream only
# from its SystemCamera package; cam-bridge.cpp). As that, OPLUS's health
# monitor killed the provider over a resource it counts unreleased, and its
# OIS data monitor started and stalled the session. Both are off; sessions
# under the lab's own package never ran either.
s/^\([[:space:]]*AllowOplusHealthMoniterAbort[[:space:]]*=[[:space:]]*\)TRUE/\1FALSE/
s/^\([[:space:]]*isNeedOisMonitor[[:space:]]*=[[:space:]]*\)TRUE/\1FALSE/
