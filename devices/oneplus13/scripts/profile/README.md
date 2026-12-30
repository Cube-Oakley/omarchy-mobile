# Profiling on the phone

No perf, tracefs or kprobes on this kernel, so two small perf_event tools,
built on the phone (`gcc -O2 -o tsamp tsamp.c`, the same for tbp):

- `tsamp PID SECONDS [HZ]`: samples every thread of PID (cpu-clock, user
  and kernel callchains); a line per sample, `time_ms tid ip ...`.
- `tbp PID ADDR SECONDS`: a hardware execute breakpoint at ADDR in every
  thread of PID; a line per hit with the 2nd and 3rd arguments (x1, x2)
  and the user callchain. On Mesa's `_fd_bo_new` (static: `nm` on
  /opt/oneplus13-mesa/lib/libgallium-*.so) that is every GPU buffer the
  process allocates, with its size.

Summaries (run on the phone, as root, while the process still runs, since
they read its maps and resolve with `eu-addr2line -p`):

- `gaps.py PID BASE...`: for each frame gap over 14 ms in a shell frame
  record (BASE.frames from `mobile frameStats`, BASE.start from
  `frameStart`, BASE.txt from tsamp), which threads ran and their stacks.
- `allocs.py PID [MIN_MB]`: tbp's /tmp/alloc.txt, allocations of MIN_MB
  or more with their stacks.
- `kstacks.py PROF TID FROM TO`: a thread's kernel stacks from tsamp
  samples (via /proc/kallsyms), FROM..TO ms after the first sample.

Idle and background:
- `idle-census.py [SECONDS]`: everything that ran over the window (CPU and
  wakeups per thread, GPU time per DRM client, disk writes, interrupts).
- `viz-rate.sh PATTERN`: a web app's VizCompositorThread wakeups a second
  (120 while Chromium's frame clock runs, 0 when it rests).

Runners for the shell's app animations (its IPC test hooks):
`morph-gaps.sh x N` (N opens and swipes home under tsamp),
`morph-allocs.sh` (one of each under tbp), `gpu-memory-watch.sh` (the
shell's DRM fdinfo memory, total and Mesa's purgeable cache, every 10 ms).

October 21 findings with them: commit 8801f5b (layers remade per frame and
oversized grabToImage snapshots, freed by Mesa's buffer cache a second or
two later in the next animation).
