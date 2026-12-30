#!/usr/bin/env python3
"""Root-only experimental photo job supervisor for the native camera lab.

Owns one fresh cgroup, so cancellation also reaches nsenter/timeout/allocator
descendants in separate process groups. Never moves or stops existing services.
Successful stdout is one JSON object; pixels and worker logs stay private.
"""
import argparse
import ctypes
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import pwd
import re
import resource
import select
import signal
import stat
import subprocess
import sys
import time
import uuid
from zoneinfo import ZoneInfo
from aps_result_check import check_processing

ROOT = Path("/run/cam-hal/data/local/omarchy-aps")
CGROUPS = Path("/sys/fs/cgroup")
cancelled = False


def cancel(signum, frame):
    global cancelled
    cancelled = True


def any_lens(args):
    """One rear session for the ultrawide and the main camera (0.6-3x;
    APS_ANY_LENS=1, as stock's sat_photo_case): each shot's decision picks
    the lens."""
    return os.environ.get("APS_ANY_LENS") == "1" and args.camera == "back" and args.mode == "common"


def aihd_check(args):
    """Which shots must show AI-HD processing: those the worker marked when
    the session spans all zooms, else all of them from 60x."""
    return "marked" if any_lens(args) else args.zoom >= 60


def populated(group):
    rows = dict(line.split() for line in (group / "cgroup.events").read_text().splitlines())
    return rows["populated"] != "0"


def terminate_group(group):
    # Only a directory created exclusively by this invocation is passed here.
    (group / "cgroup.kill").write_text("1\n")
    deadline = time.monotonic() + 8
    while populated(group) and time.monotonic() < deadline:
        time.sleep(0.05)
    if populated(group):
        raise RuntimeError(f"capture processes have not exited; retained {group}")


# The camera HAL's per-request work is a chain of light CamX threads that
# schedutil leaves at low clocks: below about 2 GHz on the six-core cluster
# the HAL took a request every 50 ms and the viewfinder ran 20 fps, from
# about 2.2 GHz on 30, as stock's (October 19; stock's camera has Android
# boost the CPUs for its HAL). So a floor for a session's life, on both
# clusters; the bridge's 8K floor is its own (their sessions never overlap).
# APS_CPU_FLOOR_KHZ overrides it (0: none).
CPU_FLOOR_KHZ = 2000000
CPU_POLICIES = Path("/sys/devices/system/cpu/cpufreq")


class CpuFloor:
    def __init__(self, khz):
        self.saved = []
        for path in sorted(CPU_POLICIES.glob("policy*/scaling_min_freq")):
            try:
                was = int(path.read_text())
                if khz > was:
                    path.write_text(f"{khz}\n")
                self.saved.append((path, was))
            except (OSError, ValueError):
                pass

    def drop(self):
        for path, was in self.saved:
            try:
                path.write_text(f"{was}\n")
            except OSError:
                pass
        self.saved = []


def cpu_floor_khz():
    value = os.environ.get("APS_CPU_FLOOR_KHZ", "")
    return int(value) if re.fullmatch(r"[0-9]{1,8}", value) else CPU_FLOOR_KHZ


def supervise(command, group, log, self_test, zone=None, on_result=None, session_control=False, prewarm=False):
    def enter_group():
        (group / "cgroup.procs").write_text(str(os.getpid()))

    environment = dict(os.environ)
    if zone is not None:
        environment["APS_JPEG_TZ"] = zone
    if session_control:
        environment.update(APS_SESSION_CONTROL="1", APS_EARLY_RESULT="0")
        if prewarm:
            environment["APS_PREWARM"] = "1"
    elif on_result is not None:
        environment["APS_EARLY_RESULT"] = "1"
    floor = CpuFloor(cpu_floor_khz()) if not self_test and cpu_floor_khz() else None
    try:
        child = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=log, stderr=log, env=environment,
                                 start_new_session=True, preexec_fn=enter_group)
    except BaseException:
        if floor is not None:
            floor.drop()
        raise
    # The app's resident session (APS_PIPELINE) runs as long as the camera is
    # open; the app (or its death) ends it.
    resident = session_control and os.environ.get("APS_PIPELINE") == "1"
    deadline = time.monotonic() + (5 if self_test else 6 * 3600 if resident else 180)
    try:
        while child.poll() is None:
            if cancelled:
                raise RuntimeError("photo cancelled")
            if time.monotonic() >= deadline:
                if self_test:
                    break
                raise RuntimeError("photo job exceeded its time limit")
            if on_result is not None:
                on_result()
            # Controlled sessions relay shutter commands and events: keep
            # this poll short, it sits on every shot's latency.
            time.sleep(0.01 if session_control else 0.05)
        if not self_test and child.returncode == 0 and on_result is not None:
            on_result()
        if not self_test and child.returncode != 0:
            raise RuntimeError(f"photo job failed (status {child.returncode}); see private stage logs")
    finally:
        # Also handles normal jobs whose child wrapper exited before a helper.
        try:
            terminate_group(group)
            child.wait(timeout=5)
        finally:
            if floor is not None:
                floor.drop()
    if self_test:
        if child.returncode != -signal.SIGKILL:
            raise RuntimeError("self-test child did not receive cgroup termination")


def unsupported_plan(job):
    """The stock plan a shot's fresh decision chose that the collector cannot
    capture yet (<job>*.raw/unsupported-plan), or None."""
    for marker in sorted(ROOT.glob(job + "*.raw/unsupported-plan")):
        if marker.is_symlink() or marker.stat().st_size > 64:
            continue
        match = re.fullmatch(r"feature=(-?[0-9]{1,6})\n", marker.read_text())
        if match:
            return int(match[1])
    return None


def retire_job(job, failed=False):
    """The app's session (APS_PIPELINE=1) leaves nothing behind in RAM: the
    photos are the app's. The last session's logs stay in aps-last/, and the
    last four failed ones' in aps-failed/<job>/ too (the app reopens a session
    at once, whose logs would replace them; a refused plan's decision is in
    its process.log)."""
    failures = Path("/run/cam-hal-logs/aps-failed")
    if failed:
        failures.mkdir(mode=0o700, parents=True, exist_ok=True)
        for stale in failures.iterdir():	# the one-session layout before
            if stale.is_file() and not stale.is_symlink():
                stale.unlink()
        kept = sorted((d for d in failures.iterdir() if d.is_dir() and not d.is_symlink()),
                      key=lambda d: d.stat().st_mtime)
        for old in kept[:max(0, len(kept) - 3)]:
            subprocess.run(["rm", "-rf", "--one-file-system", "--", str(old)], check=False)
    for logs in [Path("/run/cam-hal-logs/aps-last")] + ([failures / job] if failed else []):
        if logs.exists():
            for old in logs.iterdir():
                old.unlink()
        logs.mkdir(mode=0o700, parents=True, exist_ok=True)
        for name in ("process.log", "raw.log", "timing.tsv", "event-timing.tsv", "failed", "allocator.log"):
            source = ROOT / job / name
            if source.is_file() and not source.is_symlink():
                (logs / name).write_bytes(source.read_bytes())
        supervisor_log = ROOT / (job + ".supervisor.log")
        if supervisor_log.is_file() and not supervisor_log.is_symlink():
            (logs / "supervisor.log").write_bytes(supervisor_log.read_bytes())
    for path in ROOT.glob(job + "*"):	# job names are unique (app_photo_<uuid>)
        if path.is_dir() and not path.is_symlink():
            subprocess.run(["rm", "-rf", "--one-file-system", "--", str(path)], check=False)
        else:
            path.unlink(missing_ok=True)


# The desktop's account when it is not root (oneplus13-root camera-supervisor
# passes it; devices/oneplus13/docs/user-session.md): the app's preview socket is its,
# and a photo's outputs are shared with its group as each is reported.
def session_uid():
    value = os.environ.get("OMARCHY_CAMERA_SESSION_UID", "0")
    return int(value) if value.isdigit() else 0


def share_with_session(*paths):
    """Lets the session's group read these files and pass through their own
    folders (the lab's other files stay root's)."""
    uid = session_uid()
    if uid == 0:
        return
    gid = pwd.getpwuid(uid).pw_gid
    for path in paths:
        if path.is_symlink() or not path.is_file():
            continue
        folder = path.parent
        if folder.is_symlink() or folder.stat().st_uid != 0:
            raise ValueError("photo output folder is not the lab's")
        os.chown(folder, -1, gid)
        os.chmod(folder, (folder.stat().st_mode & 0o700) | 0o010)
        os.chown(path, -1, gid, follow_symlinks=False)
        os.chmod(path, (path.stat().st_mode & 0o600) | 0o040)


def photo_result(args, job, zone, shot=None):
    suffix = "" if shot is None or shot == 1 else ".shot-" + str(shot)
    output = ROOT / (job + suffix + ".processed") / "output-1.jpg"
    size = output.stat().st_size
    if output.is_symlink() or not output.is_file() or not 4 <= size <= 64 * 1024 * 1024:
        raise ValueError("invalid photo output")
    data = output.read_bytes()
    if data[:2] != b"\xff\xd8" or len(data) != size:
        raise ValueError("photo output is not a complete JPEG")
    raw = ROOT / (job + suffix + ".raw")
    share_with_session(output, raw / "hires-full.raw10", raw / "hires-full.metadata")
    return {**({"shot": shot} if shot is not None else {}), "job": job, "mode": args.mode,
            "focus": None if args.focus_x is None else [args.focus_x, args.focus_y],
            "output": str(output), "bytes": len(data),
            "sha256": hashlib.sha256(data).hexdigest(), "timezone": zone, "stock_quality": "unverified"}


class SessionEvents:
    """Bounded stdin commands and checked per-shutter stdout replies."""
    def __init__(self, args, job, zone):
        self.args, self.job, self.zone = args, job, zone
        self.prewarm = getattr(args, "prewarm", False)
        self.prewarm_ready = False
        self.requested = 0 if self.prewarm else 1
        self.delivered = None
        self.closing = False
        self.released = False
        self.commands = b""
        self.input_closed = False
        # APS_PIPELINE=1: "captured" once a shot's RAW is with APS; the next
        # capture may follow while at most one earlier photo is processing.
        self.pipeline = os.environ.get("APS_PIPELINE") == "1"
        self.captured = 0
        self.delivered_shot = 0
        self.zoom_sequence = 0
        self.ev_sequence = 0
        self.focus_sequence = 0
        # Live settings (zoom, ev, focus) for the collector, held until the
        # job's directory exists (a command may come before it does).
        self.live = {}

    def deliver(self, shot):
        ready = ROOT / self.job / ("ready-" + str(shot) + ".json")
        if ready.is_symlink() or ready.stat().st_size > 4096:
            raise ValueError("invalid session result marker")
        record = json.loads(ready.read_text())
        result = photo_result(self.args, self.job, self.zone, shot)
        if any(record.get(k) != result[k] for k in ("shot", "output", "bytes", "sha256")):
            raise ValueError("session photo differs from checked result")
        check_processing((ROOT / self.job / "process.log").read_text(errors="replace"),
                         shots=shot, ready=True, gpu=True,
                         aihd=aihd_check(self.args), night=self.args.mode == "night")
        self.delivered = result
        print(json.dumps({"event": "photo", **result}), flush=True)
        with (ROOT / self.job / "event-timing.tsv").open("a") as f:
            f.write("photo\tpublished\t" + str(time.monotonic_ns()) + "\t" + str(shot) + "\n")

    def zoom(self, command):
        """Live zoom (pipelined sessions): any time, within the session's lens
        and capture graph (ultrawide 0.6-1x, main 1-3x, telephoto 3-60x, AI-HD
        60-120x). The collector's idle preview applies the newest <job>/zoom."""
        # APS_ANY_LENS_TELE: the telephoto too (the app opens sessions of its
        # own for it a while after a feature 64 plan, which is not ported)
        tele = any_lens(self.args) and os.environ.get("APS_ANY_LENS_TELE") == "1"
        band = lambda zoom: 0 if tele else (0 if any_lens(self.args) else 3) if zoom < 1 else 0 if zoom < 3 else 1 if zoom < 60 else 2
        ratio, sequence = command.get("ratio"), command.get("sequence")
        if set(command) != {"command", "ratio", "sequence"} or not self.pipeline or \
                type(sequence) is not int or sequence <= self.zoom_sequence or \
                type(ratio) not in (int, float) or not math.isfinite(ratio) or not 0.6 <= ratio <= 120 or \
                band(ratio) != band(self.args.zoom) or (self.args.mode == "night" and ratio != 1) or \
                (self.args.camera == "front" and ratio != 1) or (self.args.hires and ratio != 1):
            raise ValueError("invalid live zoom")
        self.zoom_sequence = sequence
        if self.closing:
            return
        self.write_live("zoom", f"version=1\nsequence={sequence}\nratio={float(ratio)!r}\n")

    def write_live(self, name, text):
        """The newest of a live setting into <job>/NAME, atomically; kept
        for later while the job's directory is not there yet."""
        self.live[name] = text
        if not (ROOT / self.job).is_dir():
            return
        for name, text in self.live.items():
            target = ROOT / self.job / name
            temporary = target.with_name(name + ".tmp")
            temporary.unlink(missing_ok=True)
            with temporary.open("x") as f:
                f.write(text)
            os.replace(temporary, target)
        self.live = {}

    def ev(self, command):
        """Exposure compensation (the app's EV, in the camera's steps): any
        time; the collector's preview applies the newest <job>/ev, and its
        captures carry it on top of each frame's own EV."""
        steps, sequence = command.get("steps"), command.get("sequence")
        if set(command) != {"command", "steps", "sequence"} or \
                type(sequence) is not int or sequence <= self.ev_sequence or \
                type(steps) is not int or not -24 <= steps <= 24:
            raise ValueError("invalid exposure compensation")
        self.ev_sequence = sequence
        if self.closing:
            return
        self.write_live("ev", f"version=1\nsequence={sequence}\nsteps={steps}\n")

    def focus(self, command):
        """Live focus (controlled sessions): continuous autofocus and the
        exposure meter on a box around the point, x and y in 0..1 of the
        picture; both -1 for the whole frame again."""
        x, y, sequence = command.get("x"), command.get("y"), command.get("sequence")
        automatic = x == -1 and y == -1
        if set(command) != {"command", "x", "y", "sequence"} or not self.args.session_control or \
                type(sequence) is not int or sequence <= self.focus_sequence or \
                type(x) not in (int, float) or type(y) not in (int, float) or \
                not (automatic or all(math.isfinite(v) and 0 <= v <= 1 for v in (x, y))):
            raise ValueError("invalid live focus")
        self.focus_sequence = sequence
        if self.closing:
            return
        self.write_live("focus", f"version=1\nsequence={sequence}\nx={float(x)!r}\ny={float(y)!r}\n")

    def marker(self, name):
        target = ROOT / self.job / name
        temporary = target.with_name(target.name + ".tmp")
        if target.exists() or target.is_symlink():
            raise ValueError("duplicate session command")
        with temporary.open("xb") as f:
            f.write(b"version=1\n")
        temporary.rename(target)

    def poll(self):
        if cancelled:
            return
        if self.live and (ROOT / self.job).is_dir():
            self.write_live(*self.live.popitem())
        if self.prewarm and not self.prewarm_ready:
            marker = ROOT / self.job / "prewarm-ready"
            if marker.exists():
                if marker.is_symlink() or marker.stat().st_size != 10 or marker.read_bytes() != b"version=1\n":
                    raise ValueError("invalid prewarm readiness marker")
                self.prewarm_ready = True
                print(json.dumps({"event": "ready", "job": self.job, "mode": self.args.mode, "shot": 0}), flush=True)
                with (ROOT / self.job / "event-timing.tsv").open("x") as f:
                    f.write("ready\tpublished\t" + str(time.monotonic_ns()) + "\t0\n")
        if self.pipeline:
            while self.captured < self.requested and (ROOT / self.job / f"captured-{self.captured + 1}.json").exists():
                self.captured += 1
                print(json.dumps({"event": "captured", "job": self.job, "mode": self.args.mode, "shot": self.captured}), flush=True)
                with (ROOT / self.job / "event-timing.tsv").open("a") as f:
                    f.write("captured\tpublished\t" + str(time.monotonic_ns()) + "\t" + str(self.captured) + "\n")
            while self.delivered_shot < self.captured and \
                    (ROOT / self.job / f"ready-{self.delivered_shot + 1}.json").exists():
                self.deliver(self.delivered_shot + 1)
                self.delivered_shot += 1
        ready = ROOT / self.job / ("ready-" + str(self.requested) + ".json")
        idle = self.delivered is not None and self.delivered["shot"] == self.requested
        if not self.pipeline and self.requested and not idle and ready.exists():
            if ready.is_symlink() or ready.stat().st_size > 4096:
                raise ValueError("invalid session result marker")
            record = json.loads(ready.read_text())
            result = photo_result(self.args, self.job, self.zone, self.requested)
            if any(record.get(k) != result[k] for k in ("shot", "output", "bytes", "sha256")):
                raise ValueError("session photo differs from checked result")
            check_processing((ROOT / self.job / "process.log").read_text(errors="replace"),
                             shots=self.requested, ready=True, gpu=True,
                             aihd=aihd_check(self.args), night=self.args.mode == "night")
            self.delivered = result
            print(json.dumps({"event": "photo", **result}), flush=True)
            with (ROOT / self.job / "event-timing.tsv").open("a") as f:
                f.write("photo\tpublished\t" + str(time.monotonic_ns()) + "\t" + str(self.requested) + "\n")
        # The camera is back with the app while the session still tears down.
        released = ROOT / self.job / "camera-released"
        if self.closing and not self.released and released.exists():
            if released.is_symlink() or released.stat().st_size != 10 or released.read_bytes() != b"version=1\n":
                raise ValueError("invalid camera release marker")
            self.released = True
            print(json.dumps({"event": "released", "job": self.job, "mode": self.args.mode,
                              "shot": self.requested}), flush=True)
            with (ROOT / self.job / "event-timing.tsv").open("a") as f:
                f.write("released\tpublished\t" + str(time.monotonic_ns()) + "\n")
        if not self.input_closed and select.select([sys.stdin], [], [], 0)[0]:
            chunk = os.read(sys.stdin.fileno(), 16384)
            if not chunk:
                self.input_closed = True
                if not self.closing:
                    raise RuntimeError("session caller closed its command channel")
            self.commands += chunk
            if len(self.commands) > 16384:
                raise ValueError("oversized session command")
        while b"\n" in self.commands:
            line, self.commands = self.commands.split(b"\n", 1)
            command = json.loads(line)
            if isinstance(command, dict) and command.get("command") == "zoom":
                self.zoom(command)
                continue
            if isinstance(command, dict) and command.get("command") == "ev":
                self.ev(command)
                continue
            if isinstance(command, dict) and command.get("command") == "focus":
                self.focus(command)
                continue
            idle = (self.prewarm_ready and self.requested == 0) or \
                (self.delivered is not None and self.delivered["shot"] == self.requested)
            if self.pipeline:
                idle = (self.prewarm_ready and self.requested == 0) or \
                    (self.requested > 0 and self.captured == self.requested and
                     (command.get("command") == "close" or self.requested - self.delivered_shot < 2))
            # A capture can ask for a hi-res shot (the app's 50 MP): the
            # collector then reads the main sensor out at full resolution
            # (stock's feature 73 plan) and keeps that readout for the app.
            hires = command.pop("hires", False) if isinstance(command, dict) and command.get("command") == "capture" else False
            if not isinstance(command, dict) or set(command) != {"command", "shot"} or self.closing or \
                    not idle or type(command["shot"]) is not int or type(hires) is not bool:
                raise ValueError("session command arrived outside an idle capture boundary")
            if command["command"] == "capture" and command["shot"] == self.requested + 1:
                self.requested += 1
                if hires:
                    self.marker("hires-" + str(self.requested))
                self.marker("capture-" + str(self.requested))
            elif command["command"] == "close" and command["shot"] == self.requested:
                self.marker("close-session")
                self.closing = True
            else:
                raise ValueError("invalid session command or capture identity")


def run(args):
    if args.prewarm and (not args.session_control or os.environ.get("APS_OVERLAP_INIT") != "1"):
        raise ValueError("prewarm requires a controlled overlapped session")
    if os.environ.get("APS_PREWARM", "0") != "0":
        raise ValueError("prewarm requires its own command-driven caller")
    if args.session_control and (not args.stream_results or args.focus_x is not None):
        raise ValueError("native sessions require streamed results and automatic focus")
    if os.environ.get("APS_SESSION_CONTROL", "0") != "0":
        raise ValueError("controlled sessions require their own multi-capture caller")
    if os.geteuid() != 0:
        raise RuntimeError("the experimental APS supervisor requires the root camera lab")
    os.umask(0o077)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    for sig in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        signal.signal(sig, cancel)
    if args.stream_results and (args.self_test or any(os.environ.get(k) != "1" for k in
            ("APS_SESSION_FIRST", "APS_REFRESH_DECISION", "APS_SHARED_WORKER", "APS_KEEP_PREVIEW")) or
            os.environ.get("APS_LIVE_PAIR", "0") != "0" or os.environ.get("APS_HAL_PAIR", "0") != "0"):
        raise ValueError("streamed results require a single live session-first capture")
    parent = os.getppid()
    libc = ctypes.CDLL(None, use_errno=True)
    if libc.prctl(1, signal.SIGTERM, 0, 0, 0) != 0:  # PR_SET_PDEATHSIG
        raise OSError(ctypes.get_errno(), "could not observe parent death")
    if os.getppid() != parent or parent == 1 or cancelled:
        raise RuntimeError("photo caller went away")

    if args.self_test:
        job = "supervisor_test_" + uuid.uuid4().hex
    else:
        if not args.job or not re.fullmatch(r"app_photo_[a-f0-9]{32}", args.job):
            raise ValueError("invalid unique photo job name")
        job = args.job
        if args.zoom is None or not math.isfinite(args.zoom) or not 0.6 <= args.zoom <= 120:
            raise ValueError("unsupported photo zoom")
        if args.mode == "night" and args.zoom != 1:
            raise ValueError("night capture currently requires 1x zoom")
        if args.camera == "front" and (args.zoom != 1 or args.mode != "common" or args.focus_x is not None):
            raise ValueError("the front camera supports Photo at 1x")
        if args.hires and (args.camera != "back" or args.zoom != 1 or args.mode != "common" or args.focus_x is not None):
            raise ValueError("Hi-Res is the back camera's Photo at 1x")
        if (args.focus_x is None) != (args.focus_y is None):
            raise ValueError("focus requires both coordinates")
        if args.focus_x is not None and (args.zoom != 1 or
                not all(math.isfinite(v) and 0 <= v <= 1 for v in (args.focus_x, args.focus_y))):
            raise ValueError("focus currently requires 1x and normalized finite coordinates")
        # The app's preview socket: in sockets/, the session's account's own
        # folder (aps-ready.sh), so that account never writes in the lab's.
        preview = ROOT / "sockets" / (job + ".preview.sock")
        expected_socket = "/data/local/omarchy-aps/sockets/" + job + ".preview.sock"
        preview_requested = os.environ.get("APS_PREVIEW_SOCKET") == expected_socket and \
            os.environ.get("APS_KEEP_PREVIEW") == "1" and os.environ.get("APS_SHARED_WORKER") == "1"
        if preview_requested and os.path.lexists(preview):
            info = preview.lstat()
            if not stat.S_ISSOCK(info.st_mode) or info.st_uid != session_uid():
                raise ValueError("invalid native preview socket")
        existing = list(ROOT.glob(job + "*"))
        if existing:
            raise ValueError("photo job already exists")
        if not (Path(__file__).resolve().parent / "aps-photo-lab.sh").is_file():
            raise RuntimeError("photo job helper is missing")
        zone = os.environ.get("TZ")
        if not zone:
            zone = str(Path("/etc/localtime").resolve(strict=True).relative_to(
                       Path("/usr/share/zoneinfo").resolve(strict=True)))
        if not re.fullmatch(r"[A-Za-z0-9_+-]+(?:/[A-Za-z0-9_+-]+)*", zone):
            raise ValueError("photo capture needs a named local timezone")
        ZoneInfo(zone)  # Verify the host's timezone before starting hardware.

    group = CGROUPS / ("omarchy-aps-" + job)
    group.mkdir(mode=0o700)  # Exclusive creation; never use somebody else's group.
    try:
        if not (group / "cgroup.kill").is_file():
            raise RuntimeError("kernel does not support complete capture-job cancellation")
        if cancelled:
            raise RuntimeError("photo cancelled before launch")
        if args.self_test:
            # The two descendants deliberately use different process groups.
            code = "import os,time; p=os.fork(); os.setsid() if p == 0 else None; time.sleep(60)"
            with open(os.devnull, "wb") as log:
                supervise([sys.executable, "-c", code], group, log, True)
            return {"cgroup_cancellation": "passed", "remaining_processes": 0}
        command = ["/bin/bash", str(Path(__file__).resolve().parent / "aps-photo-lab.sh"),
                   str(args.zoom), "/data/local/omarchy-aps/" + job, "--jpeg",
                   "--rotation=" + str(args.rotation)]
        if args.zoom >= 60 and not any_lens(args):
            command.append("--aihd")
        if args.mode == "night":
            command.append("--night")
        if args.camera == "front":
            command.append("--front")
        if args.hires:
            command.append("--hires")
        if args.focus_x is not None:
            command.append(f"--focus={args.focus_x:.9f},{args.focus_y:.9f}")
        if args.ev:
            command.append(f"--ev={args.ev}")
        delivered = None

        def publish_result():
            nonlocal delivered
            if delivered is not None or cancelled:
                return
            marker = ROOT / (job + ".processed") / "capture-ready"
            if not marker.exists():
                return
            if marker.is_symlink() or marker.stat().st_size != 10 or marker.read_bytes() != b"version=1\n":
                raise ValueError("invalid checked result marker")
            processing = (ROOT / job / "process.log").read_text(errors="replace")
            # The Java marker precedes its stdout timing line; let tee catch up.
            if not re.search(r"^APS_TIMING\tphoto-capture-ready\t[0-9]+$", processing, re.M):
                return
            check_processing(processing, aihd=aihd_check(args), night=args.mode == "night", ready=True, gpu=True)
            with (marker.parent / "input-wrapper-refs.tsv").open() as refs:
                rows = list(csv.DictReader(refs, delimiter="\t"))
            if not rows or any(r["added"] != "0" or r["stock_refs_after"] != "0" or r["closed"] != "1" for r in rows):
                raise ValueError("checked result still owns capture inputs")
            delivered = photo_result(args, job, zone)
            print(json.dumps({"event": "photo", **delivered}), flush=True)
            with (ROOT / job / "event-timing.tsv").open("x") as events:
                events.write("photo\tpublished\t" + str(time.monotonic_ns()) + "\n")

        session = SessionEvents(args, job, zone) if args.session_control else None
        with (ROOT / (job + ".supervisor.log")).open("xb") as log:
            try:
                supervise(command, group, log, False, zone,
                          session.poll if session is not None else publish_result if args.stream_results else None,
                          session_control=args.session_control, prewarm=args.prewarm)
            except RuntimeError:
                # The app takes a basic photo for a plan not ported yet.
                plan = unsupported_plan(job)
                if plan is not None:
                    raise RuntimeError(f"unsupported stock plan {plan}") from None
                raise
        if session is not None:
            if not session.closing or (session.requested and session.delivered is None) or session.commands or \
                    (session.pipeline and session.delivered_shot != session.requested):
                raise ValueError("session exited without completing its close protocol")
            if (ROOT / job / "session-count").read_text() != str(session.requested) + "\n":
                raise ValueError("session capture count differs from requested shutters")
            delivered = session.delivered
        if cancelled:
            raise RuntimeError("photo cancelled")
        complete = ROOT / job / "complete"
        if complete.stat().st_size > 4096:
            raise ValueError("oversized photo result")
        if session is not None and session.requested == 0:
            if not session.prewarm_ready or delivered is not None or complete.read_text() != "format=SESSION\ncaptures=0\n":
                raise ValueError("invalid empty-session closure")
            process = (ROOT / job / "process.log").read_text(errors="replace")
            if "APS prewarm closed without capture\n" not in process or \
                    (ROOT / (job + ".raw") / "complete").exists() or \
                    list((ROOT / (job + ".processed")).glob("output-*.jpg")):
                raise ValueError("empty session unexpectedly captured a photo")
            with (ROOT / job / "event-timing.tsv").open("a") as events:
                events.write("runtime\tclosed\t" + str(time.monotonic_ns()) + "\n")
            return {"event": "closed", "job": job, "mode": args.mode, "shot": 0, "captures": 0}
        rows = [line.split("=", 1) for line in complete.read_text().splitlines()]
        values = dict(rows)
        expected = f"/data/local/omarchy-aps/{job}.processed/output-1.jpg"
        if len(rows) != len(values) or values.get("format") != "JPEG" or values.get("output") != expected:
            raise ValueError("photo result does not match request")
        result = photo_result(args, job, zone, session.requested if session is not None else None)
        if args.stream_results:
            if delivered is None or result != delivered:
                raise ValueError("final result differs from the delivered photo")
            with (ROOT / job / "event-timing.tsv").open("a") as events:
                events.write("runtime\tclosed\t" + str(time.monotonic_ns()) + "\n")
            return {"event": "closed", **result}
        return result
    finally:
        if populated(group):
            terminate_group(group)
        # The job's worker cgroup, if it is still there (aps-photo-lab.sh)
        for child in group.iterdir():
            if child.is_dir() and not child.is_symlink():
                child.rmdir()
        group.rmdir()
        if args.session_control and os.environ.get("APS_PIPELINE") == "1" and \
                os.environ.get("APS_KEEP_JOBS") != "1" and not args.self_test:
            retire_job(job, failed=sys.exc_info()[0] is not None)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--stream-results", action="store_true")
    parser.add_argument("--session-control", action="store_true")
    parser.add_argument("--prewarm", action="store_true")
    parser.add_argument("--job")
    parser.add_argument("--zoom", type=float)
    parser.add_argument("--mode", choices=("common", "night"), default="common")
    parser.add_argument("--camera", choices=("back", "front"), default="back")
    # Stock's Hi-Res: the main lens as camera 2, 50 MP photos
    parser.add_argument("--hires", action="store_true")
    parser.add_argument("--focus-x", type=float)
    parser.add_argument("--focus-y", type=float)
    parser.add_argument("--ev", type=int, default=0, choices=range(-24, 25), metavar="STEPS")
    parser.add_argument("--rotation", type=int, choices=(0, 90, 180, 270), default=0)
    args = parser.parse_args()
    try:
        print(json.dumps(run(args)), flush=True)
    except Exception as error:
        print(json.dumps({"error": str(error), "job": args.job, **({"event": "error"} if args.stream_results else {})}), flush=True)
        sys.exit(1)
