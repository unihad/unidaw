"""Test rig of the limit measurements (README.md): one fresh unidaw instance on
a PipeWire server of its own with a silent null device, held to a share of the
RAM, plus the quiet check, the machine lock and the readings (dropouts, DSP
load, CPU, RAM, reply times)."""
import atexit
import contextlib
import ctypes
import fcntl
import http.client
import json
import os
import re
import shutil
import signal
import statistics
import subprocess
import sys
import threading
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
UNIDAW = os.environ.get("UNIDAW_BIN", os.path.join(REPO, "dawd/build/unidaw_artefacts/Release/unidaw"))
OUT = os.path.abspath(os.environ.get("UNIDAW_LIMITS_DIR", os.path.expanduser("~/.cache/unidaw-limits")))
WORK = os.path.join(OUT, "work")          # projects of the instance, on the disk; emptied per instance
PORT = int(os.environ.get("UNIDAW_LIMITS_PORT", "7461"))
TOKEN = "limits"
RAM_GB = float(os.environ.get("UNIDAW_LIMITS_GB", "13"))
DISK_FREE_GB = 12                         # stop below this
BLOCK_S = 28 * 60                         # the lock is given back after this
MARK = os.environ.get("UNIHAD_RECORDING_LOCK", os.path.expanduser("~/.local/state/unihad/video-recording.lock"))
HEAVY_LOCK = "/tmp/unidaw-heavy.lock"

PIPEWIRE_CONF = """
context.properties = { core.daemon = true core.name = pipewire-0 default.clock.rate = 48000
  default.clock.min-quantum = 32 default.clock.quantum = 512 default.clock.max-quantum = 8192 support.dbus = false }
context.spa-libs = { audio.convert.* = audioconvert/libspa-audioconvert support.* = support/libspa-support }
context.modules = [
  { name = libpipewire-module-rt args = { nice.level = -11 rt.prio = 60 rlimits.enabled = true rtportal.enabled = false rtkit.enabled = false } flags = [ ifexists nofail ] }
  { name = libpipewire-module-protocol-native } { name = libpipewire-module-metadata } { name = libpipewire-module-profiler }
  { name = libpipewire-module-spa-node-factory } { name = libpipewire-module-client-node }
  { name = libpipewire-module-adapter } { name = libpipewire-module-link-factory } { name = libpipewire-module-access }
]
context.objects = [
  { factory = spa-node-factory args = { factory.name = support.node.driver node.name = Dummy-Driver
                                        node.group = pipewire.dummy priority.driver = 20000 } }
]
"""


signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))   # runs atexit: lock back, instance ended
_libc = ctypes.CDLL(None)


def die_with_parent():
    """preexec_fn: the process ends with this script, also after SIGKILL."""
    _libc.prctl(1, signal.SIGKILL)


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


# ---- quiet machine and lock -------------------------------------------------

def load1():
    with open("/proc/loadavg") as f:
        return float(f.read().split()[0])


def cpu_busy(seconds=2):
    """Cores busy right now (all processes)."""
    def read():
        with open("/proc/stat") as f:
            v = [int(x) for x in f.readline().split()[1:9]]
        return sum(v), v[3] + v[4]
    a = read()
    time.sleep(seconds)
    b = read()
    return (1 - (b[1] - a[1]) / max(1, b[0] - a[0])) * os.cpu_count()


def heavy_free():
    with open(HEAVY_LOCK, "a") as f:
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return True
        except BlockingIOError:
            return False


QUIET_CORES = 3.0   # others may use this much of 16; the load rule of tools/nightly.sh applies on top


_measured = False   # after the first own run the 1-minute load is mostly ours


def quiet():
    """No heavy job, the others leave the cores alone right now, and before the
    first run a low load as in tools/nightly.sh."""
    if not heavy_free() or (not _measured and load1() >= os.cpu_count() * 10 / 16):
        return False
    return cpu_busy() < QUIET_CORES


def mark_free():
    try:
        with open(MARK) as f:
            d = json.loads(f.read() or "{}")
        if d.get("pid") == os.getpid():
            return True
        if d.get("pid"):
            os.kill(d["pid"], 0)
        return time.time() - os.path.getmtime(MARK) > 3 * 3600
    except (FileNotFoundError, ProcessLookupError):
        return True
    except (ValueError, PermissionError):
        return False


class Lock:
    """Machine mark (pid, started, what): held for at most BLOCK_S, then given
    back for a minute. breathe() between two series does that."""
    def __init__(self):
        self.since = None
        atexit.register(self.release)

    def take(self, what):
        while True:
            if mark_free():
                os.makedirs(os.path.dirname(MARK), exist_ok=True)
                with contextlib.suppress(FileNotFoundError):
                    os.unlink(MARK)
                try:
                    fd = os.open(MARK, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o644)
                except FileExistsError:
                    continue
                with os.fdopen(fd, "w") as f:
                    json.dump({"pid": os.getpid(), "started": time.strftime("%Y-%m-%dT%H:%M:%S%z"), "what": what}, f)
                self.since, self.what = time.time(), what
                time.sleep(6)          # others stop their heavy work within 5 s
                return
            time.sleep(20)

    def release(self):
        if self.since is None:
            return
        self.since = None
        with contextlib.suppress(OSError, ValueError):
            with open(MARK) as f:
                mine = json.load(f).get("pid") == os.getpid()
            if mine:
                os.unlink(MARK)

    def breathe(self, what=None):
        if self.since is None:
            self.take(what or "unidaw limits")
        elif time.time() - self.since > BLOCK_S:
            self.release()
            say("lock given back for 60 s")
            time.sleep(60)
            self.take(what or self.what)
        waited = time.time()
        while not quiet():
            say("  not quiet: load", load1())
            if time.time() - waited > 300 and self.since:
                self.release()         # do not hold others while we only wait
            time.sleep(10)
        if self.since is None:
            self.take(what or "unidaw limits")
        global _measured
        _measured = True


LOCK = Lock()


def others():
    """Other unidaw instances and what they use (they keep running)."""
    out = []
    ps = subprocess.run(["ps", "-eo", "pid,ppid,pcpu,rss,args"], capture_output=True, text=True).stdout
    for line in ps.splitlines()[1:]:
        pid, ppid, cpu, rss, args = line.split(None, 4)
        if "/unidaw " in args + " " and "unidaw_mcp" not in args and not args.startswith(("bash", "python", "claude", "systemd")):
            out.append({"pid": int(pid), "cpuPercent": float(cpu), "rssMb": round(int(rss) / 1024), "args": args[-60:]})
    return out


# ---- PipeWire and the instance ----------------------------------------------

class PipeWire:
    def __init__(self):
        self.run = os.path.join(OUT, "pw")
        shutil.rmtree(self.run, ignore_errors=True)
        os.makedirs(self.run, 0o700)
        conf = os.path.join(self.run, "pipewire.conf")
        with open(conf, "w") as f:
            f.write(PIPEWIRE_CONF)
        self.env = {k: v for k, v in os.environ.items()
                    if k not in ("PIPEWIRE_REMOTE", "UNIDAW_JACK_IN", "UNIDAW_JACK_OUT", "DISPLAY", "WAYLAND_DISPLAY",
                                 "UNIDAW_TOKEN", "PIPEWIRE_LATENCY", "PIPEWIRE_QUANTUM")}
        self.env.update(PIPEWIRE_RUNTIME_DIR=self.run)
        self.proc = subprocess.Popen(["pipewire", "-c", conf], env=self.env, stdout=subprocess.DEVNULL,
                                     preexec_fn=die_with_parent, stderr=open(os.path.join(OUT, "pipewire.err"), "w"))
        atexit.register(self.proc.kill)
        for _ in range(100):
            if os.path.exists(os.path.join(self.run, "pipewire-0")):
                break
            time.sleep(0.05)
        for name, cls in (("Desk Out", "Audio/Sink"), ("Desk In", "Audio/Source")):
            self.sh("pw-cli", "create-node", "adapter",
                    f'{{ factory.name=support.null-audio-sink node.name="{name}" node.description="{name}" media.class={cls} '
                    "audio.position=[FL FR] object.linger=true adapter.auto-port-config={ mode=dsp monitor=true position=preserve } }")
        time.sleep(0.5)

    def sh(self, *cmd, timeout=20):
        return subprocess.run(cmd, env=self.env, capture_output=True, text=True, timeout=timeout).stdout


_pw = None


def pipewire():
    global _pw
    if _pw is None:
        _pw = PipeWire()
    return _pw


class Dead(Exception):
    pass


class Failed(Exception):
    pass


class Instance:
    """A fresh unidaw in a scope of its own. sandbox=False: plugins in the process."""
    count = 0

    def __init__(self, buffer=512, sandbox=True, name=None):
        if shutil.disk_usage(OUT).free < DISK_FREE_GB * 2 ** 30:
            raise SystemExit("disk nearly full, stopped")
        Instance.count += 1
        self.unit = f"unidaw-limits-{os.getpid()}-{Instance.count}"
        shutil.rmtree(WORK, ignore_errors=True)
        os.makedirs(WORK)
        self.config = os.path.join(OUT, "config")      # scan cache stays, no projects or presets in it
        os.makedirs(self.config, exist_ok=True)
        env = dict(pipewire().env, UNIDAW_AUDIO="jack", UNIDAW_JACK_OUT="Desk Out", UNIDAW_JACK_IN="Desk In",
                   UNIDAW_TOKEN=TOKEN, UNIDAW_PLUGIN_PRESCAN="0", UNIDAW_PLUGIN_SANDBOX="1" if sandbox else "0", TMPDIR=os.path.join(OUT, "tmp"))
        os.makedirs(env["TMPDIR"], exist_ok=True)
        self.err = os.path.join(OUT, "unidaw.err")
        self.proc = subprocess.Popen(
            ["systemd-run", "--user", "--scope", "-q", "--collect", f"--unit={self.unit}", "-p", f"MemoryMax={RAM_GB}G",
             "-p", "MemorySwapMax=0", "-p", "TasksMax=12000",
             "pw-jack", UNIDAW, "--port", str(PORT), "--log", "events.jsonl", "--config", self.config,
             "--interface-sim", "--window-sim"],
            cwd=WORK, env=env, stdout=subprocess.DEVNULL, stderr=open(self.err, "w"),
            start_new_session=True, preexec_fn=die_with_parent)
        atexit.register(self.kill)
        for _ in range(300):
            if self.proc.poll() is not None:
                raise Dead(self.tail())
            try:
                urllib.request.urlopen(f"http://127.0.0.1:{PORT}/health", timeout=2)
                break
            except OSError:
                time.sleep(0.1)
        with open(f"/proc/{self.proc.pid}/cgroup") as f:
            self.cg = "/sys/fs/cgroup" + next(x[3:].strip() for x in f if x.startswith("0::"))
        self.buffer = buffer
        r = self.cmd("audioSettings", bufferSize=buffer)
        if r.get("api") != "jack" or r.get("bufferSize") != buffer:
            say("audioSettings:", {k: r.get(k) for k in ("api", "bufferSize", "sampleRate", "error")})

    def tail(self):
        with contextlib.suppress(OSError):
            with open(self.err, errors="replace") as f:
                return f.read()[-800:]
        return ""

    def alive(self):
        return self.proc.poll() is None

    def raw(self, op, timeout=120, **p):
        body = json.dumps({"op": op, **p}).encode()
        req = urllib.request.Request(f"http://127.0.0.1:{PORT}/command", data=body,
                                     headers={"Content-Type": "application/json", "Authorization": f"Bearer {TOKEN}"})
        try:
            with urllib.request.urlopen(req, timeout=timeout) as r:
                data = r.read()
        except OSError as e:
            if not self.alive():
                raise Dead(self.tail()) from e
            raise Failed(f"{op}: no reply in {timeout} s ({e})") from e
        except http.client.IncompleteRead as e:
            raise Failed(f"{op}: reply cut off after {len(e.partial)} of {len(e.partial) + (e.expected or 0)} bytes") from e
        self.bytes = len(data)
        return json.loads(data)

    def cmd(self, op, timeout=120, **p):
        """One command; an error reply raises."""
        r = self.raw(op, timeout, **p)
        if not r.get("ok", True):
            raise Failed(f"{op}: {r.get('error') or [x for x in r.get('results', []) if not x.get('ok', True)][:1]}")
        return r

    def timed(self, op, **p):
        t = time.perf_counter()
        r = self.cmd(op, **p)
        return (time.perf_counter() - t) * 1000, r

    def batch(self, cmds, timeout=600):
        out = []
        for i in range(0, len(cmds), 200):
            r = self.cmd("batch", timeout, commands=cmds[i:i + 200])
            out += r["results"]
        return out

    def seed(self, name="song", seconds=30, bpm=120):
        self.dir = os.path.join(WORK, name)
        self.cmd("treeSeed", dir=self.dir)
        self.cmd("treeSettings", autoBranch=False)
        st = self.cmd("state")
        if st.get("sections"):
            self.cmd("updateSection", name=st["sections"][0]["name"], length=seconds, bpm=bpm, timeSig="4/4")
        else:
            self.cmd("addSection", name="Section 1", length=seconds, bpm=bpm, timeSig="4/4")

    def cpu_s(self):
        with open(self.cg + "/cpu.stat") as f:
            return int(re.search(r"usage_usec (\d+)", f.read()).group(1)) / 1e6

    def ram_mb(self):
        """Anonymous and shared memory, without the file cache."""
        with open(self.cg + "/memory.stat") as f:
            v = dict(x.split() for x in f)
        return round((int(v["anon"]) + int(v["shmem"]) + int(v["kernel"])) / 2 ** 20)

    def play(self, seconds=8, settle=2.0, loop=True, start=0.0, meters=True):
        """Plays and measures. xruns = PipeWire errors of the node (a block a
        plugin host misses takes a whole block and counts too; meters=False leaves
        out the slow level polls and the loop of a large song); dsp = time per
        cycle until the block was done, in percent of the block."""
        if loop and meters:
            with contextlib.suppress(Failed):
                self.cmd("loop", section="Section 1", on=True)
        dog = Watchdog(self.cg, seconds + settle + 40)
        t0 = time.perf_counter()
        self.cmd("play", on=True, **{"from": start})
        play_ms = (time.perf_counter() - t0) * 1000
        if meters:
            self.cmd("levels")                  # attaches the meters, takes long in a large song
        time.sleep(settle)
        top = Top()
        time.sleep(0.6)
        cpu0, wall0, r0 = self.cpu_s(), time.time(), []
        levels = []
        while time.time() - wall0 < seconds:
            t = time.perf_counter()
            pos = self.cmd("position")
            r0.append((time.perf_counter() - t) * 1000)
            levels.append(self.cmd("levels").get("mainDb", -100) if meters else None)
            time.sleep(0.25)
        cpu = (self.cpu_s() - cpu0) / (time.time() - wall0)
        t = top.stop()
        ram = self.ram_mb()
        self.cmd("play", on=False)
        dog.stop()
        return {"xruns": t["xruns"], "late": t["late"], "cycles": t["cycles"],
                "dspMean": t["mean"], "dspP99": t["p99"], "dspMax": t["max"], "cpuCores": round(cpu, 2),
                "ramMb": ram, "positionMs": round(statistics.median(r0), 1), "positionMaxMs": round(max(r0), 1),
                "playMs": round(play_ms), "mainDb": round(max(levels), 1) if meters else None, "playing": bool(pos.get("playing"))}

    def kill(self):
        with contextlib.suppress(Exception):
            self.raw("quit", 5)
            self.proc.wait(8)
        with contextlib.suppress(Exception):
            with open(self.cg + "/cgroup.procs") as f:
                for pid in f.read().split():
                    os.kill(int(pid), signal.SIGKILL)
        with contextlib.suppress(Exception):
            self.proc.kill()
            self.proc.wait(5)

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.kill()


class Watchdog:
    """Ends the instance if playing blocks the machine: the audio threads run
    in real time and could keep this script from stopping them."""
    CODE = """
import os, select, sys
try:
    os.sched_setscheduler(0, os.SCHED_FIFO, os.sched_param(50))
except OSError:
    pass
if not select.select([0], [], [], float(sys.argv[2]))[0]:
    open(sys.argv[1] + '/cgroup.kill', 'w').write('1')
"""

    def __init__(self, cg, seconds):
        self.p = subprocess.Popen([sys.executable, "-c", self.CODE, cg, str(seconds)], stdin=subprocess.PIPE)

    def stop(self):
        self.p.stdin.close()
        self.p.wait(5)


class Top:
    """Every audio cycle of the own server (pw-profiler): the time unidaw needed
    until its block was done, in percent of the block, and the dropouts."""
    def __init__(self):
        self.p = subprocess.Popen(["stdbuf", "-o1M", "pw-profiler", "-J"], env=pipewire().env, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL)
        self.data = []
        self.t = threading.Thread(target=lambda: self.data.append(self.p.stdout.read()), daemon=True)
        self.t.start()

    def stop(self):
        self.p.send_signal(signal.SIGINT)      # writes the rest of its buffer
        try:
            self.p.wait(3)
        except subprocess.TimeoutExpired:
            self.p.kill()
        self.t.join(5)
        busy, late, first, last, period = [], 0, None, None, None
        for line in (self.data[0] if self.data else b"").decode(errors="replace").splitlines():
            line = line.strip().strip("[],")
            if not line.startswith("{"):
                continue
            try:
                d = json.loads(line)
            except ValueError:
                continue
            kind = d.get("type")
            if kind == "clock":
                period = d["duration"] / 48000 * 1e9
            elif kind == "driver":
                start = d["signal"]
            elif kind == "follower" and d["name"] == "unidaw" and period:
                last = d["xrun_count"]
                first = last if first is None else first
                if d["status"] == "finished" and d["finish"] > d["signal"]:
                    busy.append((d["finish"] - d["signal"]) / period * 100)
                else:
                    late += 1
        if not busy:
            return {"xruns": -1, "late": late, "cycles": 0, "mean": -1, "p99": -1, "max": -1}
        busy.sort()
        return {"xruns": last - first, "late": late, "cycles": len(busy) + late, "mean": round(statistics.mean(busy), 1),
                "p99": round(busy[int(len(busy) * 0.99)], 1), "max": round(busy[-1], 1)}


# ---- series -----------------------------------------------------------------

def broken(m):
    """The threshold for playing: a dropout, or nothing comes out any more."""
    return m["xruns"] != 0 or m["late"] > 0 or m["dspMax"] >= 100 or not m["playing"]


def edge(probe, start, cap, fine=1.25):
    """Largest n that plays and smallest that does not. probe(n) -> reading; a
    break counts only when a second reading breaks too. Goes up along the
    measured load (at most 4x), then halves the gap until it is <= fine."""
    lo, hi, rows, n = 0, None, {}, start
    while True:
        m = probe(n)
        rows[n] = m
        if broken(m):
            hi = n
        else:
            lo = n
            if lo >= cap:
                break
        if hi is None:
            n = min(cap, max(lo + 1, int(lo * min(4, 100 / max(m["dspP99"], 1)))))
        elif hi - lo <= 1 or (lo and hi / lo <= fine):
            break
        else:
            n = max(1, round((lo * hi) ** 0.5)) if lo else max(1, hi // 4)
            n = min(max(n, lo + 1), hi - 1)
    return lo, hi, rows


def record(series, row):
    row = {"series": series, "time": time.strftime("%Y-%m-%dT%H:%M:%S"), "load1": load1(), **row}
    os.makedirs(os.path.join(OUT, "data"), exist_ok=True)
    with open(os.path.join(OUT, "data", series + ".jsonl"), "a") as f:
        f.write(json.dumps(row) + "\n")
    say(series, {k: v for k, v in row.items() if k not in ("series", "time")})
    return row


def done(series):
    """Names measured in an earlier run of this series (to go on after a stop)."""
    try:
        with open(os.path.join(OUT, "data", series + ".jsonl")) as f:
            return [json.loads(x) for x in f]
    except FileNotFoundError:
        return []
