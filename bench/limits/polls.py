"""Playing while long commands run: 64 groups and 64 sidechains, three windows
each without polls, with `routing` (reads no meters) and with `levels`, 0.1 s
after the last reply. Dropouts there mean that an audio thread waits for the
main thread. python3 polls.py [groups | sidechains] ends with 1 on a dropout."""
from rig import *
import series

MODES = ("none", "routing", "levels")   # levels last: it attaches the meters


def window(i, mode, seconds=4):
    dog = Watchdog(i.cg, seconds + 60)
    i.cmd("play", on=True, **{"from": 0})
    time.sleep(1)
    top = Top()
    time.sleep(0.6)
    t0, ms = time.time(), []
    while time.time() - t0 < seconds:
        if mode != "none":
            ms.append(i.timed(mode)[0])
        time.sleep(0.1)
    r = top.stop()
    i.cmd("play", on=False)
    dog.stop()
    return {**r, "polls": len(ms), "pollMs": round(statistics.median(ms)) if ms else None}


def main(names):
    series.reading = series.lag = lambda *a, **k: {}   # only build the song
    bad = 0
    for name in names:
        LOCK.breathe("unidaw limits: polls")
        with Instance() as i:
            i.seed()
            getattr(series, name)(i, 64)
            for mode in MODES:
                for _ in range(3):
                    r = record("polls", {"what": name, "n": 64, "mode": mode, **window(i, mode)})
                    bad += r["xruns"] != 0 or r["late"] > 0
    say(f"windows with dropouts: {bad} of {len(names) * len(MODES) * 3}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:] or ["groups", "sidechains"]))
