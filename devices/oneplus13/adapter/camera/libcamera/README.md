# libcamera for the OnePlus 13

The same libcamera 0.7.2 as the Pixel 7 Pro (the OnePlus 7 Pro series
`0001`–`0021` and the Pixel's `0022`–`0025`), plus:

- `0026`: sensor helpers and properties for the LYT-808 (main), LYT-600
  (telephoto), IMX615 (front) and S5KJN5 (ultrawide): Sony's gain models
  16384 / (16384 − code) for the LYT sensors and 4096 / (4096 − code) for
  the IMX615, Samsung's code / 32, the 64-code black level, unit cells.

The simple pipeline already accepts `qcom-camss` with the software ISP.
The installed package puts tuning in `/usr/share/libcamera/ipa/simple/`:
identity colour matrices until a calibration. LYT tuning enables contrast
autofocus with the AK7316 lens drivers. The camera app's lens buttons know the three back cameras
(`overlay/mobile/apps/camera/shell.qml`: `s5kjn5` 0.6×, `lyt808` 1×,
`lyt600` 3×).

Built and installed as `libcamera-oneplus13`. October 14 image-68 smoke
tests delivered ten frames from each camera through libcamera while the
sound card remained available. Use the patched Mesa runtime when testing
over SSH (`LD_LIBRARY_PATH=/opt/oneplus13-mesa/lib` and
`GBM_BACKENDS_PATH=/opt/oneplus13-mesa/lib/gbm`), as the desktop does;
the distribution Mesa build rejects this Adreno revision. See
`docs/camera-plan.md` for the remaining quality and integration work.

## IMX615 correction (October 14)

Patch 0027 matches the captured CPH2655 exposure library's 1024-based
analogue gain model; kernel sensor patch 0009 provides the matching 0–1008
range (1–64x). Package 0.7.2-2 includes this correction. The stock binary's
SHA256 is `1f04b5f18e7ece709f63d2f873a3eb002ea625f4e89d6a7b199de1e28f5ad700`;
its exposure callback at 0x5cd0 uses double 1024 and clamps code at 0x3f0.
Live register readback confirms 0x03f0 at the corrected maximum. Private
buffer-count and skip-control experiments are not part of this package.
