#!/usr/bin/env python3
"""Skin temperature guard for the OnePlus 13.

The CPUs' own firmware (CPUCP, behind SCMI cpufreq) keeps the silicon inside
its junction limits and the GPU has a devfreq cooling trip, but nothing in
Linux limits the phone by how warm it feels. Stock's OPLUS thermal service
does: it steps CPU and GPU limits through "temperature gears" from a virtual
shell temperature, with "heat" from 44 C of battery temperature
(odm/etc/ThermalServiceConfig, temperature_profile/sys_thermal_control_config
.xml). This guard applies stock's own CPU and GPU limit tables by a skin
estimate:

  - the PMIC skin thermistor (pm8550_skin_therm on the PMK8550 ADC) when the
    device tree exposes it, otherwise
  - the battery temperature from battery management,
  - and, as a backstop, at least a moderate level whenever a CPU or GPU
    junction sensor passes 95 C.

Limits rise a step as the estimate passes each threshold and fall a step once
it has stayed a degree below for ten seconds. Level 0 is the hardware maximum,
which replaces the conservative cap set at boot.

    oneplus13-skin-guard.py [--once]   (--once prints the inputs and exits)
"""
import glob
import os
import signal
import sys
import time

CPUFREQ = '/sys/devices/system/cpu/cpufreq'
GPU = '/sys/class/devfreq/3d00000.gpu'
POLL = 3.0
SETTLE = 10.0
JUNCTION_BACKSTOP = 95.0

# (skin C, policy0 kHz, policy6 kHz, GPU Hz); None: hardware maximum.
# Stock's thermal_cpulevel 1, 3, 5, 7, 9, 12, 13 and thermal_gpulevel 1-6.
LEVELS = [
    (None, None, None, None),
    (40.0, 2918400, 3072000, None),
    (42.0, 2400000, 1958400, None),
    (43.5, 2227200, 1689600, 832000000),
    (45.0, 1785600, 1689600, 660000000),
    (46.5, 1363200, 1401600, 607000000),
    (48.0, 1152000, 1017600, 525000000),
    (50.0, 960000, 1017600, 389000000),
]
BACKSTOP_LEVEL = 3


def read(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return None


def skin_thermistor():
    """pm8550_skin_therm from the PMK8550 ADC (m C), or None without it."""
    for label in glob.glob('/sys/bus/iio/devices/iio:device*/in_temp*_label'):
        if read(label) == 'pm8550_skin_therm':
            value = read(label[:-len('_label')] + '_input')
            if value is not None:
                return int(value) / 1000
    return None


def zone_temps():
    """{zone type: C} for every readable thermal zone."""
    temps = {}
    for zone in glob.glob('/sys/class/thermal/thermal_zone*'):
        kind, value = read(f'{zone}/type'), read(f'{zone}/temp')
        if kind and value and value.lstrip('-').isdigit():
            temps[kind] = int(value) / 1000
    return temps


def inputs():
    """(skin estimate C or None, source, hottest junction C or None)."""
    temps = zone_temps()
    junction = max((t for k, t in temps.items() if k.startswith(('cpu', 'gpuss'))),
                   default=None)
    skin = skin_thermistor()
    if skin is not None:
        return skin, 'skin thermistor', junction
    battery = temps.get('qcom-battmgr-bat')
    return battery, 'battery', junction


def write(path, value):
    try:
        with open(path, 'w') as f:
            f.write(str(value))
        return True
    except OSError as e:
        print(f'skin guard: {path}: {e}', flush=True)
        return False


written = {}


def apply(level):
    """Set the level's limits where they differ from what was last written.
    scaling_max_freq reads back the effective limit, which the CPU firmware
    lowers by itself near its junction limit, so it is not compared. A
    cluster whose CPUs are all offline refuses its files; it is set on a
    later poll."""
    _, little, big, gpu = LEVELS[level]
    for policy, khz in (('policy0', little), ('policy6', big)):
        path = f'{CPUFREQ}/{policy}'
        top = read(f'{path}/cpuinfo_max_freq')
        if top is None:
            continue
        want = min(int(top), khz) if khz else int(top)
        if written.get(policy) != want and write(f'{path}/scaling_max_freq', want):
            written[policy] = want
    available = read(f'{GPU}/available_frequencies')
    if available:
        steps = sorted(int(f) for f in available.split())
        allowed = [f for f in steps if gpu is None or f <= gpu] or steps[:1]
        if read(f'{GPU}/max_freq') != str(allowed[-1]):
            write(f'{GPU}/max_freq', allowed[-1])


def main():
    if '--once' in sys.argv:
        skin, source, junction = inputs()
        print(f'skin {skin} C from {source}; hottest junction {junction} C')
        return
    level, below_since = 0, None
    apply(level)

    def stop(*_):
        apply(0)
        sys.exit(0)
    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)

    while True:
        skin, source, junction = inputs()
        if skin is None:
            want = max(level, 2)
        else:
            want = 0
            while want + 1 < len(LEVELS) and skin >= LEVELS[want + 1][0]:
                want += 1
        if junction is not None and junction >= JUNCTION_BACKSTOP:
            want = max(want, BACKSTOP_LEVEL)
        if want > level:
            print(f'skin guard: {skin} C ({source}), junction {junction} C, '
                  f'level {level} -> {want}', flush=True)
            level, below_since = want, None
        elif level > want and (skin is None or skin < LEVELS[level][0] - 1.0):
            now = time.monotonic()
            below_since = below_since or now
            if now - below_since >= SETTLE:
                print(f'skin guard: {skin} C ({source}), level {level} -> {level - 1}', flush=True)
                level, below_since = level - 1, None
        else:
            below_since = None
        apply(level)
        time.sleep(POLL)


if __name__ == '__main__':
    os.nice(5)
    main()
