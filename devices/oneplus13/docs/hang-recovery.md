# Hang recovery — October 13, 2026

Before this, a hang left the phone dead until someone held the power key:
there was no watchdog (`/dev/watchdog` absent), `CONFIG_PANIC_TIMEOUT` is 0,
and nothing kept the kernel log across a reset.

## Gunyah watchdog

SM8750 runs Linux as a VM under Qualcomm's Gunyah hypervisor, which offers a
virtual watchdog through SMCCC vendor-hypervisor calls (functions 5-8:
control, status, ping, set time). Mainline has a driver (`gunyah_wdt`,
`CONFIG_GUNYAH_WATCHDOG`), and qcom_scm registers its `gunyah-wdt` device
when the hypervisor's UUID answers; our configs just did not build it.

What the calls show (`kernel/diag/op13-ghwdt-peek.c`, raw replies):

- STATUS returns the enable bit in a1 (bit 31 set once it has barked) and,
  in a2, the milliseconds since the last ping.
- The counter is per vCPU and counts only run time: an idle system never
  advances it (60 s on a 10 s timeout, no ping: no bite), while a CPU spinning
  with interrupts off climbs steadily (500, 1000, ... 3000 ms: bark).
- A ping from any vCPU resets every vCPU's counter (a spinning CPU 0 never
  passed about 500 ms while CPU 1 pinged every 500 ms).
- A bite is a clean system reset into the normal boot (`boot_a`), not a dump
  mode: tested twice (a spinning CPU, and busy userspace CPUs with nothing
  pinging).

So the driver works as designed but needs a pinger. Busy userspace CPUs do
count (45 s of three busy loops with no ping bit at 32 s), so the pinger must
keep running under load. `kernel/watchdog/0001` adds `start=1`: the driver
starts the watchdog at probe and marks it running, and the watchdog core's
real-time `watchdogd` worker pings it every 16 s (timeout 32 s, the maximum
Gunyah accepts) until userspace opens `/dev/watchdog`, which nothing does.
The kernel has to stop scheduling that worker for 32 s to reset the phone. A
minute of three busy CPUs passed without a reset.

The session loads it first thing (`modprobe gunyah_wdt start=1`, from the
private module tree) and sets `kernel.panic=10`, so a panic restarts too.

## Lockup detectors

`kernel/watchdog.config` adds the soft and hard (buddy) lockup detectors with
hard-lockup panic: a CPU stuck with interrupts off panics at 10-20 s, before
the 32 s bite, and the panic restarts after 10 s. They ride in
`native-persistent39-watchdog` (RAM-tested, not yet installed). No hung-task
detector: it adds `task_struct` fields, which would change the layout under
the modules built without it.

## Logs across a reset

ramoops is set up (2 MiB at 0xbfe000000), but its region comes back empty
after every reset: a sysrq panic with the default cold reset, and again with
`/sys/kernel/reboot/mode` warm (PSCI SYSTEM_RESET2). The console record, which
any surviving RAM would keep, never came back either. The bootloader
evidently does not keep DRAM across resets on this production phone (stock
allocates its own ramoops dynamically and relies on minidump).

Instead `scripts/op13-kmsg-keeper.py` (the Pixel's keeper) copies every kernel
message at warning level or worse to `/var/log/oneplus13/kernel-warnings.log`
as it happens, flushed within a second and at once for oopses, lockups and
stalls; the session starts it after the watchdog. Read it first after a
reset; the per-boot `<boot id>.kernel.log` is only the startup snapshot.
