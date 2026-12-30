# Private libssc property correction

Apply `0001-match-sensor-property-types.patch` to upstream libssc revision
`54dd13e36d65c21263cf5b0f4a70c230a77b26bc`
(`https://codeberg.org/DylanVanAssche/libssc.git`). The three property getters
already write unsigned integer, boolean and float values, but their specs
incorrectly advertised strings. This made consumers observe wrong types and
could overwrite small caller buffers when using `g_object_get`.

Build with Meson and Ninja on the phone. The installed private library is
`/opt/oneplus13-sensors/libssc.so.2`; sensor startup exports that directory in
`LD_LIBRARY_PATH`. Do not replace the global distro library or install the
separate full-inventory diagnostic build. Original library, manifest and
startup script are in `/root/op13-dev/sensor-properties-before`.

The phone's build is `/var/tmp/libssc-properties` and Meson is
`/var/tmp/pydeps/meson-1.12.1/meson.py`. This minimal environment lacks the
GObject introspection scanner, so the private build skips its optional GIR
block; the library API is unchanged. The clean binary was saved at
`/root/op13-dev/libssc-properties.so.2` before diagnostic-only changes.

Validation: typed availability/rate queries and real eight-second pressure
samples with `G_DEBUG=fatal-criticals`; after a clean reboot, sensor-proxy's
mapped library is the private corrected file and SSC accelerometer startup
passes. `scripts/sensor-discover.c` can discover any data type and open a
bounded measurement stream. Compile with `pkg-config --cflags --libs libssc`
and run with the private library directory in `LD_LIBRARY_PATH`.

## Configurable light sensor (0002)

This firmware has no standard `ambient_light` sensor. `0002-configurable-light-sensor.patch`
lets `LIBSSC_LIGHT_DATA_TYPE` name another SSC data type and `LIBSSC_LIGHT_INDEX`
the float that carries lux; `start-native-sensors.sh` sets `wise_rgb` and 9 (the
front under-display TCS3720) for iio-sensor-proxy. Build the library from upstream
`54dd13e` plus `0001` and `0002` (phone tree `/var/tmp/libssc-light`, GIR block in
`src/meson.build` disabled); the installed `libssc.so.2` hash is in
`/opt/oneplus13-sensors/modules.sha256`. Previous files are in `/root/op13-dev/light-before`.

## Opt-in no-wakeup delivery (0003)

libssc asks the sensor hub to wake the phone for every event. With
`LIBSSC_SUSPEND_MODE=nowakeup` in a process's environment its requests say
"no wakeup" instead: the hub holds that client's events while the phone sleeps.
Only the step reader sets it (`adapter/sensors/op13-pedometer.c`, a running
total, so held events cost nothing); it uses its own build of upstream `54dd13e`
plus `0001`-`0003` in `/opt/oneplus13-sensors/steps` (phone tree
`/var/tmp/libssc-steps`, `scripts/install-steps.sh`), and the sensor stack's
library above stays as it is.
