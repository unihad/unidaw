#!/usr/bin/env python3
"""Runs tests/run_tests.py the way pause_retry_flow needs it (a stop of the
suite in the middle of a test, then a second try).

  pause_driver.py freeze MARKER   only freeze_flow, calls time out after
                                  API_LIMIT s; MARKER appears right before its
                                  first render — the caller stops the suite then
  pause_driver.py cases           made-up tests with a noted stop instead of a
                                  real one, and insert_flow broken off half way
                                  with a helper process still running

Uses UNIDAW_TEST_PORT like the suite; exit code and output are the suite's.
"""
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run_tests as suite

API_LIMIT = 30   # s instead of 120, so that a short stop is enough

real_api = suite.api


def freeze(marker):
    suite.API_TIMEOUT = API_LIMIT

    def api(op, **params):
        if op == "render" and not os.path.exists(marker):
            open(marker, "w").close()
        return real_api(op, **params)
    suite.api = api
    return "freeze_flow"


def noted_stop():
    suite.pauses.append((time.monotonic(), 150.0))


def cases():
    runs = []

    def red():
        runs.append("red")
        suite.check(False, f"red, run {runs.count('red')}")

    def red_stopped():
        runs.append("red_stopped")
        noted_stop()
        suite.check(False, f"red, run {runs.count('red_stopped')}")

    def green_stopped():
        runs.append("green_stopped")
        noted_stop()
        print(f"    green, run {runs.count('green_stopped')}")

    made_up = [("case_red", red), ("case_red_stopped", red_stopped), ("case_green_stopped", green_stopped)]
    # insert_flow breaks off after its third call; the tests after it need
    # the song exactly as one whole run leaves it
    insert = dict(suite.TESTS)["insert_flow"]
    helper = []

    def broken_insert():
        if "insert" in runs:
            suite.check(helper[0].poll() is not None, "the helper process of the first try is gone")
            return insert()
        runs.append("insert")
        helper.append(subprocess.Popen(["sleep", "300"]))
        calls = []

        def api(op, **params):
            calls.append(op)
            if len(calls) == 3:
                noted_stop()
                raise TimeoutError("broken off")
            return real_api(op, **params)
        suite.api = api
        try:
            insert()
        finally:
            suite.api = real_api
    suite.TESTS[:] = [(n, broken_insert if n == "insert_flow" else fn) for n, fn in suite.TESTS[:-1]] + made_up + suite.TESTS[-1:]
    return ",".join(["treeSeed_fields", "upload_binary_and_collision", "insert_flow", "state_trackList", "treeBranch_fields"]
                    + [n for n, _ in made_up])


os.environ["UNIDAW_TESTS"] = freeze(sys.argv[2]) if sys.argv[1] == "freeze" else cases()
sys.exit(suite.main())
