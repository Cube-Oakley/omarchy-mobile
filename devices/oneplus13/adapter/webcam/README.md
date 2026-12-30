# Webcams for other apps

Apps that only know plain V4L2 webcams (the browser's getUserMedia: video
calls, Snapchat and other web apps) get the OnePlus 13's cameras through two
v4l2loopback nodes, as on the Pixel (`overlay/mobile/camera-bridge`):
`/dev/video20` (front) and `/dev/video21` (back), YUYV 720×1280 portrait at
30 fps.

`op13-webcam-bridge DEVICE front|back` writes them. It is a client of
`cam-bridge`, the stock camera HAL's service that Omarchy Camera uses
(`overlay/mobile/camera/src/stockbridge.h`): when an app starts capturing
(v4l2loopback's client-usage event) it connects, opens the camera's
1280×720 viewfinder (the back camera: the logical one, all back lenses),
turns each NV21 frame upright into YUYV and gives the buffer straight back;
when the last reader stops it closes the camera and writes a black frame.
Frames are never stored. `cam-bridge` serves one client at a time: while
Omarchy Camera has the camera the webcam stays black and the bridge retries
every 2 s, and while an app captures from a webcam Omarchy Camera cannot
open the camera.

`scripts/camera-stock/install-webcam.sh` builds v4l2loopback 0.15.1 with the
Pixel's kernel 7.3 patch (`devices/pixel7pro/kernel/v4l2loopback`) and the
bridge (static, cross-compiled) and installs them in
`/opt/oneplus13-camera-stock/webcam` with SHA256SUMS. `start-native-camera.sh`
loads the module (`devices=2 video_nr=20,21 exclusive_caps=1,1
max_buffers=2`), makes the nodes `root:video` 0660 and starts both bridges.

Tested October 17 with `v4l2-ctl --stream-mmap`: back and front open on
demand, upright, correct colours, and close when the reader stops.

## Waydroid

Android apps get these webcams as a back and a front camera through
`../waydroid-camera`: AOSP's external camera provider, built 64-bit, taking
YUYV portrait frames (installed and tested October 17). What follows is the
survey that led to it.

`install-waydroid.sh` passes only these two nodes into the container, as on
the Pixel. Android there still sees no camera: the image runs no camera
provider (it has `external_camera_config.xml` but no external-camera
service, and expects `ICameraProvider` from the host through Waydroid's
host-AIDL whitelist), and Android's external-camera HAL takes MJPEG, not
YUYV. Either a provider fed MJPEG or a host-side `ICameraProvider` is next.

What was checked (October 17): the image is LineageOS 20 (Android 13)
VANILLA with only the provider interface libraries, no provider service and
no `camera.v4l2.so` despite `ro.hardware.camera=v4l2`. Its libbinder can
reach host services through `/dev/host_binder` (Waydroid's Halium bridge;
the installed tools only bind `host_hwbinder`, and only for non-MAINLINE
vendors). Exposing the lab's vndbinder there would let cameraserver find the
stock provider, but cameraserver hands the HAL buffers from Waydroid's own
gralloc, which stock's Qualcomm mapper cannot import: a buffer bridge would
be needed. The external-camera route (V4L2, MJPEG) needs an Android 13 arm64
`android.hardware.camera.provider` external service in the Waydroid
overlay, built from AOSP.
