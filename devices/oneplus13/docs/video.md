# Video codec (Iris) — October 14, 2026

Hardware video decoding and encoding through mainline's `qcom-iris` driver
(VPU 3.5, `qcom,sm8750-iris`), with stock's signed firmware.

## What it takes

- **Device tree** (`kernel/sm8750-oneplus13-video.dts`, image 67
  `native-persistent67-video`, c41b2487..., RAM boot; kernel as image 66):
  the Iris node enabled, `firmware-name = "qcom/oneplus13/vpu35_4v.mbn"`.
  Its firmware region is stock's `video_region` at 0x9c300000, the same
  8 MiB mainline's `video_mem` reserves; `prepare-probe-dtb.py --video`
  keeps that reservation (it otherwise folds every stock carveout into
  anonymous regions, which left the node's `memory-region` dangling) and
  checks the reference.
- **Firmware:** stock `vendor/firmware/vpu35_4v.mbn` (mainline's name for
  this firmware is `qcom/vpu/vpu35_p4.mbn`), installed as
  `/opt/oneplus13-adsp/vpu35_4v.mbn`: the kernel loads firmware from the
  initramfs root, whose `/lib/firmware/qcom/oneplus13` links to
  `/run/arch/opt/oneplus13-adsp`. It loads at the first open of a codec node.
- **Load order:** `qcom-iris` asks SMEM for the UBWC configuration and
  also needs the video clock controller. A fresh boot review found that
  `videocc-sm8750` is loaded by the power helper after a 45-second delay,
  beyond Iris's deferred-probe timeout. Waiting for SMEM alone left it
  unbound with -110. `scripts/start-native-video.sh` now waits for both
  supplier devices, loads Iris, and explicitly retries binding if needed.
  It returns failure if the suppliers or the codec never bind.
- **GStreamer:** the phone has GStreamer 1.28.7 but not gst-plugins-good or
  -bad, which are no longer on the mirror at that version.
  `scripts/phone-gst-v4l2.sh` builds just the V4L2 plugin and the video
  parsers from the matching upstream sources (SHA-256 checked) on the phone.

## Results

- October 14 review, second RAM boot of image 68: both codec nodes appeared
  automatically with the corrected startup helper. The existing synthetic
  H.264 clip decoded through `v4l2h264dec` without a manual bind or reload.
- Nodes: `qcom-iris-decoder` and `qcom-iris-encoder`; GStreamer offers
  `v4l2h264dec`, `v4l2h265dec`, `v4l2vp9dec`, `v4l2av1dec`, `v4l2h264enc`
  and `v4l2h265enc`.
- H.264 High decode (`filesrc ! h264parse ! v4l2h264dec ! fakesink`, test
  clips made with ffmpeg's testsrc2): 1080p30, 300 frames in 0.79 s
  (about 380 fps); 2160p30, 150 frames in 0.75 s (about 200 fps), both
  including start-up. Output is NV12 1920x1088 (height padded to 16) as
  DMA-buf; frame 100 matches ffmpeg's software decode bit for bit.
- The encoder works too, although mainline lists no encoder tables for
  SM8750: decoding the 1080p clip straight into `v4l2h264enc` (DMA-buf
  between them) takes 1.21 s for 300 frames (about 250 fps for both) and
  gives valid 1920x1080 H.264 with all 300 frames, tagged bt709 TV range.
  It treats untagged input as full range and maps luma to TV range
  (encoded = 0.838 x source + 20.4, the 219/255 + 16 conversion), so the
  raw PSNR against the source is 22.5 dB; with that mapping removed it is
  26.9 dB at the default rate control on a hard-edged test pattern.
  Bitrate, profile and range settings are left for camera recording.
- October 14 overnight validation on installed image 71: HEVC Main,
  HEVC Main10, VP9 profile 0 and AV1 Main each decoded all 60 frames of
  a synthetic 1280x720 test clip. Every visible output byte matches
  ffmpeg's independent software decode (NV12 for 8-bit, P010 for Main10).
  Hardware buffers include allocation padding after the visible image;
  comparing that padding would give a false mismatch. These checks cover
  basic decoding, not every profile, resolution or error-recovery mode.
  Synthetic clips, output hashes and logs are in ignored
  `out/video-validation` and the phone's private `video-validation` directory.
  VP9's IVF frames were fed through GStreamer appsrc because the minimal
  plugin installation lacks an IVF container parser.
- Further validation on installed image 72: sixty 3840x2160 Main10 frames
  and thirty 7680x4320 Main frames also match independent software decoding
  byte-for-byte. A native DMA-buffer HEVC decode/encode pipeline produced
  thirty valid 7680x4320 Main frames at 30 fps, level 6. Independent ffmpeg
  decoding and another hardware decode of that encoded clip agree exactly.
  These synthetic clips verify codec dimensions/format and frame integrity;
  they do not establish camera 4K/8K modes, sustained real-time performance,
  HDR rendering or Dolby Vision. The encoder currently exposes only NV12
  input even though its output profile enumeration includes Main10.
- `scripts/video/codec-digest.c` hashes visible NV12/P010 pixels directly
  from appsink samples, respecting crop metadata and per-plane strides.
  It accepts linear DMA_DRM formats through GStreamer's DMA info API and
  rejects tiled modifiers, wrong dimensions and wrong frame counts. It
  avoids storing gigabytes of raw frames and has a 60-second decode deadline
  (use an external timeout to bound driver teardown too). Build instructions
  are in its header. Its Main10 digest matches the earlier saved 720p
  reference; malformed dimensions/counts were also checked. Larger test
  clips, software digests and results are under private `video-validation/large`.
- HEVC encoding also passed: a DMA-buffer decode/encode pipeline produced
  60 independently decodable 1280x720 frames. Set an explicit output caps
  level (tested `video/x-h265,profile=(string)main,level=(string)3.1`);
  unconstrained GStreamer negotiation otherwise selects level 1, which is
  unsuitable for 720p30 even though software decoding succeeds.
- The minimal installation was missing MP4/Matroska containers, Opus and
  GStreamer microphone sources. `scripts/phone-gst-media.sh` now builds
  those plugins from checksum-pinned official 1.28.7 sources, as an
  unprivileged user, and installs only the staged plugins into the existing
  private plugin directory. It preserves distro libraries and refuses to
  replace unrelated plugin files. Its complete rerun passed. A five-second
  synthetic video plus native microphone recording produced a valid MP4:
  150 H.264 frames and a five-second mono 48 kHz Opus track. This verifies
  recording/container plumbing, not subjective microphone quality or
  synchronization against a physical audiovisual event.
- The installed Omarchy Camera QML engine also recorded each real camera
  with microphone audio: tele 124 frames/4.901 s, main 163/5.162 s,
  front 312/4.954 s and ultrawide 150/4.991 s, all 1920x1080 H.264 with
  Opus. Main/tele rotation metadata is present. These are short pipeline
  acceptance tests, not image-quality or stability acceptance. The front
  runs around 63 fps, exposing an unsuitable level-4.1 encoder cap; the
  recorder now requests level 4.2, which covers 1080p through 64 fps.
  The native encoder advertises that level. The revised front recording
  independently decodes as level 4.2, 310 frames/4.923 s, with a 5.13-second
  Opus track. The fixed-level change has not yet been
  regression-tested on the Pixel's encoder.
- Default camera ordering now uses physical sensor area when every camera
  on a given side provides pixel-pitch metadata, falling back to pixel
  count for that whole side otherwise. The main and tele sensors both
  report 8192x6144 pixels, so count alone could open the tele lens first.
  The installed engine now selects LYT-808 first; its recording test
  confirms the selected model. Previous engine is preserved privately in
  `video-validation/before-main-lens`.
- Not yet: the browser and video player on the
  decoder, recording from the cameras through the encoder (4K60 and the
  binned high-frame-rate modes need the camera side first).
