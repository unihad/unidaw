#!/usr/bin/env python3
"""Summary of the suite run log that tests/run.sh writes (one JSON line per
run): runs and minutes per day and reason, how many of them full runs, red
or aborted, and the minutes they waited (heavy: lock for a build or an ML
test, midi: lock on the MIDI loopback, memory: free RAM) and used the CPU,
and the smallest free RAM of the machine during these runs in GB (free GB;
measured only while a run is going).
Older lines have no waits, no CPU time and no free RAM: they add nothing
there, "-" = no run of the row has the value.

    python3 tools/suite_runs.py [--days N] [--log FILE]

--days: only the last N days (default 14; 0 = all). --log: other file
(default UNIDAW_SUITE_LOG, else ~/.local/state/unidaw/suite-runs.jsonl).
"""
import argparse
import datetime
import json
import os
import sys
from collections import defaultdict


# Column -> field of the run log, in seconds
EXTRA = {"heavy": "waitHeavy", "midi": "waitMidi", "memory": "waitMemory", "cpu": "cpuSeconds"}


def default_log():
    if os.environ.get("UNIDAW_SUITE_LOG"):
        return os.environ["UNIDAW_SUITE_LOG"]
    state = os.environ.get("XDG_STATE_HOME") or os.path.expanduser("~/.local/state")
    return os.path.join(state, "unidaw", "suite-runs.jsonl")


def main():
    ap = argparse.ArgumentParser(description="Summary of the suite run log")
    ap.add_argument("--days", type=int, default=14, help="last N days (0 = all)")
    ap.add_argument("--log", default=default_log(), help="run log (JSON lines)")
    a = ap.parse_args()
    try:
        lines = open(a.log).read().splitlines()
    except FileNotFoundError:
        print(f"no run log yet: {a.log}")
        return 0
    since = (datetime.date.today() - datetime.timedelta(days=a.days - 1)).isoformat() if a.days > 0 else ""
    rows = defaultdict(lambda: {"runs": 0, "full": 0, "red": 0, "aborted": 0, "seconds": 0, "free": None, **dict.fromkeys(EXTRA)})
    bad = 0
    for line in lines:
        if not line.strip():
            continue
        try:
            r = json.loads(line)
            day = r["time"][:10]
        except (ValueError, KeyError, TypeError):
            bad += 1
            continue
        if day < since:
            continue
        for key in ((day, r.get("reason", "?")), (day, "all"), ("total", r.get("reason", "?")), ("total", "all")):
            row = rows[key]
            row["runs"] += 1
            row["full"] += r.get("selection") == "full"
            row["red"] += r.get("result") == "red"
            row["aborted"] += r.get("result") == "aborted"
            row["seconds"] += r.get("seconds", 0)
            for col, field in EXTRA.items():
                if r.get(field) is not None:
                    row[col] = (row[col] or 0) + r[field]
            free = r.get("minFreeGb")
            if free is not None and (row["free"] is None or free < row["free"]):
                row["free"] = free
    if not rows:
        print(f"no runs in the last {a.days} days ({a.log})")
        return 0
    print(f"{'day':<10}  {'reason':<10}  {'runs':>4}  {'full':>4}  {'red':>4}  {'abort':>5}  {'minutes':>7}"
          + "".join(f"  {col:>7}" for col in EXTRA) + f"  {'free GB':>7}")
    days = sorted(d for d, _ in rows if d != "total") + ["total"]
    for day in dict.fromkeys(days):
        reasons = sorted(r for d, r in rows if d == day and r != "all") + ["all"]
        for reason in reasons:
            row = rows[(day, reason)]
            print(f"{day:<10}  {reason:<10}  {row['runs']:>4}  {row['full']:>4}  {row['red']:>4}  "
                  f"{row['aborted']:>5}  {row['seconds'] / 60:>7.1f}"
                  + "".join(f"  {'-' if row[c] is None else format(row[c] / 60, '.1f'):>7}" for c in EXTRA)
                  + f"  {'-' if row['free'] is None else format(row['free'], '.2f'):>7}")
    if bad:
        print(f"{bad} unreadable lines skipped", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
