"""Analyses and AI jobs by length of the file: python3 analysis.py [minutes ...].
The file is a rendered song of the test material (drums, bass, chords). "own
song" analyzes such a song in the project itself, which is rendered first."""
import http.client
import math
import threading

from plugins import chord
from rig import *

SEC = "Section 1"
OPS = [("analyze", {}), ("detectTempo", {}), ("detectKey", {}), ("analyzeStructure", {}), ("analyzeHarmony", {}), ("describeDrums", {}),
       ("extractGroove", {}), ("audioToMidi", {}), ("findRepeats", {"start": 0, "end": 8}), ("findClicks", {}), ("analyzePitch", {})]
OWN = "analyze own song"
JOBS = [("separateStems 4", {"stems": ["drums", "bass", "other", "vocals"]}), ("separateStems 6", {"stems": 6}), ("separateStems drumKit", {"stems": "drumKit"})]


def song(minutes):
    path = os.path.join(OUT, "material", f"song-{minutes}min.wav")
    if os.path.exists(path):
        return path
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with Instance() as i:
        material(i)
        one = os.path.join(WORK, "one.wav")
        i.cmd("render", 300, file=one, bitDepth=16)
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-stream_loop", "-1", "-i", one, "-t", str(minutes * 60), path], check=True)
    return path


def material(i, minutes=0):
    """16 s of drums, bass and chords, or that repeated up to a song of so many minutes."""
    i.seed(seconds=max(16, minutes * 60))
    for name, inst, notes in (("Kit", "Drum Kit", [{"pitch": (36, 42, 38, 42)[k % 4], "beat": k / 2, "beats": 0.25, "velocity": 110} for k in range(64)]),
                              ("Bass", "4OSC", [{"pitch": 36 + (0, 5, 7, 3)[k // 8 % 4], "beat": k, "beats": 0.8} for k in range(32)]),
                              ("Keys", "4OSC", [{"pitch": 60 + p + (0, 5, 7, 3)[k % 4], "beat": k * 4, "beats": 3.5, "velocity": 70} for k in range(8) for p in (0, 4, 7)])):
        i.cmd("createTrack", type="midi", instrument=inst, name=name)
        i.cmd("addMidiClip", track=name, section=SEC, startBeat=0, lengthBeats=32, name="C", notes=notes)
        if minutes:
            i.cmd("duplicateClip", 300, track=name, name="C", count=math.ceil(minutes * 60 / 16) - 1)


def watched(i, call):
    """Runs call and measures the longest wait of another command and the peak RAM meanwhile."""
    stop, worst, ram = threading.Event(), [0.0], [0]

    def poll():
        while not stop.is_set():
            t = time.perf_counter()
            try:
                i.raw("treeState", 900)
            except Exception:
                pass
            worst[0] = max(worst[0], (time.perf_counter() - t) * 1000)
            ram[0] = max(ram[0], i.ram_mb())
            time.sleep(0.2)
    base = i.ram_mb()
    th = threading.Thread(target=poll)
    t = time.perf_counter()
    th.start()
    try:
        r = call()
    finally:
        s = time.perf_counter() - t
        stop.set()
        th.join()
    return {"seconds": round(s, 2), "blocksOthersMs": round(worst[0]), "ramMb": ram[0], "ramGrowthMb": ram[0] - base}, r


def main():
    for minutes in [float(a) if "." in a else int(a) for a in sys.argv[1:]] or [1, 4, 12, 60]:
        have = {r["what"] for r in done("analysis") if r["minutes"] == minutes}
        for what, p in OPS + [(OWN, {})] + JOBS:
            if what in have or (what.startswith("separate") and minutes > 4) or (what == OWN and minutes > 12):
                continue
            LOCK.breathe("unidaw limits: analysis")
            f = what != OWN and song(minutes)
            try:
                with Instance() as i:
                    if what == OWN:
                        material(i, minutes)
                    else:
                        i.seed()
                        p = {**p, "file": f}

                    def call():
                        r = i.cmd(what.split()[0], 900, **p)
                        end = time.time() + 1500
                        while r.get("job") and time.time() < end:
                            st = i.cmd("jobStatus", 90, job=r["job"], wait=30)
                            if st.get("status") != "running":
                                return st
                        return r
                    m, r = watched(i, call)
                    row = {**m, "status": r.get("status"), "note": str(r.get("error") or r.get("message") or "")[:200]}
            except (Exception, http.client.HTTPException) as e:
                row = {"error": f"{type(e).__name__}: {e}"[:300]}
            if row.get("seconds"):
                row["xRealTime"] = round(minutes * 60 / row["seconds"], 1)
            record("analysis", {"what": what, "minutes": minutes, **row})


if __name__ == "__main__":
    main()
