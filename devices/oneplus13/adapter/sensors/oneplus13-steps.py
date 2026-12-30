#!/usr/bin/env python3
"""Step counting on the OnePlus 13 (org.omarchy.Mobile.Steps, system bus).

The sensor hub's pedometer counts steps by itself (op13-pedometer, with
libssc asking the hub not to wake the phone for its events). This service
offers the same D-Bus object the Pixel's sensor proxy does, under its own
name since iio-sensor-proxy holds net.hadess.SensorProxy here:

  /org/omarchy/Mobile/Steps   org.omarchy.Mobile.Steps
    SetEnabled(b)   root or the session user
    Enabled (b), Today (u)

While STEPS_DIR/enabled exists it runs the reader and turns its running
total into rows of steps per minute in /var/lib/omarchy-mobile/steps/steps.db,
the append-only log that Settings > Activity, apps and syncs read
(overlay/mobile/steps.py), with the Pixel's schema.
"""
import os
import pwd
import signal
import sqlite3
import subprocess
import time
import uuid

import gi
gi.require_version('Gio', '2.0')
from gi.repository import Gio, GLib

NAME = 'org.omarchy.Mobile.Steps'
PATH = '/org/omarchy/Mobile/Steps'
STEPS_DIR = '/var/lib/omarchy-mobile/steps'
READER_DIR = '/opt/oneplus13-sensors/steps'
READER = os.path.join(READER_DIR, 'op13-pedometer')
SOURCE = 'oneplus13.ssc.pedometer'
XML = '''<node>
  <interface name="org.omarchy.Mobile.Steps">
    <method name="SetEnabled"><arg name="enabled" type="b" direction="in"/></method>
    <property name="Enabled" type="b" access="read"/>
    <property name="Today" type="u" access="read"/>
  </interface>
</node>'''
SCHEMA = '''
CREATE TABLE IF NOT EXISTS steps (
    id TEXT PRIMARY KEY,          -- random UUID, the same on every copy
    start_ms INTEGER NOT NULL,    -- the minute, ms since 1970 UTC
    end_ms INTEGER NOT NULL,
    count INTEGER NOT NULL,
    source TEXT NOT NULL,
    recorded_ms INTEGER NOT NULL  -- when this row was written: sync after it
);
CREATE INDEX IF NOT EXISTS steps_start ON steps(start_ms);
CREATE INDEX IF NOT EXISTS steps_recorded ON steps(recorded_ms);
CREATE TABLE IF NOT EXISTS state (key TEXT PRIMARY KEY, value TEXT NOT NULL);
'''


def session_uid():
    """The desktop user's uid (/etc/omarchy-mobile/session user=NAME), or None."""
    try:
        with open('/etc/omarchy-mobile/session') as f:
            for line in f:
                key, _, value = line.strip().partition('=')
                if key == 'user':
                    return pwd.getpwnam(value).pw_uid
    except (OSError, KeyError):
        pass
    return None


class Reader:
    """op13-pedometer as a child: its lines are running totals."""

    def __init__(self, on_total):
        self.on_total = on_total
        self.proc = None
        self.watch = None
        self.retry = None

    def start(self):
        if self.proc or self.retry:
            return
        env = dict(os.environ, LIBSSC_SUSPEND_MODE='nowakeup', LD_LIBRARY_PATH=READER_DIR)
        self.proc = subprocess.Popen([READER], stdout=subprocess.PIPE, env=env)
        channel = GLib.IOChannel.unix_new(self.proc.stdout.fileno())
        self.watch = GLib.io_add_watch(channel, GLib.PRIORITY_DEFAULT,
                                       GLib.IOCondition.IN | GLib.IOCondition.HUP, self._readable)

    def stop(self):
        if self.retry:
            GLib.source_remove(self.retry)
            self.retry = None
        if self.proc:
            proc, self.proc = self.proc, None
            GLib.source_remove(self.watch)
            proc.send_signal(signal.SIGTERM)
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()

    def _readable(self, source, condition):
        line = self.proc.stdout.readline() if self.proc else b''
        if line:
            try:
                self.on_total(int(line))
            except ValueError:
                pass
            return True
        # The reader ended (the sensor hub restarted, or it never opened).
        proc, self.proc = self.proc, None
        if proc:
            proc.wait()
            print(f'op13-pedometer exited ({proc.returncode}); again in 30 s', flush=True)
        self.retry = GLib.timeout_add_seconds(30, self._again)
        return False

    def _again(self):
        self.retry = None
        self.start()
        return False


class Steps:
    def __init__(self, bus):
        self.bus = bus
        self.bucket = None          # [minute start ms, steps]
        self.flush_timer = None
        os.makedirs(STEPS_DIR, mode=0o755, exist_ok=True)
        old = os.umask(0o022)       # readable by apps and syncs
        try:
            self.db = sqlite3.connect(os.path.join(STEPS_DIR, 'steps.db'))
            self.db.executescript(SCHEMA)
            self.db.commit()
        finally:
            os.umask(old)
        # Each reader starts its total at 0, so only its own readings compare.
        self.last_raw = None
        self.reader = Reader(self.feed)
        self.enabled = os.path.exists(os.path.join(STEPS_DIR, 'enabled'))
        info = Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0]
        bus.register_object_with_closures2(PATH, info, self._call, self._get, None)
        if self.enabled:
            self.reader.start()

    def _get(self, conn, sender, path, iface, prop):
        return {'Enabled': GLib.Variant('b', self.enabled),
                'Today': GLib.Variant('u', self.today())}.get(prop)

    def _call(self, conn, sender, path, iface, method, params, invocation):
        try:
            uid = conn.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
                                 'GetConnectionUnixUser', GLib.Variant('(s)', (sender,)),
                                 GLib.VariantType.new('(u)'), Gio.DBusCallFlags.NONE, -1, None).unpack()[0]
        except GLib.Error:
            uid = None
        if uid is None or uid not in (0, session_uid()):
            invocation.return_dbus_error('org.freedesktop.DBus.Error.AccessDenied', 'Root or the session user only')
            return
        self.set_enabled(params.unpack()[0])
        invocation.return_value(None)

    def set_enabled(self, on):
        if on == self.enabled:
            return
        flag = os.path.join(STEPS_DIR, 'enabled')
        if on:
            open(flag, 'w').close()
            self.last_raw = None
            self.reader.start()
        else:
            self.reader.stop()
            self.flush()
            os.unlink(flag)
        self.enabled = on
        self.bus.emit_signal(None, PATH, 'org.freedesktop.DBus.Properties', 'PropertiesChanged',
                             GLib.Variant('(sa{sv}as)', (NAME, {'Enabled': GLib.Variant('b', on)}, [])))

    def feed(self, raw):
        """A running total from the reader."""
        at_ms = int(time.time() * 1000)
        if self.last_raw is None or raw < self.last_raw:
            # The first reading, or a new reader: a starting point.
            self.last_raw = raw
            return
        delta = raw - self.last_raw
        self.last_raw = raw
        if delta <= 0:
            return
        minute = at_ms // 60_000 * 60_000
        if self.bucket and self.bucket[0] != minute:
            self.flush()
        if not self.bucket:
            self.bucket = [minute, 0]
        self.bucket[1] += delta
        if self.flush_timer is None:
            self.flush_timer = GLib.timeout_add_seconds(60, self._flush_later)

    def _flush_later(self):
        self.flush_timer = None
        self.flush()
        return False

    def flush(self):
        if self.bucket and self.bucket[1] > 0:
            start = self.bucket[0]
            self.db.execute('INSERT INTO steps VALUES (?, ?, ?, ?, ?, ?)',
                            (str(uuid.uuid4()), start, start + 60_000, self.bucket[1], SOURCE,
                             int(time.time() * 1000)))
            self.db.commit()
        self.bucket = None

    def today(self):
        lt = time.localtime()
        midnight = int(time.mktime((lt.tm_year, lt.tm_mon, lt.tm_mday, 0, 0, 0, 0, 0, -1)) * 1000)
        total = self.db.execute('SELECT COALESCE(SUM(count), 0) FROM steps WHERE start_ms >= ?',
                                (midnight,)).fetchone()[0]
        return total + (self.bucket[1] if self.bucket and self.bucket[0] >= midnight else 0)


def main():
    loop = GLib.MainLoop()
    bus = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)
    steps = Steps(bus)

    def lost(conn, name):
        print(f'{NAME} not owned (another copy, or no bus policy); exiting', flush=True)
        loop.quit()

    Gio.bus_own_name_on_connection(bus, NAME, Gio.BusNameOwnerFlags.NONE, None, lost)

    def finish():
        steps.reader.stop()
        steps.flush()
        loop.quit()
        return False

    try:
        gi.require_version('GLibUnix', '2.0')
        from gi.repository import GLibUnix
        add_signal = GLibUnix.signal_add
    except (ValueError, ImportError):
        add_signal = GLib.unix_signal_add
    add_signal(GLib.PRIORITY_DEFAULT, signal.SIGTERM, finish)
    add_signal(GLib.PRIORITY_DEFAULT, signal.SIGINT, finish)
    loop.run()


if __name__ == '__main__':
    main()
