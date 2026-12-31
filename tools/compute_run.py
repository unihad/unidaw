#!/usr/bin/env python3
"""One budget of processes and memory for all compute runs on the machine
(fits, checks, sweeps), also when several agents compute at the same time.

    tools/compute_run.py [--gb N] [--jobs N] -- COMMAND [ARG ...]

A run takes a share of the budget (default 5 GB and 8 worker processes; the
budget is 10 GB and 16) and gives it back when its last process ends. If the
share is not free, or the machine has too little memory left, the run waits;
the first one that waits is the first one that goes on. The run then lives in
its own systemd scope: at more memory than its share the kernel ends this
run (exit 137, "Killed"), nothing else on the machine; its CPU time is held to
the share of cores as well.

Python scripts need no command in front: importing measure_effect or
fit_effect calls guard(), and then the first process pool of the script
(multiprocessing.Pool, ProcessPoolExecutor) takes the default share and gets
at most that many workers; compute_hook.py does the same for every script in
the run folders. A script that needs more memory, starts its processes in
another way or is not covered runs through the command above.

scratch() makes a temp folder on the disk (not in /tmp, that is RAM) that goes
at the end of the process, also on SIGTERM; what a run ended by SIGKILL leaves
behind goes with the next scratch().

A script folder must not hold a file named like a module of Python (glob.py,
wave.py): Python itself loads it instead of the real one, at an error too,
and a script that starts processes then starts itself again without end.
Importing this file stops with its name.

UNIDAW_COMPUTE_DIR: other folder for budget and temp folders (default
~/.cache/unidaw-compute), only for tests.
"""
import os
import sys


def refuse_shadows():
    """Ends the script if a file in front of Python's own modules has the name of one."""
    own = os.path.dirname(os.__file__)
    for folder in sys.path[:sys.path.index(own)] if own in sys.path else []:
        folder = folder or os.getcwd()
        for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
            path = os.path.join(folder, name)
            if name.removesuffix(".py") in sys.stdlib_module_names and (
                    name.endswith(".py") or os.path.isfile(os.path.join(path, "__init__.py"))):
                # not an ImportError: the hook of Ubuntu for uncaught errors imports glob
                raise SystemExit(f"compute_run: rename {path}: Python has a module of that name and would load this file instead")


refuse_shadows()   # before the imports below, they would load such a file

import argparse  # noqa: E402
import concurrent.futures  # noqa: E402
import ctypes  # noqa: E402
import fcntl  # noqa: E402
import glob  # noqa: E402
import json  # noqa: E402
import multiprocessing  # noqa: E402
import multiprocessing.pool  # noqa: E402
import multiprocessing.util  # noqa: E402
import shutil  # noqa: E402
import signal  # noqa: E402
import subprocess  # noqa: E402
import tempfile  # noqa: E402
import threading  # noqa: E402
import time  # noqa: E402

TOTAL_GB, TOTAL_JOBS = 10.0, 16
RUN_GB, RUN_JOBS = 5.0, 8
SPARE_GB = 2.0   # stays free on the machine
TASKS = 256      # threads of one run: 8 workers with the 16 threads numpy may start in each, and some
INSIDE = "UNIDAW_COMPUTE_JOBS"   # set in a run that has its share: its number of workers

_held = None   # share file; its lock ends with the last process that has it open


def home():
    return os.environ.get("UNIDAW_COMPUTE_DIR") or os.path.expanduser("~/.cache/unidaw-compute")


def say(text):
    print(f"compute_run: {text}", file=sys.stderr, flush=True)


def try_lock(f):
    try:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        return True
    except BlockingIOError:
        return False


def available_gb(meminfo="/proc/meminfo"):
    with open(meminfo) as f:
        return next(int(line.split()[1]) for line in f if line.startswith("MemAvailable:")) / 1048576


def own_cgroup():
    try:
        with open("/proc/self/cgroup") as f:
            return "/sys/fs/cgroup" + next(line[3:].strip() for line in f if line.startswith("0::"))
    except (OSError, StopIteration):
        return None


def active_runs(folder):
    """Shares in use; files of ended runs are removed."""
    runs = []
    for path in glob.glob(os.path.join(glob.escape(folder), "*.json")):
        with open(path) as f:
            if try_lock(f):
                os.unlink(path)
            else:
                runs.append(json.load(f))
    return runs


def used_gb(run):
    try:
        with open(os.path.join(run["cgroup"], "memory.current")) as f:
            return int(f.read()) / 2 ** 30
    except (OSError, TypeError):   # no scope: nothing known, count the whole share
        return 0.0


def blocked(gb, jobs, runs, free):
    """Why a run cannot start now, or None."""
    busy_gb, busy_jobs = sum(r["gb"] for r in runs), sum(r["jobs"] for r in runs)
    if busy_gb + gb > TOTAL_GB or busy_jobs + jobs > TOTAL_JOBS:
        return f"{len(runs)} other run(s) hold {busy_gb:g} of {TOTAL_GB:g} GB and {busy_jobs} of {TOTAL_JOBS} processes"
    # what the others may still take of their shares is not free
    left = free - sum(max(0.0, r["gb"] - used_gb(r)) for r in runs)
    if left < gb + SPARE_GB:
        return f"only {max(0.0, left):.1f} GB of memory free, {gb + SPARE_GB:g} GB needed"
    return None


def take_share(gb, jobs):
    folder = os.path.join(home(), "runs")
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(home(), "queue.lock"), "w") as queue:
        if not try_lock(queue):
            say(f"waiting for {gb:g} GB and {jobs} processes (another run waits in front)")
            fcntl.flock(queue, fcntl.LOCK_EX)
        said = False
        while why := blocked(gb, jobs, active_runs(folder), available_gb()):
            if not said:
                say(f"waiting for {gb:g} GB and {jobs} processes: {why}")
                said = True
            time.sleep(1)
        fd, path = tempfile.mkstemp(suffix=".json", dir=folder)
        f = os.fdopen(fd, "r+")
        fcntl.flock(f, fcntl.LOCK_EX)
        write_share(f, gb, jobs, None)   # before the queue goes on
    return f


def write_share(f, gb, jobs, cgroup):
    f.seek(0)
    f.truncate()
    json.dump({"pid": os.getpid(), "gb": gb, "jobs": jobs, "cgroup": cgroup, "command": sys.argv[:4]}, f)
    f.flush()


def enter_scope(gb, jobs):
    """Moves this process into a systemd scope with the limits; its cgroup, or
    None without a systemd user session."""
    name = f"unidaw-compute-{os.getpid()}-{time.time_ns() // 1000000}.scope"
    props = [("Description", "s", "unidaw compute run"), ("PIDs", "au", "1", str(os.getpid())),
             ("MemoryMax", "t", str(int(gb * 2 ** 30))), ("MemorySwapMax", "t", "0"), ("OOMPolicy", "s", "kill"),
             ("TasksMax", "t", str(TASKS)), ("CPUQuotaPerSecUSec", "t", str(jobs * 1000000)),
             ("CollectMode", "s", "inactive-or-failed")]
    cmd = ["busctl", "--user", "call", "org.freedesktop.systemd1", "/org/freedesktop/systemd1",
           "org.freedesktop.systemd1.Manager", "StartTransientUnit", "ssa(sv)a(sa(sv))", name, "fail", str(len(props))]
    cmd += [x for p in props for x in p] + ["0"]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
        error = r.stderr.strip()
    except (OSError, subprocess.TimeoutExpired) as e:
        error = str(e)
    end = time.monotonic() + 10
    while not error and time.monotonic() < end:
        cgroup = own_cgroup()
        if cgroup and cgroup.endswith("/" + name):
            return cgroup
        time.sleep(0.02)
    say(f"no systemd scope, the memory limit is not enforced ({error or 'not moved in 10 s'})")
    return None


def die_with_parent():
    ctypes.CDLL(None).prctl(1, signal.SIGKILL)   # PR_SET_PDEATHSIG


def enter(gb=RUN_GB, jobs=RUN_JOBS):
    """Takes a share of the budget for this process and all it starts; waits
    until it is free. Inside a run that has one already: nothing."""
    global _held
    if os.environ.get(INSIDE):
        return
    if not (0 < gb <= TOTAL_GB and 0 < jobs <= TOTAL_JOBS):
        raise SystemExit(f"compute_run: a run gets at most {TOTAL_GB:g} GB and {TOTAL_JOBS} processes")
    _held = take_share(gb, jobs)
    write_share(_held, gb, jobs, enter_scope(gb, jobs))
    os.environ[INSIDE] = str(jobs)
    # A worker of a killed script would wait for work for ever and keep the share
    os.register_at_fork(after_in_child=die_with_parent)
    say(f"at most {gb:g} GB and {jobs} processes for this run")


def workers(wanted=None):
    """Number of workers for a pool, within the share."""
    most = int(os.environ.get(INSIDE) or RUN_JOBS)
    if wanted and wanted > most:
        say(f"{most} workers instead of {wanted}")
    return min(wanted or most, most)


def guard():
    """From now on the first process pool of this process takes a share."""
    pool, executor = multiprocessing.pool.Pool, concurrent.futures.ProcessPoolExecutor
    if getattr(pool, "unidaw_guard", False):
        return
    pool.unidaw_guard = True
    pool_init, executor_init = pool.__init__, executor.__init__

    def init_pool(self, processes=None, *args, **kw):
        if not isinstance(self, multiprocessing.pool.ThreadPool):
            enter()
            processes = workers(processes)
        pool_init(self, processes, *args, **kw)

    def init_executor(self, max_workers=None, *args, **kw):
        enter()
        executor_init(self, workers(max_workers), *args, **kw)

    pool.__init__, executor.__init__ = init_pool, init_executor


_scratch = {}   # folder -> (pid that made it, lock file)


def _remove(path):
    pid, lock = _scratch.get(path, (None, None))
    if pid != os.getpid():   # a forked worker has the entry too
        return
    del _scratch[path]
    shutil.rmtree(path, ignore_errors=True)
    lock.close()


def _on_signal(num, frame):
    for path in list(_scratch):
        _remove(path)
    signal.signal(num, signal.SIG_DFL)
    os.kill(os.getpid(), num)


def _clean_scratch(base):
    for path in glob.glob(os.path.join(glob.escape(base), "*", "")):
        try:
            with open(os.path.join(path, ".lock")) as f:
                dead = try_lock(f)
        except FileNotFoundError:   # killed between mkdtemp and lock
            dead = True
        if dead:
            shutil.rmtree(path, ignore_errors=True)
    # fit_effect before this file existed: no lock, so only what stood still for a day
    for path in glob.glob("/tmp/fit-effect-*"):
        try:
            st = os.lstat(path)
        except OSError:
            continue
        if st.st_uid == os.getuid() and time.time() - st.st_mtime > 86400:
            shutil.rmtree(path, ignore_errors=True)


def scratch(prefix="run-", owner=None):
    """Temp folder on the disk; goes with `owner` (an object), at the latest at
    the end of the process that made it — main process or pool worker."""
    base = os.path.join(home(), "tmp")
    os.makedirs(base, exist_ok=True)
    with open(os.path.join(home(), "tmp.lock"), "w") as f:   # no cleaning between mkdtemp and lock
        fcntl.flock(f, fcntl.LOCK_EX)
        _clean_scratch(base)
        path = tempfile.mkdtemp(prefix=prefix, dir=base)
        lock = open(os.path.join(path, ".lock"), "w")
        fcntl.flock(lock, fcntl.LOCK_EX)
    _scratch[path] = (os.getpid(), lock)
    # Finalize also runs in pool workers, atexit does not
    multiprocessing.util.Finalize(owner, _remove, args=(path,), exitpriority=-1)
    if threading.current_thread() is threading.main_thread():
        for num in (signal.SIGTERM, signal.SIGHUP):
            if signal.getsignal(num) is signal.SIG_DFL:
                signal.signal(num, _on_signal)
    return path


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--gb", type=float, default=RUN_GB, help=f"memory of the run (default {RUN_GB:g}, at most {TOTAL_GB:g})")
    ap.add_argument("--jobs", type=int, default=RUN_JOBS, help=f"processes (default {RUN_JOBS}, at most {TOTAL_JOBS})")
    ap.add_argument("command", nargs=argparse.REMAINDER)
    args = ap.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if not command:
        ap.error("no command")
    enter(args.gb, args.jobs)
    if _held:
        os.set_inheritable(_held.fileno(), True)   # the command keeps the share
    for name in ("OPENBLAS_NUM_THREADS", "OMP_NUM_THREADS"):   # the processes are the parallel part
        os.environ.setdefault(name, "1")
    try:
        os.execvp(command[0], command)
    except OSError as e:
        raise SystemExit(f"compute_run: {command[0]}: {e.strerror}")


if __name__ == "__main__":
    main()
