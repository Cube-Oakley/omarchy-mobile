# Stock call capture (rooted stock Android)

How the stock OxygenOS call path was recorded on October 14 (see
[voice calls](../../../docs/voice-calls.md)): root through the Magisk
`init_boot_a`, the exact stock `boot` in `boot_a`, ADB from the laptop. All
output contains stock calibration and call metadata: keep it under `out/`.

- `capture-call.sh NUMBER SECONDS` (as root on the phone): logcat, kernel log
  and an `strace` of the audio HAL (`audiohalservice.qti`, the only process
  holding `/dev/aud_pasthru_adsp`) around one call. Needs a static aarch64
  `strace` in `/data/local/tmp` (strace 7.2 cross-builds statically against
  the cross toolchain's glibc; 6.17 does not with its kernel headers).
- `../gsl-replay/strace-gpr.py gpr.trace` turns the trace into a GPR packet
  timeline: in-band commands, replies and events.
- Out-of-band payloads (graph open, calibration) live in the HAL's dma-bufs:
  `/proc/PID/mem` cannot read them. `dmabuf-dump PID OUTDIR` copies every
  dma-buf the HAL holds with `pidfd_getfd` and maps it read-only (the
  registered persistent calibration stays mapped for the whole call);
  `dmabuf-watch PID INODE OUTDIR SECONDS` saves every distinct state of one
  buffer (the 32 KiB command pool), to be matched with the trace's
  timestamps. Build: `aarch64-linux-gnu-gcc -O2 -static -o X X.c`.
