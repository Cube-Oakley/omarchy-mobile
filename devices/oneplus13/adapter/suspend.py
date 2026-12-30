#!/usr/bin/env python3
"""The shell's suspend adapter on the OnePlus 13 (~/.config/omarchy-mobile/suspend).

  suspend --check                         exit 0 when sleeping is safe now
  suspend --keep-dark [--wake-after S]    suspend to RAM until a wake source
                                          fires or S seconds pass; prints JSON

Suspend to RAM (`deep`, PSCI system suspend through the hypervisor): tasks
freeze, devices suspend, the firmware takes the CPUs and the SoC down. Suspend
to idle resets this SoC as soon as the CPUs take their deep idle state through
it (October 13), so it is not used. Bluetooth stays on: with its peripheral
patched (startup, October 14) the controller sleeps in band and suspends.
The RTC alarm (PMK8550) ends a timed sleep; the power key (PMK8550 PON), the
modem (its GLINK and SMP2P interrupts), Bluetooth (UART14's RX wake line,
image 58 on) and Wi-Fi are meant to wake it otherwise. The wake reason is
the interrupt in /sys/power/pm_wakeup_irq (kernels with
kernel/sleep-debug.config: test107, #163, on), named by its handler: the RTC
alarm reads `pm8xxx_rtc_alarm`. Wakes from the modem and the DSPs (IPCC and
glink messages, not armed wake interrupts) leave it empty: "unknown".

Refuses on the charger (the shell sleeps only on battery), when the kernel
offers no suspend to RAM, and on kernel builds before #114 (image 57): older
ones cut PCIe 0's power domains under the live Wi-Fi link and reset. The Gunyah watchdog is stopped across the sleep by
its driver, so a hang while suspending is not caught: test with someone at
the phone.

Under the always-on clock (the profile's ambientSleep) the panel keeps showing
it while the phone sleeps: the panel driver holds it through suspend
(panel-oneplus-aa569 ambient_hold, kernel/display/0009). Given
OMARCHY_MOBILE_MINUTE_TICK, a file the clock watches, the phone wakes a second
after each minute, writes it, gives the new minute time to reach the panel
and sleeps again, until --wake-after runs out or something else wakes it.
The clock's sensors (the pocket check: tilt, light, proximity) pause
meanwhile: the sensor hub's samples woke the phone within 12 ms of each
suspend (October 16), and the phone cannot act on them asleep.

While Android runs (Waydroid) with microG's push connection up, its
connections ride mobile data through the sleep, as on the Pixel: a packet
over Wi-Fi cannot wake this phone (wireless.md), while one over mobile data
wakes it through the IPA (scripts/data-wake-test.sh). Wi-Fi itself stays on
and on the network through the sleep (WoWLAN, start-native-wifi.sh), so it
is there the moment the phone wakes (turning it off for the sleep cost 10
to 16 s to rejoin at every wake, October 20): only Android's traffic moves,
by a routing rule for its subnet onto mobile data (not with the hotspot on,
and only with mobile data up). The sleep closes Android's
connections so its apps open them again over mobile data, waits for that
traffic to settle, and wakes every PUSH_KEEPALIVE seconds while microG's
push connection is up (Android's own alarms cannot wake the phone from the
container). A wake with mobile data packets reads "network". Without that
connection nothing changes: Android's apps keep no connections of their own
while it dozes (its screen asleep out of sight), so closing them only kept
the phone up 20 s waiting (October 16, Android without microG's push).
Android's traffic goes back onto Wi-Fi when the screen lights (power key,
or the display hook's --wifi-back) or for a background check over Wi-Fi.

A Wi-Fi firmware crash during a sleep (October 20) shows on the wake as
ath12k's peach_fw_dead: the call ends there, wifi-recover.sh reloads the
driver in the background ("wifi": "reloading"), and --check refuses to
sleep until it is done.
"""
import argparse
import contextlib
import fcntl
import json
import os
from pathlib import Path
import signal
import stat
import subprocess
import sys
import time

POWER = Path('/sys/power')
PANEL = Path('/sys/module/panel_oneplus_aa569/parameters')
# The new minute's frame: the clock redraws and the compositor draws it (GPU
# interrupts), then the display controller sends it at the panel's next
# refresh (1 Hz in the always-on mode): its interrupts (the TE read pointer,
# then frame done) after the GPU's. Resuming shows the frame already there
# without the GPU, so the order tells the new one. (The DSI host's own
# interrupt is for commands: command-mode frames do not raise it.)
REDRAW_WAIT = 4.0
REDRAW_IRQS = ('gpu-irq', 'msm-kms')
# Most wakes come through the PDC with no interrupt in pm_wakeup_irq: a
# wake is put down to the first of these that fired across the sleep (none
# fires just because the phone resumed). Others that fired once or twice
# are kept in the record as leads.
WAKE_IRQS = (('power-key', 'pmic_pwrkey'), ('alarm', 'pm8xxx_rtc_alarm'),
             ('bluetooth', '898000.serial:wakeup'))
GPU_QUIET = 0.2
# A suspend that a wake event aborted (EBUSY: "Wakeup pending") is tried again
# this many times in a row before the call returns.
BUSY_RETRIES = 3
# The sensor service stops a sensor's stream once its last client is gone;
# the hub still sent samples for a moment (an early wake just after a pause).
SENSOR_SETTLE = 1.5
# Dark under the always-on clock (face down or in a pocket: ambient-sleep),
# its sensors are let go as under the clock itself, and every this many
# seconds they come back for a moment (PICKUP_LOOK at most) so that a phone
# picked up or taken out brings the clock back. Left streaming, the sensor
# hub's samples ended every suspend at once: unplugged face down after the
# alarm, the phone slept 9 s in 53 minutes (October 20).
PICKUP_EVERY = 60
# Long enough for the clock's sensors to come back and answer: at 3 s a
# slow start lost the look, the phone slept again, and a pocket pull waited
# for the next movement or minute (up to ~10 s, October 22).
PICKUP_LOOK = 5.0
# Whether the phone is moving (adapter/sensors/oneplus13-motion.py; missing
# while its detector is not running). Lying still, it has not been picked
# up: no look each minute then, and one as soon as it moves (the hub wakes
# the phone for that).
MOTION = Path('/run/omarchy-mobile/motion.json')
# After a wake through the sensor DSP, how long the service has to say the
# phone moved (it thaws with everything else).
MOTION_WAIT = 0.6
RTC = Path('/sys/class/rtc/rtc0')
WAKEUP = Path('/sys/class/wakeup')
# A Wi-Fi scan still running as the phone went to sleep came back as "resume
# with hardware scan still in progress", ahead of the firmware failing in
# that resume on October 20 and 22 (on the 22nd the driver then oopsed in the
# resume, and the phone stayed hung until a forced reset). A sleep waits for
# a running scan to end (wpa_supplicant's Scanning), SCAN_WAIT at most.
SCAN_WAIT = 8.0
# The longest wait for a driver still handling an event before a sleep
# (reading wakeup_count waits for it). A source held longer is no event
# being handled but a driver that keeps it (as before the handshake, the
# phone then sleeps anyway, and says which).
EVENT_WAIT = 2
SUPPLIES = Path('/sys/class/power_supply')
# Interrupt handler names to wake kinds the shell knows.
KINDS = (
    ('power-key', ('pwrkey', 'pon', 'resin', 'gpio-keys', 'gpio_keys')),
    ('alarm', ('rtc', 'alarm')),
    ('modem', ('glink', 'smp2p', 'ipcc', 'q6v5', 'mpss', 'modem', 'qrtr')),
    ('network', ('ath12k', 'wlan', 'pcie', 'mhi', 'ipa')),
    ('bluetooth', ('bluetooth', 'hci', 'btqca', 'uart', '898000.serial')),
    # The touchscreen, under the always-on clock with its fingerprint sensor.
    ('touch', ('oneplus13-touch',)),
)
# First kernel build with PCIe 0's GDSCs in retention (kernel/power/0005).
MIN_BUILD = 114
# The camera block's top power domain, as the stock camera driver's regulator.
CAMERA_GDSC = 'cam_cc_titan_top_gdsc'
# Android (Waydroid) and its push connections (the Pixel's adapter's).
ANDROID_LXC = ['lxc-info', '-P', '/var/lib/waydroid/lxc', '-n', 'waydroid', '-pH']
DATA_IFACE = 'qmapmux0.0'
WIFI_IFACE = 'wlp1s0'
PUSH_PORT = 5228
# Wi-Fi turned off for a sleep, to be turned on again (the display hook).
# Android's traffic on mobile data for a sleep (the display hook looks for
# this file). Written by a version that turned the Wi-Fi radio off instead,
# it holds only the time.
WIFI_SLEPT = Path('/run/oneplus13-sleep-wifi')
# The Wi-Fi firmware crashed (ath12k, October 20): the driver says so here
# (1 while it saves the crash dump, then 2), leaves the chip alone, and
# wifi-recover.sh reloads it.
WIFI_DEAD = Path('/sys/module/ath12k/parameters/peach_fw_dead')
WIFI_RECOVER = Path(__file__).with_name('wifi-recover.sh')
WIFI_RECOVER_LOCK = Path('/run/oneplus13-wifi-recover.lock')
WIFI_RECOVER_GAVE_UP = Path('/run/oneplus13-wifi-recover.gave-up')
# Off a network the chip is parked: Wi-Fi soft-blocked and the chip powered
# off while awake (ath12k peach_park), so no firmware runs through the sleeps
# (the crash came in WoW off a network) and no boot holds a wake (1.1 s each).
# After WIFI_OFF_FOR seconds off a network; a look for one every
# WIFI_LOOK_EVERY (about 0.6 mAh each: 8 s at 1.2 W, October 21): until the
# first scan after the boot is in (about 7 s, at most WIFI_LOOK_SCAN), and
# when a saved network is in it WIFI_LOOK_WAIT to join it; none at all
# without a saved network. Back on when the screen lights (the display
# hook's --wifi-back). Wi-Fi the owner turned off is parked at once and
# stays so until it is turned on (the adapter's `wifi on`, wifi-adapter.py).
# With "known places only" (WIFI_SETTINGS) there are no timed looks: while
# on a saved network the phone learns the cell towers it is on (WIFI_PLACES:
# the modem's serving cell, its tower, so a sector or band change at home
# still counts; kept on the phone only), and away from them Wi-Fi stays off,
# no scanning, until it is turned on; back at such a tower a look comes at
# the next wake (the same tower again after WIFI_PLACE_RETRY).
WIFI_PARK = Path('/sys/module/ath12k/parameters/peach_park')
WIFI_PARKED = Path('/run/oneplus13-wifi-parked')  # "TIME away|off|idle"
WIFI_SETTINGS = Path('/var/lib/omarchy-mobile/oneplus13/wifi.json')
WIFI_PLACES = Path('/var/lib/omarchy-mobile/oneplus13/wifi-places.json')
WIFI_PLACE_LOOK = Path('/run/oneplus13-wifi-place-look')  # "TIME SITE"
WIFI_PLACE_RETRY = 1800
WIFI_PLACE_CHECK = 300  # the tower asked at most this often in a sleep
WIFI_PLACES_MAX = 64
WIFI_OFF_NETWORK = Path('/run/oneplus13-wifi-off-network')
WIFI_PARK_LOCK = Path('/run/oneplus13-wifi-park.lock')
# DDR sleep follows the park (October 23). With the SoCCP parked at boot
# (start-native-power.sh) DDR can sleep and CX collapse, but a powered Wi-Fi
# chip behind a root port in D3 resets the SoC about 30 s into the sleep. So
# each sleep: the chip parked (or no driver on it), the root port may reach
# D3 and the 1 kBps DDR floor goes; otherwise the floor holds and the port
# stays up, the sleep everyday use had before.
# The SoCCP must be in D3 (0x8) as DDR goes down: out of it, a later wake
# from DDR low power hangs and the SoC resets (10:18, October 23). Each CX
# collapse wakes it (0x1 just after); sometimes it parks itself again,
# sometimes it stays out (0x1, or D1 at 0x4). The floor then holds. Asking
# it for D3 by hand (soccp-ctl) parked it, but a quiet sleep after such a
# request reset the SoC (13:13), so the gate only looks.
# The SoCCP's state: the remoteproc driver's (qcom_soccp_pas) or, on images
# without its node, the bring-up tool's.
# With qcom_soccp_pas's park on, the driver itself parks the SoCCP again at
# each suspend's prepare (as stock's rproc_set_state, with its votes held),
# or keeps its own DDR vote for that sleep: the gate need not wait for D3.
SOCCP_PARK = Path('/sys/module/qcom_soccp_pas/parameters/park')
SOCCP_STATE = next((p for p in (Path('/sys/module/qcom_soccp_pas/parameters/soccp_dstate'),
                                Path('/sys/module/soccp_ctl/parameters/state')) if p.exists()),
                   Path('/sys/module/soccp_ctl/parameters/state'))
PCI_D3 = Path('/sys/module/pci_d3_root/parameters/allow')
DDR_FLOOR = Path('/sys/module/icc_hold')
WIFI_BOUND = Path('/sys/bus/pci/drivers/ath12k_wifi7_pci/0000:01:00.0')
WIFI_OFF_FOR = 120
# On a network but dark this long (nights, a desk), the chip is parked too
# ('idle'): staying associated through sleep costs about 12 mA (October 22:
# 44 mA asleep against 32 with Wi-Fi off). The lit screen boots it again
# (about 1 s, then NetworkManager rejoins in 7-14 s; mobile data carries
# everything meanwhile). The owner's choice: 15 minutes.
WIFI_IDLE_FOR = int(os.environ.get('OP13_WIFI_IDLE_FOR', 900))
# When the screen went dark, as the first sleep after it found; the display
# hook removes it as the screen lights.
DARK_SINCE = Path('/run/oneplus13-dark-since')
WIFI_LOOK_EVERY = 1800
WIFI_LOOK_SCAN = 10
WIFI_LOOK_WAIT = 25
ANDROID_NET = '192.168.240.0/24'
ANDROID_BRIDGE = 'waydroid0'
ANDROID_TABLE = '7701'
# Apps reconnect within seconds of their sockets closing (microG 5.3 s on
# the Pixel).
PUSH_RECONNECT_WAIT = 20
# microG's heartbeat keeps the carrier's NAT from dropping its connection;
# Android's alarms cannot wake the phone, so it wakes this often while the
# connection is up and stays up this long for the alarms due meanwhile.
PUSH_KEEPALIVE = 600
PUSH_KEEPALIVE_HOLD = 5
# Mobile data quiet this long (at most the second value) before the first
# sleep after the move: a modem still sending wakes each sleep at once.
DATA_QUIET = 3
DATA_SETTLE_MAX = 15


def read(path, default=''):
    try:
        return Path(path).read_text().strip()
    except OSError:
        return default


def charging():
    # The supplies' online flags only: this battery manager's status does not
    # follow the cable (October 15: "Discharging" in 468 of 487 samples taken
    # plugged in and charging, "Charging" unplugged during a wake test, which
    # refused every sleep).
    for supply in SUPPLIES.glob('*'):
        kind = read(supply / 'type')
        if kind in ('USB', 'Mains', 'Wireless') and read(supply / 'online') == '1':
            return supply.name
    return None


def kernel_build():
    version = read('/proc/sys/kernel/version')
    try:
        return int(version.split()[0].lstrip('#'))
    except (IndexError, ValueError):
        return 0


def runtime():
    return Path(os.environ.get('XDG_RUNTIME_DIR', '/run/user/0'))


def screen_state():
    return read(runtime() / 'omarchy-mobile/screen')


def sensor_clients(proc=Path('/proc')):
    """A monitor-sensor still running (a zombie left by its parent is not)."""
    for stat in proc.glob('[0-9]*/stat'):
        try:
            text = stat.read_text()
        except OSError:
            continue
        name, _, rest = text.partition('(')[2].rpartition(')')
        if name == 'monitor-sensor' and rest.split()[:1] != ['Z']:
            return True
    return False


def write_session_file(path, text):
    """A file in the session's runtime folder, written as root: never through
    a link the session's account may have put there, only a regular file,
    and that account's (it removes and rewrites them too)."""
    path = Path(path)
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_NOFOLLOW | os.O_CLOEXEC, 0o644)
    try:
        if not stat.S_ISREG(os.fstat(fd).st_mode):
            raise OSError(f'{path} is not a regular file')
        owner = os.stat(path.parent)
        os.fchown(fd, owner.st_uid, owner.st_gid)
        os.write(fd, text.encode())
    finally:
        os.close(fd)


def pause_sensors(pause):
    """The always-on clock's sensors let go while the phone sleeps, under the
    clock or dark under it (omarchy-mobile-ambient watches the file), and
    back after. The hub's last samples settle only when there were any."""
    path = runtime() / 'omarchy-mobile-sensors-paused'
    if not pause:
        path.unlink(missing_ok=True)
        return
    try:
        write_session_file(path, f'{os.getpid()}\n')
    except OSError:
        return
    if not sensor_clients():
        return
    deadline = time.monotonic() + 3
    while sensor_clients() and time.monotonic() < deadline:
        time.sleep(0.1)
    time.sleep(SENSOR_SETTLE)


def clock_asleep():
    """Dark under the always-on clock: face down or in a pocket."""
    return (runtime() / 'omarchy-mobile-ambient-asleep').exists() and screen_state() != 'ambient'


def motion_state(path=None):
    """The motion service's word, {'moving': bool, 'since': CLOCK_BOOTTIME
    seconds}, or None while it is not running."""
    try:
        data = json.loads((path or MOTION).read_text())
    except (OSError, ValueError):
        return None
    return data if isinstance(data, dict) and isinstance(data.get('moving'), bool) else None


def lying_still():
    state = motion_state()
    return state is not None and not state['moving']


def moved_since(start, wait=MOTION_WAIT):
    """The motion service's word if it changed after START (CLOCK_BOOTTIME),
    given up to WAIT to say so; else None."""
    deadline = time.monotonic() + wait
    while True:
        state = motion_state()
        if state is not None and state.get('since', 0) >= start:
            return state
        if time.monotonic() >= deadline:
            return None
        time.sleep(0.05)


def look_for_pickup():
    """The clock's sensors back for a moment: True when it woke the clock
    (picked up, or out of the pocket), else they are let go again."""
    pause_sensors(False)
    deadline = time.monotonic() + PICKUP_LOOK
    while time.monotonic() < deadline:
        time.sleep(0.2)
        if screen_state() in ('ambient', 'on'):
            return True
    pause_sensors(True)
    return False


def panel_holds():
    """The panel keeps the always-on display through suspend."""
    return read(PANEL / 'ambient_hold', '0') not in ('', '0') and read(PANEL / 'ambient', '0') != '0'


def camera_running(regulators=Path('/sys/class/regulator')):
    """The camera block is powered: the stock camera driver holds its top
    GDSC (as a regulator) from a session's start to its end. genpd's own view
    of that domain reads off throughout, so it cannot tell."""
    for reg in regulators.glob('regulator.*'):
        if read(reg / 'name') == CAMERA_GDSC:
            return read(reg / 'state') == 'enabled'
    return False


def wifi_dead():
    return read(WIFI_DEAD) not in ('', '0', 'N')


def wifi_link(ssid=False):
    """The Wi-Fi signal going into a sleep (dBm), 'none' when not on a
    network: the log's record of the conditions a firmware crash came in.
    With ssid, (signal, SSID)."""
    out = run('iw', 'dev', WIFI_IFACE, 'link', timeout=3)
    signal, name = (None if not out else 'none'), ''
    for line in out.splitlines():
        key, _, value = line.strip().partition(':')
        if key == 'signal':
            try:
                signal = int(value.split()[0])
            except (IndexError, ValueError):
                signal = None
        elif key == 'SSID':
            name = value.strip()
    return (signal, name) if ssid else signal


def wifi_settings():
    """The owner's choices (Settings, through wifi-adapter.py)."""
    try:
        data = json.loads(WIFI_SETTINGS.read_text())
    except (OSError, ValueError):
        data = {}
    if not isinstance(data, dict):
        data = {}
    return {key: data.get(key) is True for key in ('known_places_only', 'scan_privacy')}


def write_root_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + '.tmp')
    tmp.write_text(json.dumps(data) + '\n')
    os.chmod(tmp, 0o600)
    tmp.replace(path)


def serving_sites():
    """The towers of the modem's serving cells, as 'PLMN:nr|lte:SITE' (a 5G
    cell's gNB, its NCI without the 12 cell bits, and an LTE cell's eNB,
    its ECI without the 8), or None: a 20 ms QMI question to the modem."""
    out = run('qmicli', '-d', 'qrtr://0', '--nas-get-cell-location-info', timeout=5)
    sites, rat, plmn = set(), None, None
    for line in out.splitlines():
        if not line.startswith('\t'):
            rat = 'nr' if line.startswith('5GNR cell') else 'lte' if line.startswith('Intrafrequency LTE') else None
            plmn = None
            continue
        key, _, value = line.strip().partition(':')
        value = value.strip().strip("'")
        if rat and key == 'PLMN':
            plmn = value
        elif rat and plmn and key == 'Global Cell ID' and value.isdigit():
            sites.add(f'{plmn}:{rat}:{int(value) >> (12 if rat == "nr" else 8)}')
    return frozenset(sites) or None


def known_sites():
    try:
        sites = json.loads(WIFI_PLACES.read_text()).get('sites', {})
    except (OSError, ValueError, AttributeError):
        return {}
    return sites if isinstance(sites, dict) else {}


def learn_place(ssid, sites, now=None):
    """On a saved network: its towers are a known place (the WIFI_PLACES_MAX
    most recent kept). Writes only for something new, or hourly."""
    if not ssid or not sites:
        return False
    now = time.time() if now is None else now
    known = known_sites()
    changed = False
    for site in sites:
        entry = known.get(site) if isinstance(known.get(site), dict) else {}
        ssids = [name for name in entry.get('ssids', []) if isinstance(name, str)]
        if ssid in ssids and now - entry.get('seen', 0) < 3600:
            continue
        known[site] = {'ssids': ssids if ssid in ssids else ssids + [ssid], 'seen': now}
        changed = True
    if not changed:
        return False
    for old in sorted(known, key=lambda site: known[site].get('seen', 0))[:max(0, len(known) - WIFI_PLACES_MAX)]:
        del known[old]
    write_root_json(WIFI_PLACES, {'sites': known})
    return True


def known_site_here(sites=None):
    """A known tower the modem is on now, or None."""
    sites = serving_sites() if sites is None else sites
    return next((site for site in sorted(sites or ()) if site in known_sites()), None)


def wifi_recovering():
    """wifi-recover.sh holds its lock while it reloads the driver."""
    try:
        with open(WIFI_RECOVER_LOCK, 'a') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        return True
    except OSError:
        pass
    return False


@contextlib.contextmanager
def park_lock():
    """One park, unpark or look at a time (the display hook's --wifi-back
    runs beside the sleeps)."""
    try:
        lock = open(WIFI_PARK_LOCK, 'a')
    except OSError:
        yield
        return
    with lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def wifi_parked():
    return read(WIFI_PARK) == 'Y'


def park_record():
    """(since, reason) of our park: 'away' off a network, 'off' turned off."""
    fields = read(WIFI_PARKED).split()
    try:
        return float(fields[0]), fields[1] if len(fields) > 1 else 'away'
    except (IndexError, ValueError):
        return None, None


def park_reason():
    return park_record()[1] if wifi_parked() else None


def wifi_block(block, ieee80211=Path('/sys/class/ieee80211')):
    """Soft-blocks (or unblocks) the Wi-Fi radio: its interface goes down,
    and the block is gone after a restart or a reload."""
    for soft in ieee80211.glob('*/rfkill*/soft'):
        try:
            soft.write_text('1' if block else '0')
        except OSError:
            pass


def nm_wifi_state():
    """NetworkManager's state of the station: 'enabled'/'disabled' radio and
    the device's state number (30 disconnected, 100 activated)."""
    radio = run('nmcli', 'radio', 'wifi')
    state = run('nmcli', '-g', 'GENERAL.STATE', 'device', 'show', WIFI_IFACE).split(' ')[0]
    return radio, state


def dark_since(now):
    """When the screen went dark (this call records now if unknown)."""
    try:
        return float(read(DARK_SINCE) or 'x')
    except ValueError:
        with contextlib.suppress(OSError):
            DARK_SINCE.write_text(f'{now}\n')
        return now


def park_wifi(link, now=None):
    """Parks the chip once Wi-Fi has been off a network for WIFI_OFF_FOR
    seconds (the time first seen off is kept), at once when the owner
    turned Wi-Fi off, or on a network once the screen has been dark for
    WIFI_IDLE_FOR; returns what it did."""
    now = time.time() if now is None else now
    if not WIFI_PARK.exists() or wifi_parked() or wifi_dead():
        return None
    dark = now - dark_since(now)
    state = nm_wifi_state() if link == 'none' and not hotspot_on() else None
    if isinstance(link, int) and dark >= WIFI_IDLE_FOR and not hotspot_on():
        reason = 'idle'
    elif state is not None and state[0] == 'disabled':
        reason = 'off'  # NetworkManager has the radio blocked already
    elif state == ('enabled', '30'):
        reason = 'away'
        try:
            since = float(read(WIFI_OFF_NETWORK) or 'x')
        except ValueError:
            WIFI_OFF_NETWORK.write_text(f'{now}\n')
            return None
        if now - since < WIFI_OFF_FOR:
            return None
    else:
        WIFI_OFF_NETWORK.unlink(missing_ok=True)
        return None
    wifi_block(True)
    wait_for(lambda: read(Path('/sys/class/net') / WIFI_IFACE / 'operstate') != 'up', 3)
    for _ in range(6):
        try:
            WIFI_PARK.write_text('1')
            break
        except OSError:
            time.sleep(0.5)
    if not wifi_parked():
        if reason in ('away', 'idle'):
            wifi_block(False)
        return 'not parked'
    WIFI_PARKED.write_text(f'{now} {reason}\n')
    WIFI_OFF_NETWORK.unlink(missing_ok=True)
    return {'away': 'parked', 'idle': 'parked (idle)'}.get(reason, 'parked (turned off)')


def ddr_floor(hold):
    """Holds the DDR floor and refuses the root port D3 (HOLD), or releases
    both while the SoCCP is parked, else holds them. True when released, None
    in a boot without DDR sleep. OP13_DDR_IGNORE_SOCCP=1 (tests only)
    releases them whatever the SoCCP's state."""
    if not PCI_D3.exists():
        return None
    release = not hold and (read(SOCCP_STATE) == '0x8' or read(SOCCP_PARK) == 'Y'
                            or os.environ.get('OP13_DDR_IGNORE_SOCCP') == '1')
    try:
        if release:
            if DDR_FLOOR.exists():
                run('rmmod', 'icc_hold')
            PCI_D3.write_text('1')
        else:
            PCI_D3.write_text('0')
            if not DDR_FLOOR.exists():
                run('insmod', f'/opt/oneplus13-audio/root/lib/modules/{os.uname().release}/extra/icc-hold.ko',
                    'dev=1c00000.pcie', 'path=pcie-mem', 'avg=1', 'peak=1')
    except OSError:
        return False
    return release and not DDR_FLOOR.exists()


def ddr_sleep_gate():
    """Before each sleep: 'ddr' when DDR may sleep, 'floor' while the chip is
    on, 'floor, soccp STATE' when the SoCCP would not park, None in a boot
    without DDR sleep."""
    off = wifi_parked() or not WIFI_BOUND.exists()
    released = ddr_floor(not off)
    if released is None:
        return None
    if released:
        return 'ddr'
    return f'floor, soccp {read(SOCCP_STATE) or "?"}' if off else 'floor'


def unpark_wifi():
    """Boots the parked chip (about 1.1 s) and unblocks Wi-Fi. A boot that
    fails marks the firmware dead: the driver is reloaded."""
    if not wifi_parked():
        WIFI_PARKED.unlink(missing_ok=True)
        return None
    ddr_floor(True)  # before the chip is on
    try:
        WIFI_PARK.write_text('0')
    except OSError:
        pass
    wifi_block(False)
    WIFI_PARKED.unlink(missing_ok=True)
    WIFI_OFF_NETWORK.unlink(missing_ok=True)
    return 'unparked' if not wifi_parked() else 'unpark failed'


def saved_ssids():
    """The networks NetworkManager joins by itself."""
    names = [line.split(':')[0] for line in
             run('nmcli', '-t', '-f', 'NAME,TYPE,AUTOCONNECT', 'connection', 'show').splitlines()
             if line.endswith(':802-11-wireless:yes')]
    return {run('nmcli', '-g', '802-11-wireless.ssid', 'connection', 'show', name)
            for name in names} - {''}


def visible_ssids():
    return {line.replace('\\:', ':') for line in
            run('nmcli', '-t', '-f', 'SSID', 'device', 'wifi', 'list', '--rescan', 'no').splitlines()} - {''}


def nm_last_scan():
    """When NetworkManager's last scan of the station finished (ms of
    CLOCK_BOOTTIME), or None."""
    path = run('busctl', 'call', 'org.freedesktop.NetworkManager', '/org/freedesktop/NetworkManager',
               'org.freedesktop.NetworkManager', 'GetDeviceByIpIface', 's', WIFI_IFACE).split(' ')[-1]
    out = run('busctl', 'get-property', 'org.freedesktop.NetworkManager', path.strip('"'),
              'org.freedesktop.NetworkManager.Device.Wireless', 'LastScan').split()
    try:
        return int(out[1])
    except (IndexError, ValueError):
        return None


def look_for_wifi():
    """Parked for WIFI_LOOK_EVERY: Wi-Fi on until the first scan is in, and
    long enough to join when a saved network is in it; parked again (and
    the time kept) when none is in reach. Without a saved network, no look."""
    saved = saved_ssids()
    if not saved:
        WIFI_PARKED.write_text(f'{time.time()} away\n')
        return 'no saved network'
    started = time.clock_gettime(time.CLOCK_BOOTTIME) * 1000
    if unpark_wifi() != 'unparked':
        return 'unpark failed'
    wait_for(lambda: (nm_last_scan() or 0) > started, WIFI_LOOK_SCAN)
    if saved & visible_ssids() and wait_for(lambda: nm_wifi_state()[1] == '100', WIFI_LOOK_WAIT):
        return 'joined'
    WIFI_OFF_NETWORK.write_text(f'{time.time() - WIFI_OFF_FOR}\n')
    return 'none in reach, ' + (park_wifi('none') or 'not parked')


def wifi_look_due(now=None):
    """A timed look: parked away from a network, not "known places only"."""
    now = time.time() if now is None else now
    since, reason = park_record()
    if not wifi_parked() or reason != 'away' or wifi_settings()['known_places_only']:
        return False
    return since is None or now - since >= WIFI_LOOK_EVERY


def place_look_due(now=None, sites=None):
    """Known places only: a look when the phone is back at a tower where it
    was on a network before, not again at the same one for WIFI_PLACE_RETRY."""
    now = time.time() if now is None else now
    if not wifi_parked() or park_reason() != 'away' or not wifi_settings()['known_places_only']:
        return False
    site = known_site_here(sites)
    if site is None:
        return False
    last = read(WIFI_PLACE_LOOK).split()
    try:
        if len(last) == 2 and last[1] == site and now - float(last[0]) < WIFI_PLACE_RETRY:
            return False
    except ValueError:
        pass
    WIFI_PLACE_LOOK.write_text(f'{now} {site}\n')
    return True


def nm_wifi_wanted(state=Path('/var/lib/NetworkManager/NetworkManager.state')):
    """The owner's Wi-Fi switch: NetworkManager keeps it apart from our
    radio block ("disabled by radio killswitch" leaves it as it was)."""
    for line in read(state).splitlines():
        if line.startswith('WirelessEnabled='):
            return line.split('=', 1)[1].strip().lower() != 'false'
    return True


def wifi_back_ok():
    """The lit screen boots a chip parked away from a network, unless known
    places only and the phone is not at one. Turned off, it stays parked
    until turned on (here too when turned on past the adapter)."""
    reason = park_reason()
    if reason is None:
        return False
    if not nm_wifi_wanted():
        if reason == 'away':
            WIFI_PARKED.write_text(f'{park_record()[0]} off\n')
        return False
    if reason in ('off', 'idle'):
        return True
    return not wifi_settings()['known_places_only'] or known_site_here() is not None


def recover_wifi():
    """Reloads the Wi-Fi driver in the background. The lock taken here goes
    to the script, so the next check already refuses to sleep. After three
    reloads in an hour the script gives up until a restart."""
    if WIFI_RECOVER_GAVE_UP.exists():
        return 'off until a restart'
    try:
        lock = open(WIFI_RECOVER_LOCK, 'a')
    except OSError as e:
        return f'not reloaded: {e}'
    with lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return 'reloading'
        try:
            subprocess.Popen([str(WIFI_RECOVER)], stdin=subprocess.DEVNULL,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                             start_new_session=True, pass_fds=(lock.fileno(),),
                             env=dict(os.environ, WIFI_RECOVER_LOCK_FD=str(lock.fileno())))
        except OSError as e:
            return f'not reloaded: {e}'
    return 'reloading'


def check():
    if 'deep' not in read(POWER / 'mem_sleep') or 'mem' not in read(POWER / 'state'):
        return 'no suspend to RAM in this kernel'
    if kernel_build() < MIN_BUILD:
        return f'kernel build {kernel_build()} predates the PCIe suspend fix (#{MIN_BUILD})'
    # Not for tests either: suspending under a live session leaves the camera
    # block on ("cam_cc_titan_top_gdsc status stuck at 'on'", October 18).
    if camera_running():
        return 'the camera is running'
    # Its firmware boots and calibrates meanwhile; not under a suspend.
    if wifi_recovering():
        return 'Wi-Fi is restarting after a firmware crash'
    # Tests on the cable: for one call (the environment), or for every caller
    # (the file; the shell's own sleep loop then sleeps on the charger too).
    if os.environ.get('OP13_SUSPEND_ALLOW_CHARGING') == '1' or \
            os.path.exists('/run/oneplus13-suspend-allow-charging'):
        return None
    supply = charging()
    if supply:
        return f'on the charger ({supply})'
    if screen_state() == 'ambient' and not panel_holds():
        return 'the panel would not keep the always-on display through sleep'
    return None


def irq_name(irq):
    base = Path('/sys/kernel/irq') / str(irq)
    parts = [read(base / name) for name in ('actions', 'chip_name', 'name')]
    return ' '.join(p for p in parts if p) or f'irq {irq}'


def kind_of(name):
    lowered = name.lower()
    for kind, words in KINDS:
        if any(word in lowered for word in words):
            return kind
    return None


def wakeup_counts(path=WAKEUP):
    """Each wakeup source's events so far, by name."""
    counts = {}
    try:
        entries = list(path.iterdir())
    except OSError:
        return counts
    for entry in entries:
        name, count = read(entry / 'name'), read(entry / 'event_count')
        if name and count.isdigit():
            counts[name] = counts.get(name, 0) + int(count)
    return counts


def risen(before, after):
    """The wakeup sources with new events, the most first."""
    grown = {name: count - before.get(name, 0) for name, count in after.items() if count > before.get(name, 0)}
    return sorted(grown, key=lambda name: -grown[name])


class EventWait(Exception):
    pass


def held_sources(path=WAKEUP):
    """The wakeup sources active now."""
    try:
        entries = list(path.iterdir())
    except OSError:
        return []
    return sorted(read(e / 'name') for e in entries if read(e / 'active_time_ms', '0') not in ('', '0'))


def claim_sleep():
    """The kernel's handshake before a sleep, as Android's suspend makes it:
    reading wakeup_count waits while a driver still handles an event, and
    writing it back makes the sleep give up on any event after that, rather
    than leave it unhandled until the next wake. 'claimed'; 'event' when one
    came in between; 'held' when a source is still active after EVENT_WAIT."""
    def give_up(*_):
        raise EventWait()
    old = signal.signal(signal.SIGALRM, give_up)
    signal.setitimer(signal.ITIMER_REAL, EVENT_WAIT)
    try:
        count = (POWER / 'wakeup_count').read_text().strip()
    except EventWait:
        return 'held'
    except OSError:
        return 'event'
    finally:
        signal.setitimer(signal.ITIMER_REAL, 0)
        signal.signal(signal.SIGALRM, old)
    try:
        (POWER / 'wakeup_count').write_text(count)
    except OSError:
        return 'event'
    return 'claimed'


def wifi_scanning():
    """wpa_supplicant says the Wi-Fi interface is scanning (False when it or
    the interface is not there: a parked chip)."""
    path = run('busctl', '--system', 'call', 'fi.w1.wpa_supplicant1', '/fi/w1/wpa_supplicant1',
               'fi.w1.wpa_supplicant1', 'GetInterface', 's', WIFI_IFACE, timeout=3)
    if not (path.startswith('o "') and path.endswith('"')):
        return False
    return run('busctl', '--system', 'get-property', 'fi.w1.wpa_supplicant1', path[3:-1],
               'fi.w1.wpa_supplicant1.Interface', 'Scanning', timeout=3) == 'b true'


def wait_scan(limit=SCAN_WAIT):
    """Seconds spent waiting for a running Wi-Fi scan to end (0 for none)."""
    start = time.monotonic()
    if not wifi_scanning():
        return 0.0
    while time.monotonic() - start < limit:
        time.sleep(0.25)
        if not wifi_scanning():
            break
    return time.monotonic() - start


def sleep(wake_after):
    scan_wait = wait_scan()
    if wake_after:
        (RTC / 'wakealarm').write_text('0')
        (RTC / 'wakealarm').write_text(f'+{int(wake_after)}')
    before, irqs = wakeup_counts(), irq_counts(None)
    started = time.monotonic()
    started_boot = time.clock_gettime(time.CLOCK_BOOTTIME)
    error = None
    claim = claim_sleep()
    held = held_sources() if claim == 'held' else []
    ddr = ddr_sleep_gate() if claim != 'event' else None
    if claim != 'event':
        try:
            (POWER / 'mem_sleep').write_text('deep')
            (POWER / 'state').write_text('mem')
        except OSError as e:
            error = str(e)
    slept = time.clock_gettime(time.CLOCK_BOOTTIME) - started_boot
    awake_for = time.monotonic() - started
    if wake_after:
        try:
            (RTC / 'wakealarm').write_text('0')
        except OSError:
            pass
    result = {'slept': round(slept, 1), 'awake_in_call': round(awake_for, 1)}
    if ddr:
        result['ddr'] = ddr
    if scan_wait:
        result['scan_wait'] = round(scan_wait, 1)
    # The wakeup sources with new events name a wake the kernel has no
    # interrupt for (most of the "unknown" ones: October 21).
    sources = risen(before, wakeup_counts())
    if sources:
        result['wakeups'] = sources[:4]
    if held:
        result['held_by'] = held[:4]
    # An event as it went to sleep: the kernel gave up, or the handshake did.
    if claim == 'event' or (error and sources):
        result.update(woke='event', slept=0.0)
        return result
    if error:
        result.update(woke='error', error=error)
        return result
    irq = read(POWER / 'pm_wakeup_irq')
    name = irq_name(irq) if irq else ''
    kind = kind_of(name) if name else None
    if not kind and not name:
        kind, leads = irq_wake(irqs, irq_counts(None))
        kind = kind or next((k for k in map(kind_of, sources) if k), None)
        # The sensor DSP woke it, and the motion service has news: a move.
        after_adsp = irq_counts(('smp2p-adsp',))['smp2p-adsp']
        change = moved_since(started_boot) if not kind and after_adsp > irqs.get('smp2p-adsp', 0) else None
        if change:
            kind = 'motion'
            # It began to move in this sleep (it may be still again by now).
            if change.get('moved', 0) >= started_boot:
                result['moved'] = True
        if not kind and leads:
            result['irqs'] = leads
    if not kind and wake_after and slept >= wake_after - 1:
        kind = 'alarm'
    result.update(woke=kind or (name or 'unknown'), irq=irq or None, source=name or None)
    return result


def irq_counts(names=REDRAW_IRQS, path='/proc/interrupts'):
    """Interrupts by name (every one with names None)."""
    counts = dict.fromkeys(names, 0) if names is not None else {}
    try:
        header, *lines = Path(path).read_text().splitlines()
    except (OSError, ValueError):
        return counts
    cpus = len(header.split())
    for line in lines:
        fields = line.split()
        if fields and fields[0].rstrip(':').isdigit() and (names is None or fields[-1] in counts):
            counts[fields[-1]] = counts.get(fields[-1], 0) + sum(int(f) for f in fields[1:1 + cpus] if f.isdigit())
    return counts


def irq_wake(before, after):
    """(kind, leads): the WAKE_IRQS kind that fired across a sleep, and
    other interrupts that fired once or twice."""
    fired = {name: after[name] - before.get(name, 0) for name in after if after[name] > before.get(name, 0)}
    kind = next((kind for kind, name in WAKE_IRQS if name in fired), None)
    return kind, sorted(name for name, n in fired.items() if n <= 2)[:5]


def wait_redraw(before):
    """Until the new minute's frame has gone to the panel: the GPU quiet
    for GPU_QUIET (the clock and then the compositor have drawn; resuming
    may draw too) and the display controller through a frame since its last
    work. Seconds to the last GPU interrupt and to that frame (None for a
    step not seen within REDRAW_WAIT)."""
    start = time.monotonic()
    drawn = drawn_at = None
    while time.monotonic() - start < REDRAW_WAIT:
        time.sleep(0.05)
        now = irq_counts()
        if now['gpu-irq'] > (drawn or before)['gpu-irq']:
            drawn, drawn_at = now, time.monotonic() - start
        elif (drawn is not None and time.monotonic() - start - drawn_at >= GPU_QUIET
              and now['msm-kms'] >= drawn['msm-kms'] + 2):
            return drawn_at, time.monotonic() - start
    return drawn_at, None


def seconds_to_minute(now=None):
    """Seconds to a second past the next minute, at least five away."""
    now = time.time() if now is None else now
    seconds = 61 - int(now) % 60
    return seconds + 60 if seconds < 5 else seconds


def run(*args, timeout=15):
    try:
        return subprocess.run(args, capture_output=True, text=True, timeout=timeout).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return ''


def android_pid():
    """Android's init (its network namespace holds the apps' sockets); None
    while the container is not running."""
    pid = run(*ANDROID_LXC, timeout=10)
    return pid if pid.isdigit() else None


def android_ss(pid, *args):
    return run('nsenter', '-t', pid, '-n', 'ss', '-tnH', *args, timeout=10).splitlines()


OUTSIDE = '( ! dst 127.0.0.0/8 and ! dst [::1] and ! dst [::ffff:127.0.0.1] )'


def android_connections(pid):
    """Android's established connections to the outside: (local port, peer)."""
    rows = set()
    for line in android_ss(pid, 'state', 'established', OUTSIDE):
        fields = line.split()
        if len(fields) >= 4:
            rows.add((fields[2].rsplit(':', 1)[-1], fields[3]))
    return rows


def push_ports(pid):
    return {local for local, peer in android_connections(pid) if peer.endswith(f':{PUSH_PORT}')}


def uplink():
    """The interface of the default route."""
    route = run('ip', 'route', 'get', '8.8.8.8', timeout=5).split()
    return route[route.index('dev') + 1] if 'dev' in route else None


def hotspot_on():
    for line in run('nmcli', '-t', '-f', 'UUID,DEVICE', 'connection', 'show', '--active').splitlines():
        uuid, _, device = line.partition(':')
        if device == WIFI_IFACE and run('nmcli', '-g', '802-11-wireless.mode', 'connection', 'show', uuid) == 'ap':
            return True
    return False


def wait_for(check, seconds):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if check():
            return True
        time.sleep(0.5)
    return check()


def move_android(pid):
    """Closes Android's outside connections, as Android does when its network
    changes (the container sits behind NAT and never sees a change), and
    waits for its apps to open them again on the new route. 'moved' once
    they are back (microG's push connection among them, when it was up)."""
    before = android_connections(pid)
    pushed = bool(push_ports(pid))
    android_ss(pid, '-K', 'state', 'established', OUTSIDE)
    def back():
        now = android_connections(pid) - before
        return (not pushed or push_ports(pid)) and len(now) >= min(len(before), 1)
    return 'moved' if wait_for(back, PUSH_RECONNECT_WAIT) else 'reconnecting'


def data_gateway():
    """Mobile data's gateway, while it is up."""
    for line in run('ip', '-4', 'route', 'show', 'default', 'dev', DATA_IFACE, timeout=5).splitlines():
        fields = line.split()
        if 'via' in fields:
            return fields[fields.index('via') + 1]
    return None


def android_routes(on, gateway=None):
    run('ip', 'rule', 'del', 'from', ANDROID_NET, 'lookup', ANDROID_TABLE, timeout=5)
    run('ip', 'route', 'flush', 'table', ANDROID_TABLE, timeout=5)
    if on:
        run('ip', 'route', 'replace', ANDROID_NET, 'dev', ANDROID_BRIDGE, 'table', ANDROID_TABLE, timeout=5)
        run('ip', 'route', 'replace', 'default', 'via', gateway, 'dev', DATA_IFACE, 'table', ANDROID_TABLE, timeout=5)
        run('ip', 'rule', 'add', 'from', ANDROID_NET, 'lookup', ANDROID_TABLE, 'priority', ANDROID_TABLE, timeout=5)


def android_on_data():
    """Whether an earlier sleep's routing still has Android on mobile data
    (the screen has not lit since)."""
    return WIFI_SLEPT.exists() and read(WIFI_SLEPT).startswith('route')


def wifi_off():
    """Android's traffic onto mobile data for a sleep, while Wi-Fi carries
    the uplink (and stays on, on the network), is no hotspot and mobile data
    is up; whether this moved it (not when it is there from an earlier
    sleep)."""
    if android_on_data() or uplink() != WIFI_IFACE or hotspot_on():
        return False
    gateway = data_gateway()
    if not gateway:
        return False
    android_routes(True, gateway)
    WIFI_SLEPT.write_text(f'route {int(time.time())}\n')
    return True


def wifi_on():
    """Android's traffic back onto Wi-Fi after a sleep moved it, and its
    connections with it. (A file from the version that turned the radio
    off turns it on again.)"""
    if not WIFI_SLEPT.exists():
        return False
    radio = not read(WIFI_SLEPT).startswith('route')
    WIFI_SLEPT.unlink(missing_ok=True)
    android_routes(False)
    if radio:
        run('nmcli', 'radio', 'wifi', 'on')
        wait_for(lambda: uplink() == WIFI_IFACE, 30)
    pid = android_pid()
    if pid:
        move_android(pid)
    return True


def data_packets():
    try:
        stats = Path('/sys/class/net', DATA_IFACE, 'statistics')
        return int(read(stats / 'rx_packets', '0')) + int(read(stats / 'tx_packets', '0'))
    except ValueError:
        return None


def data_settle():
    """Until mobile data has been quiet for DATA_QUIET (at most
    DATA_SETTLE_MAX): the apps' reconnections done."""
    deadline = time.monotonic() + DATA_SETTLE_MAX
    last, since = data_packets(), time.monotonic()
    while time.monotonic() < deadline:
        time.sleep(0.5)
        now = data_packets()
        if now != last:
            last, since = now, time.monotonic()
        elif time.monotonic() - since >= DATA_QUIET:
            return


def push_over_data(went):
    """Before a sleep with Android's traffic routed onto mobile data (went):
    its connections onto it. The push state for the result: None without
    Android or mobile data, 'data' when they were there already (no Wi-Fi
    before this sleep)."""
    pid = android_pid()
    if not pid:
        return None
    if not went:
        return 'data' if uplink() == DATA_IFACE or android_on_data() else None
    state = move_android(pid)
    data_settle()
    return state


def sleep_loop(wake_after, tick=None, push=None):
    """Sleeps until a wake that is not its own alarm or WAKE_AFTER seconds,
    waking for each minute of the always-on clock (TICK) and for the push
    connection's keepalive (PUSH)."""
    end = time.time() + wake_after if wake_after else None
    keep_at = time.time() + PUSH_KEEPALIVE if push else None
    slept = 0.0
    ticks = busy = keeps = looks = 0
    redraws = []
    wifi_looks = []
    sites_at = 0.0
    while True:
        now = time.time()
        tick_at = now + seconds_to_minute() if tick else None
        look_at = now + PICKUP_EVERY if not tick and clock_asleep() and not lying_still() else None
        since, reason = park_record()
        timed = (wifi_parked() and reason == 'away' and since is not None
                 and not wifi_settings()['known_places_only'])
        wifi_at = since + WIFI_LOOK_EVERY if timed else None
        due = [t for t in (end, tick_at, keep_at, look_at, wifi_at) if t]
        packets = data_packets() if push else None
        result = sleep(max(1, round(min(due) - now)) if due else 0)
        slept += result['slept']
        if result['woke'] == 'error' and 'busy' in result.get('error', '').lower() and busy < BUSY_RETRIES:
            busy += 1
            time.sleep(1)
            continue
        busy = 0
        if (push and result['woke'] not in ('alarm', 'power-key') and packets is not None
                and (data_packets() or 0) > packets):
            result['woke'] = 'network'
        # Moved, dark under the clock: a look for a pickup at once.
        if result['woke'] == 'motion' and result.get('moved') and clock_asleep():
            looks += 1
            if look_for_pickup():
                result['woke'] = 'pickup'
        if result['woke'] != 'alarm' or (end is not None and end - time.time() < 5):
            break
        if wifi_dead():
            break  # Wi-Fi restarts awake (main)
        place = False
        if not wifi_look_due() and time.time() - sites_at >= WIFI_PLACE_CHECK and park_reason() == 'away':
            sites_at = time.time()
            place = place_look_due()
        if wifi_look_due() or place:
            with park_lock():
                looked = look_for_wifi()
            wifi_looks.append(looked)
        if keep_at and time.time() >= keep_at - 1:
            # Android's alarms that came due meanwhile run now.
            time.sleep(PUSH_KEEPALIVE_HOLD)
            keeps += 1
            pid = android_pid()
            keep_at = time.time() + PUSH_KEEPALIVE if pid and push_ports(pid) else None
        if look_at and time.time() >= look_at - 1:
            looks += 1
            if look_for_pickup():
                result['woke'] = 'pickup'
                break
            continue
        if not tick:
            continue  # the keepalive's alarm (the end's broke out above)
        if time.time() >= tick_at - 1:
            before = irq_counts()
            try:
                write_session_file(tick, f'{int(time.time())}\n')
            except OSError:
                pass
            ticks += 1
            drawn, sent = wait_redraw(before)
            redraws.append([None if t is None else round(t, 2) for t in (drawn, sent)])
        # Lit meanwhile (the power key in the redraw), or the clock gone.
        if screen_state() != 'ambient' or not panel_holds():
            break
    result['slept'] = round(slept, 1)
    if tick:
        result['minute_ticks'] = ticks
    if looks:
        result['pickup_looks'] = looks
    if redraws:
        result['redraws'] = redraws
    if push:
        result.update(push=push, push_keepalives=keeps)
    if wifi_looks:
        result['wifi_looks'] = wifi_looks
    return result


def wifi_back_due(result):
    """Wi-Fi again after the sleep: the screen lit, or a background check
    that runs over Wi-Fi (the shell's OMARCHY_MOBILE_CHECK_NETWORK)."""
    if screen_state() == 'on' or result.get('woke') == 'power-key':
        return True
    return (result.get('woke') == 'alarm'
            and os.environ.get('OMARCHY_MOBILE_WAKE_PURPOSE', 'check') == 'check'
            and os.environ.get('OMARCHY_MOBILE_CHECK_NETWORK', 'wifi') != 'data')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--keep-dark', action='store_true')
    ap.add_argument('--wake-after', type=int, default=0)
    ap.add_argument('--wifi-back', action='store_true',
                    help='Wi-Fi on again if a sleep turned it off (the display hook)')
    args = ap.parse_args()
    if args.wifi_back:
        with park_lock():
            unparked = unpark_wifi() if wifi_back_ok() else None
        print('wifi on' if wifi_on() or unparked else 'wifi was not off for a sleep')
        return 0
    reason = check()
    if args.check:
        if reason:
            print(reason)
            return 1
        print('ok')
        return 0
    if reason:
        print(json.dumps({'woke': 'refused', 'error': reason}), flush=True)
        return 1
    tick = os.environ.get('OMARCHY_MOBILE_MINUTE_TICK')
    tick = tick if tick and screen_state() == 'ambient' else None
    went, push, result = False, None, {'woke': 'error', 'error': 'interrupted'}
    try:
        pid = android_pid()
        if pid and push_ports(pid):
            went = wifi_off()
            push = push_over_data(went)
        # Under the clock, dark under it, or dark: streamed samples end every
        # suspend at once, so they go first whoever holds them.
        pause_sensors(True)
        with park_lock():
            looked = look_for_wifi() if wifi_look_due() or place_look_due() else None
            link, ssid = wifi_link(ssid=True)
            if isinstance(link, int) and wifi_settings()['known_places_only']:
                learn_place(ssid, serving_sites())
            parked = park_wifi(link)
        result = sleep_loop(args.wake_after, tick, push)
        if link is not None:
            result['wifi_link'] = 'parked' if wifi_parked() and link == 'none' else link
        if parked:
            result['wifi_park'] = parked
        if looked:
            result.setdefault('wifi_looks', []).insert(0, looked)
        if wifi_dead():
            result['wifi'] = recover_wifi()
    finally:
        pause_sensors(False)
        if WIFI_SLEPT.exists() and wifi_back_due(result):
            wifi_on()
    print(json.dumps(result), flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
