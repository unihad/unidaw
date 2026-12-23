#!/usr/bin/env python3
"""Removes the temp folders that dead test runs left behind.

A run ended by SIGKILL (or a power cut) cannot clean up: the folder of
tests/run.sh (dawd-suite-*: logs, results) and of tests/run_tests.py
(dawd-test-run-*: projects, browser profiles, everything the test programs
write to TMPDIR) stay. Each has a run.pid; the next run, whatever its own
TMPDIR, removes the folders whose process is gone. Called by both scripts at
their start; by hand: python3 tests/clean_runs.py.
"""
import glob
import os
import shutil
import tempfile
import time

KEEP_DAYS = 3   # folders without run.pid: logs of a red run, runs of older versions


def places():
    # The current TMPDIR, /tmp and the folders runs on the home disk use:
    # ~/.cache/unidaw-tests (AGENTS.md, Tests) and other names next to it.
    found = [tempfile.gettempdir(), "/tmp", *glob.glob(os.path.expanduser("~/.cache/unidaw-*"))]
    return sorted({os.path.realpath(p) for p in found})


def alive(pid):
    # Not only "the pid exists": folders on the home disk survive a reboot,
    # and then their pid may belong to any other program.
    try:
        with open(f"/proc/{pid}/cmdline", "rb") as f:
            cmd = f.read()
    except (FileNotFoundError, ProcessLookupError):
        return False
    except OSError:
        return True
    return b"run_tests.py" in cmd or b"run.sh" in cmd or b"pause_driver.py" in cmd


def dead(path):
    try:
        with open(os.path.join(path, "run.pid")) as f:
            return not alive(int(f.read()))
    except (OSError, ValueError):   # none, or just being written
        pass
    try:
        return time.time() - os.lstat(path).st_mtime > KEEP_DAYS * 86400
    except OSError:
        return False


def clean():
    for place in places():
        for name in ("dawd-test-run-*", "dawd-suite-*"):
            for path in glob.glob(os.path.join(glob.escape(place), name)):
                try:
                    mine = os.lstat(path).st_uid == os.getuid() and not os.path.islink(path)
                except OSError:   # gone meanwhile (another run cleans up too)
                    continue
                if not mine or not dead(path):
                    continue
                if os.path.isdir(path):
                    shutil.rmtree(path, ignore_errors=True)
                else:   # dawd-suite-results-* of older versions
                    try:
                        os.unlink(path)
                    except OSError:
                        pass


if __name__ == "__main__":
    clean()
