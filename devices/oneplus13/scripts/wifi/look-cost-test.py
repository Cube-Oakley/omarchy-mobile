#!/usr/bin/env python3
"""look-cost-test.py (on the phone, as root, on the cable, battery full): the
energy of a parked look for a network, from the USB input (the charger
feeds the whole phone while the battery is full: its current reads about
-7 mA). Off the home network (its autoconnect paused, the device
disconnected, a saved network that does not exist standing in for one out of
reach), screen off: the phone awake with the chip parked, then three looks
(suspend.py's own look_for_wifi, no network in reach), then awake with
Wi-Fi on and disconnected (scanning). Samples input voltage and current at
10 Hz. Everything is put back after. Log: /var/log/oneplus13/look-cost-*.log.
"""
import importlib.util
import os
import statistics
import subprocess
import threading
import time
from pathlib import Path

U = Path('/sys/class/power_supply/qcom-battmgr-usb')
LOG = Path(f'/var/log/oneplus13/look-cost-{time.strftime("%m%d-%H%M%S")}.log')
spec = importlib.util.spec_from_file_location(
    'adapter', '/usr/local/lib/omarchy-mobile/oneplus13/suspend.py')
adapter = importlib.util.module_from_spec(spec)
spec.loader.exec_module(adapter)
samples = []
running = True


def say(text):
    with open(LOG, 'a') as f:
        f.write(f'{time.strftime("%T")} {text}\n')


def sampler():
    while running:
        try:
            mw = int((U / 'voltage_now').read_text()) * int((U / 'current_now').read_text()) / 1e9
            samples.append((time.monotonic(), mw))
        except (OSError, ValueError):
            pass
        time.sleep(0.1)


def window(label, t0, t1):
    vals = [mw for t, mw in samples if t0 <= t < t1]
    mean = statistics.fmean(vals) if vals else 0.0
    say(f'{label}: {t1 - t0:.1f} s, {mean:.0f} mW mean, {mean * (t1 - t0) / 3600:.2f} mWh, {len(vals)} samples')
    return mean, t1 - t0


def run(*args):
    return subprocess.run(args, capture_output=True, text=True).stdout.strip()


def main():
    global running
    threading.Thread(target=sampler, daemon=True).start()
    run('/root/op13-dev/as-desktop.sh', 'omarchy-mobile-display', 'off')
    run('nmcli', 'connection', 'modify', home_con, 'connection.autoconnect', 'no')
    run('nmcli', 'connection', 'add', 'type', 'wifi', 'ifname', adapter.WIFI_IFACE,
        'con-name', 'op13-nowhere', 'ssid', 'op13-nowhere-test', 'wifi-sec.key-mgmt', 'wpa-psk',
        'wifi-sec.psk', 'not-a-real-network', 'connection.autoconnect', 'yes')
    run('nmcli', 'device', 'disconnect', adapter.WIFI_IFACE)
    time.sleep(5)
    adapter.WIFI_OFF_NETWORK.write_text(f'{time.time() - 300}\n')
    say(f'park: {adapter.park_wifi("none")}')
    time.sleep(5)
    t = time.monotonic(); time.sleep(20)
    base, _ = window('parked, awake', t, time.monotonic())
    extra = []
    for n in range(3):
        t = time.monotonic()
        looked = adapter.look_for_wifi()
        mean, secs = window(f'look {n + 1} ({looked})', t, time.monotonic())
        extra.append((mean - base) * secs / 3600)
        time.sleep(10)
    say(f'per look over parked idle: {statistics.fmean(extra):.2f} mWh '
        f'(~{statistics.fmean(extra) / 3.9:.2f} mAh at 3.9 V, before charger losses)')
    adapter.unpark_wifi()
    time.sleep(3)
    t = time.monotonic(); time.sleep(30)
    on, _ = window('Wi-Fi on, disconnected, awake', t, time.monotonic())
    say(f'Wi-Fi on and scanning over parked, awake: {on - base:.0f} mW')
    running = False
    run('nmcli', 'connection', 'modify', home_con, 'connection.autoconnect', 'yes')
    run('nmcli', 'device', 'connect', adapter.WIFI_IFACE)
    say('done')


if __name__ == '__main__':
    home_con = os.environ.get('HOME_CON')
    if not home_con:
        raise SystemExit('Set HOME_CON to the saved Wi-Fi connection to test')
    try:
        main()
    finally:
        running = False
        if adapter.wifi_parked():
            adapter.unpark_wifi()
        run('nmcli', 'connection', 'delete', 'op13-nowhere')
        run('nmcli', 'connection', 'modify', home_con, 'connection.autoconnect', 'yes')
