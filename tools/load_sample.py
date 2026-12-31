#!/usr/bin/env python3
"""Sample the load of the machine until SIGTERM/SIGINT, then print a summary.

    python3 tools/load_sample.py <out.csv> [interval_s]

Columns per sample: seconds, load1, MemAvailable (GB), swap used (GB),
PSI cpu some avg10, PSI memory some/full avg10 (%), oom kills since start.
PSI (pressure stall information) is the share of time in which tasks waited
for CPU or memory — "memory full" > 0 means the desktop stalls too.
Used by tools/measure_parallel.sh.
"""
import signal
import sys
import time


def meminfo():
    m = {}
    with open("/proc/meminfo") as f:
        for line in f:
            k, v = line.split(":", 1)
            m[k] = int(v.split()[0]) / 1024 / 1024   # kB -> GB
    return m


def psi(kind):
    out = {}
    with open(f"/proc/pressure/{kind}") as f:
        for line in f:
            parts = line.split()
            out[parts[0]] = float(parts[1].split("=")[1])
    return out


def oom_kills():
    with open("/proc/vmstat") as f:
        for line in f:
            if line.startswith("oom_kill "):
                return int(line.split()[1])
    return 0


def main():
    out = open(sys.argv[1], "w")
    interval = float(sys.argv[2]) if len(sys.argv) > 2 else 2.0
    stop = []
    signal.signal(signal.SIGTERM, lambda *_: stop.append(1))
    signal.signal(signal.SIGINT, lambda *_: stop.append(1))
    start = time.monotonic()
    oom0 = oom_kills()
    swap0 = None
    rows = []
    out.write("t,load1,mem_avail_gb,swap_used_gb,cpu_some,mem_some,mem_full,oom\n")
    while not stop:
        m = meminfo()
        swap = m["SwapTotal"] - m["SwapFree"]
        if swap0 is None:
            swap0 = swap
        with open("/proc/loadavg") as f:
            load1 = float(f.read().split()[0])
        cpu, mem = psi("cpu"), psi("memory")
        row = (time.monotonic() - start, load1, m["MemAvailable"], swap,
               cpu["some"], mem["some"], mem["full"], oom_kills() - oom0)
        rows.append(row)
        out.write("%.0f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%d\n" % row)
        out.flush()
        time.sleep(interval)
    if not rows:
        return

    def pct(col, q):
        v = sorted(r[col] for r in rows)
        return v[min(len(v) - 1, int(q * len(v)))]

    print(f"duration {rows[-1][0] / 60:.1f} min, {len(rows)} samples")
    print(f"load1: max {max(r[1] for r in rows):.1f}, p90 {pct(1, 0.9):.1f}, mean {sum(r[1] for r in rows) / len(rows):.1f}")
    print(f"MemAvailable: min {min(r[2] for r in rows):.1f} GB")
    print(f"swap used: start {swap0:.1f} GB, max {max(r[3] for r in rows):.1f} GB")
    print(f"PSI cpu some avg10: max {max(r[4] for r in rows):.0f} %, p90 {pct(4, 0.9):.0f} %")
    print(f"PSI memory some avg10: max {max(r[5] for r in rows):.0f} %; full avg10: max {max(r[6] for r in rows):.0f} %")
    print(f"OOM kills: {rows[-1][7]}")


if __name__ == "__main__":
    main()
