# Camera provider for Waydroid

Android apps in Waydroid (WhatsApp, Signal) see no camera: Waydroid's
arm64_only vendor image runs no camera provider, and the external camera
provider of the full arm64 image is a 32-bit ARM binary, which the
Snapdragon 8 Elite cannot run. The phone's cameras already reach the
container as two webcams (`../webcam`): `/dev/video21` (back) and
`/dev/video20` (front), YUYV 720×1280 portrait at 30 fps, written by
`op13-webcam-bridge` only while someone reads them.

This is AOSP's AIDL external camera provider
(`hardware/interfaces/camera/{provider,device,common}/default`, the
`android15-release` code) built as a 64-bit vendor service with the NDK
against the container's own libraries, changed so the two webcams appear as
a back and a front camera. `scripts/build-waydroid-camera.sh` fetches the
sources, applies `patches/`, builds and stages
`out/waydroid-camera/package/vendor/...` with SHA256SUMS.

Tested October 17 with LineageOS's Aperture (CameraX): both cameras listed
(`dumpsys media.camera`: 0 back at 90°, 1 front at 270°), live preview
upright with correct colours at about 27 fps, photos from both cameras
saved to `DCIM/Camera` 170 ms after the tap (960×720, the largest 4:3 size
of the 1280×720 frame, EXIF orientation set), switching cameras in the app.

## How it is built

- The interfaces are the ones Android 13's cameraserver and the container's
  VNDK use: provider, device, common and metadata V1, `common` V2,
  `common.fmq` V1, `graphics.common` V3. Their NDK headers are generated
  from AOSP's frozen `aidl_api` definitions with the SDK's aidl from
  build-tools r33 (Android 13's generator, so the classes match the
  container's `*-V1-ndk.so`, which hold the code behind them).
- The `android15-release` HAL rather than `android14-release`: both target
  V1, but 14's asks cameraserver for every buffer (`requestStreamBuffers`)
  without declaring the HAL buffer manager, which cameraserver then
  refuses; 15 declares it and has fence and import fixes.
- Headers for the container's libraries (camera metadata, libfmq, libutils,
  libcutils, liblog, binder, nativewindow, libyuv, libjpeg-turbo, libexif,
  tinyxml2, libhardware) come from `android13-release`, so the ABI is
  Android 13's: the camera metadata tags in particular.
- One executable, no libraries of ours: the HAL, the provider and the
  common helpers are linked in. `-nostdlib++` and the container's `libc++.so`
  (std::__1), with the NDK's libc++ headers moved to that namespace, as
  `userspace/camera-stock/build-client.sh` does for stock's libraries.
  `src/cxx-compat.cpp` supplies the one function the newer headers need that
  Android 13's libc++ lacks.
- The build checks that every library in the dependency tree resolves in
  the container (`out/waydroid-camera/sysroot`: the VNDK APEX, the LL-NDK in
  `/system/lib64`). The service needs: the camera provider and device V1
  NDK libraries, libcamera_metadata, libfmq, libcutils, libutils, libjpeg,
  libexif, libyuv, libtinyxml2 and libc++ (VNDK); libbinder_ndk, liblog,
  libsync, libnativewindow and libc (LL-NDK).

## What changed from AOSP

- **Cameras by node** (`external_camera_config.xml`, `Provider/Camera`):
  each node gets a camera id, a facing and a sensor orientation; when any are
  listed, other nodes are left alone. AOSP reports every webcam as an
  EXTERNAL camera numbered from 100, but apps switch between a front and a
  back camera, and old-API apps open camera 0 expecting the back one. Ours:
  `/dev/video21` is id 0, back, 90°; `/dev/video20` is id 1, front, 270°.
- **Portrait frames**: AOSP drops frames taller than wide, its cropping
  assumes landscape. The bridge's frames are the stock sensors' turned
  upright by their orientation; the provider turns them back by the
  configured orientation into 1280×720 sensor frames, and Android turns them
  upright again as on any phone (the JPEG orientation goes into EXIF, as
  AOSP does).
- **YUYV input** besides MJPEG, converted with libyuv (YUY2ToI420, then
  I420Rotate). JPEG stills are encoded with libjpeg as before.
- **Extra sizes** (`Device/ExtraSizes`): 960×720, 640×480, 640×360 and
  320×240, cropped and scaled from the 1280×720 frame, for apps that want
  4:3 or small frames. AOSP offers only the webcam's own modes.
- **Gralloc through AHardwareBuffer** (`src/HandleImporter.*`): the HIDL
  mapper is replaced. Buffers are imported with
  `AHardwareBuffer_createFromHandle` (minigbm's mapper checks width, height,
  format and stride; the stride is found among the usual alignments) and
  locked with `AHardwareBuffer_lockPlanes`/`_lock`. When gralloc gives no
  YUV layout (waydroid issue #2339) the buffer is locked as plain memory and
  a contiguous I420 (YCBCR_420_888) or YV12 layout is laid over it, after
  checking the dma-buf is large enough. A buffer gralloc cannot lock now
  fails that buffer, not the camera.
- **Previews as RGBA** (`Device/PrivateFormat`): IMPLEMENTATION_DEFINED
  streams (previews, video encoder inputs) become RGBA_8888 instead of
  AOSP's YCBCR_420_888. Waydroid's grallocs may not allocate or map YUV at
  all, while RGBA is what the GPU and the compositor use anyway.
- **Fixes**: a stream cameraserver had no buffer for no longer crashes the
  HAL; such buffers get no fence (AOSP sent fd 0); buffer requests may take
  500 ms instead of 66 (a first buffer from Waydroid's gralloc can be slow);
  STREAMON retries end (fixed the same way in AOSP main); the JPEG buffer
  size is the stream's own; Android 14's `sensor.readoutTimestamp` key is
  not reported to Android 13; buffers ask for CPU writes only, not
  CAMERA_OUTPUT (minigbm's gbm_mesa refuses any buffer with camera usage,
  so no preview could be allocated).
- **No frame, no hang**: while the bridge waits for the camera (Omarchy
  Camera has it) the webcam gives no frames, and AOSP's blocking DQBUF would
  hold cameraserver's calls until it is free. The provider waits up to 5 s
  for the first frame and 3 s for the next, then fails the request.
- **Late webcams**: with `exclusive_caps` a v4l2loopback node is a capture
  device only while its writer runs, so a configured camera that is not
  there yet is probed again every 10 s.

## Installing

The package goes over the vendor image through Waydroid's overlay, as
`scripts/waydroid-render.sh` does for Mesa: `package/` (with SHA256SUMS) to
`/opt/oneplus13-waydroid-camera` on the phone, then
`scripts/install-waydroid.sh` checks it and copies `vendor/` to
`/var/lib/waydroid/overlay/vendor/`, and a new session starts it (overlay
files replaced under a running session are not seen until then).
`etc/external_camera_config.xml` replaces the image's (BlissOS's, for USB
webcams).

- **VINTF**: `etc/vintf/manifest/android.hardware.camera.provider-V1-external-service.xml`
  declares `android.hardware.camera.provider.ICameraProvider/external/0`;
  servicemanager registers only declared instances, and cameraserver finds
  AIDL providers among them. The image's `manifest.xml` also declares a HIDL
  `@2.7::ICameraProvider/external/0` that nothing provides. That is no
  conflict: cameraserver tries HIDL providers without waiting
  (`tryGetService`), drops the missing one with a warning and then adds the
  AIDL one by the same name. `install-waydroid.sh` puts the image's
  `manifest.xml` into the overlay without its OMX entry (below) and leaves
  that camera entry in; removing it would only silence the warning.
- **SELinux**: the overlay's files carry no labels. Waydroid's Android has
  no policy loaded (`getenforce`: Disabled), so init starts the service
  anyway; with one, the binary would need the `hal_camera_default_exec`
  label.
- **Saving photos needs shared storage**, which did not mount in Waydroid
  on this phone until `install-waydroid.sh` removed the vendor manifest's
  OMX entry (`docs/waydroid.md`): Aperture's capture worked but its save
  failed with "Unknown URL content://media/external/images/media".

## Open points

- Which gralloc the container runs (`getprop ro.hardware.gralloc`) decides
  what works; on the phone it is `minigbm_gbm_mesa`, where RGBA previews
  and JPEG (BLOB) stills work. That backend allocates RGBA and JPEG (BLOB)
  buffers; its YUV buffers depend on Mesa allocating YUV, else they fall
  back to R8 blobs that fail to import (#2339). gralloc.gbm allocates RGBA
  and YV12 only: no BLOB (JPEG stills) and no YCBCR_420_888.
- Apps that read YUV_420_888 frames themselves (ImageReader, CameraX
  analysis) need the gralloc to describe YUV in their process too; the
  provider can only write its side.
- RGBA previews carry the stream's requested dataspace; colours may be off
  slightly where an app asks for a YUV one.
- `cam-bridge` serves one client at a time: while Omarchy Camera has the
  camera, the webcams give no frames and Android's camera opens time out
  after 5 s. v4l2loopback also streams to one reader per node, so while the
  browser captures a webcam, Android's opens of that camera fail at once.
- Stills are the webcam's frames: at most 1280×720 (960×720 at 4:3), with
  none of the stock pipeline's processing that Omarchy Camera's photos get.
- Android's display is assumed to be portrait in its natural orientation,
  as the bridge's frames are; a landscape-natural display would show the
  cameras turned.
