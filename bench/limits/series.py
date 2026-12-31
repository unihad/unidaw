"""One quantity after the other until it breaks or gets too slow.

    python3 series.py [name ...]     all series of SERIES, or these; what is
                                     measured already is left out

Every series starts a fresh instance per size. A row holds the reading while
playing (play) and the time of the usual actions on the main thread (lag)."""
import concurrent.futures

from clone import grow
from modules import COMP
from plugins import chord, material, strand
from rig import *

SEC = "Section 1"
STOP_MS = 20000      # an action slower than this ends the series
PLAY = ("xruns", "late", "dspMean", "dspP99", "dspMax", "cpuCores", "ramMb", "positionMaxMs", "mainDb")


def reading(i, seconds=3.0, **kw):
    m = i.play(seconds, 1.5, **kw)
    if broken(m):                                   # counts only when it happens again
        m = i.play(seconds, 1.0, **kw)
    return {**{k: m[k] for k in PLAY}, "breaks": broken(m)}


def lag(i, track="T", structure=True):
    """Milliseconds of the calls the UI and an agent make all the time."""
    out = {}
    calls = [("stateMs", "state", {"matrix": False}), ("fullStateMs", "state", {}), ("levelsMs", "levels", {}), ("faderMs", "trackMix", {"track": track, "volumeDb": -3}), ("undoMs", "undo", {})]
    if structure:
        calls += [("addTrackMs", "createTrack", {"type": "audio", "name": "New"}), ("undo2Ms", "undo", {})]
    for key, op, p in calls:
        try:
            out[key] = round(i.timed(op, timeout=300, **p)[0])
            if op == "state":
                out[key[:-2] + "Mb"] = round(i.bytes / 1e6, 2)
        except Failed as e:
            out[key[:-2] + "Failed"] = str(e)[:160]
    return out


def audio_track(i, name="T", file="a.wav"):
    i.cmd("createTrack", type="audio", name=name)
    i.cmd("addClip", track=name, file=material(file), section=SEC, start=0, name="Clip")


def cloned(i, n, make):
    make(i)
    return {"openMs": round(grow(i, n)[0]), **reading(i, meters=n <= 32), **lag(i)}


# ---- songs ------------------------------------------------------------------

def audio_tracks(i, n):
    return cloned(i, n, audio_track)


def warped_tracks(i, n):
    def make(i):
        audio_track(i)
        i.cmd("warpClip", track="T", name="Clip", markers=[{"source": 0, "beat": 0}, {"source": 10, "beat": 21}, {"source": 20, "beat": 41}], sourceBpm=120)
    return cloned(i, n, make)


def stretched_tracks(i, n):
    def make(i):
        audio_track(i)
        i.cmd("stretchClip", track="T", name="Clip", ratio=0.9)
    return cloned(i, n, make)


def spread(i, n, tracks, add):
    """n clips on a few tracks, all in one section."""
    t = time.perf_counter()
    i.batch([add(k % tracks, k // tracks) for k in range(n)])
    return round((time.perf_counter() - t) * 1000 / n, 1)


def audio_clips(i, n):
    tracks = 8
    for k in range(tracks):
        i.cmd("createTrack", type="audio", name=f"T{k}")
    step = 30 * tracks / n
    f = material("a.wav")
    ms = spread(i, n, tracks, lambda t, k: {"op": "addClip", "track": f"T{t}", "file": f, "section": SEC, "start": round(k * step, 4),
                                          "sourceStart": 0, "sourceLength": round(step * 0.95, 4), "name": f"c{t}-{k}"})
    return {"addMsPerClip": ms, **reading(i), **lag(i, "T0"), **reopen(i)}


def midi_clips(i, n):
    tracks = 8
    for k in range(tracks):
        i.cmd("createTrack", type="midi", instrument="4OSC", name=f"T{k}")
    step = 60 * tracks / n
    ms = spread(i, n, tracks, lambda t, k: {"op": "addMidiClip", "track": f"T{t}", "section": SEC, "startBeat": round(k * step, 4),
                                          "lengthBeats": round(step * 0.95, 4), "name": f"c{t}-{k}",
                                          "notes": [{"pitch": 60, "beat": 0, "beats": round(step / 2, 4)}]})
    return {"addMsPerClip": ms, **reading(i), **lag(i, "T0"), **reopen(i)}


def notes_in_a_clip(i, n):
    i.cmd("createTrack", type="midi", instrument="4OSC", name="T")
    i.cmd("addMidiClip", track="T", section=SEC, startBeat=0, lengthBeats=60, name="N", notes=chord(1))
    notes = [{"pitch": 36 + k % 48, "beat": round(k * 59 / n, 5), "beats": 0.05} for k in range(n)]
    out = {"setNotesMs": round(i.timed("setMidiNotes", timeout=300, track="T", name="N", notes=notes)[0]),
           "readNotesMs": round(i.timed("clipNotes", timeout=300, track="T", name="N")[0]),
           "editNoteMs": round(i.timed("editNotes", timeout=300, track="T", name="N", add=[{"pitch": 90, "beat": 1, "beats": 1}])[0])}
    return {**out, **reading(i), **lag(i), **reopen(i)}


def song_minutes(i, n):
    """A song of n minutes: 8 tracks, a new 30 s clip every 30 s, a section every 2 min."""
    i.cmd("updateSection", name=SEC, length=120)
    i.batch([{"op": "addSection", "name": f"S{k}", "length": 120} for k in range(1, max(1, n // 2))])
    for t in range(8):
        i.cmd("createTrack", type="audio", name=f"T{t}")
        i.cmd("addClip", track=f"T{t}", file=material("a.wav"), section=SEC, start=0, name="Clip")
        left, last = n * 2 - 1, "Clip"
        while left > 0:                             # 64 copies are the most per call
            i.cmd("duplicateClip", 300, track=f"T{t}", name=last, count=min(64, left))
            left -= 64
            last = max((c for x in i.cmd("state")["trackList"] if x["name"].split(".")[0] == f"T{t}" for c in x["clips"]), key=lambda c: c["start"])["name"]
    ms, _ = i.timed("render", timeout=600, file=os.path.join(WORK, "r.wav"))
    return {"renderMs": round(ms), "renderX": round(n * 60000 / ms, 1), **reading(i), **lag(i, "T0"), **reopen(i)}


def reopen(i):
    c, _ = i.timed("treeClose", timeout=300)
    o, _ = i.timed("treeOpen", timeout=600, dir=i.dir)
    return {"closeMs": round(c), "openMs": round(o)}


# ---- effects, routing, modulation -------------------------------------------

def chain_length(i, n):
    """n compressors in a row on one track: runs on one core."""
    strand(i, COMP, 1, 0)
    for _ in range(n - 1):
        i.cmd("addPlugin", track="T", name="Compressor", format="builtin")
    return {**reading(i), **lag(i)}


def mixed_buffer(i, n):
    """Capacity by buffer size is in buffer_<size>: n tracks 4OSC + EQ + compressor, 4 voices."""
    def make(i):
        i.cmd("createTrack", type="midi", instrument="4OSC", name="T")
        i.cmd("addPlugin", track="T", name="Equaliser", format="builtin")
        i.cmd("addPlugin", track="T", name="Compressor", format="builtin")
        i.cmd("addMidiClip", track="T", section=SEC, startBeat=0, lengthBeats=60, notes=chord(4))
    make(i)
    grow(i, n)
    return reading(i, meters=False)


def groups(i, n):
    """n groups with one track each."""
    i.batch([{"op": "createTrack", "type": "audio", "name": f"T{k}"} for k in range(n)])
    i.batch([{"op": "addClip", "track": f"T{k}", "file": material("a.wav"), "section": SEC, "start": 0} for k in range(n)])
    t = time.perf_counter()
    i.batch([{"op": "createGroup", "name": f"G{k}", "tracks": [f"T{k}"]} for k in range(n)])
    return {"addMsPerGroup": round((time.perf_counter() - t) * 1000 / n), **reading(i), **lag(i, "T0")}


def sends(i, n):
    """n sends: 16 tracks into n / 16 reverbs."""
    i.batch([{"op": "createTrack", "type": "audio", "name": f"T{k}"} for k in range(16)])
    i.batch([{"op": "addClip", "track": f"T{k}", "file": material("a.wav"), "section": SEC, "start": 0} for k in range(16)])
    t = time.perf_counter()
    for r in range(n // 16):
        i.cmd("addPlugin", name="Reverb", format="builtin", label=f"R{r}")
        i.cmd("connect", **{"from": f"R{r}", "to": "main"})
        i.batch([{"op": "connect", "from": f"T{k}", "to": f"R{r}", "level": 0.2, "send": True} for k in range(16)])
    return {"addMsPerSend": round((time.perf_counter() - t) * 1000 / n), **reading(i), **lag(i, "T0")}


def sidechains(i, n):
    """n compressors, each keyed by the track Key."""
    audio_track(i, "Key")
    for k in range(n):
        i.cmd("createTrack", type="audio", name=f"T{k}")
        i.cmd("addClip", track=f"T{k}", file=material("a.wav"), section=SEC, start=0)
        i.cmd("addPlugin", track=f"T{k}", name="Compressor", format="builtin", label=f"C{k}")
        i.cmd("connect", **{"from": "Key", "to": f"C{k}", "sidechain": True})
    return {**reading(i), **lag(i, "T0")}


def modulated(i, n, op, **p):
    """n modulated parameters: the threshold and ratio … of compressors."""
    mods = max(1, -(-n // 4))
    for t in range(-(-mods // 4)):
        audio_track(i, f"T{t}")
        for _ in range(min(4, mods - t * 4)):
            i.cmd("addPlugin", track=f"T{t}", name="Compressor", format="builtin")
    ids = [a["param"] for a in i.cmd("listAutomatable")["params"] if str(a["param"]).startswith("p")]
    names = [x for x in ids if any(w in x.lower() for w in ("threshold", "ratio", "attack", "release"))][:n]
    if len(names) < n:
        raise Failed(f"only {len(names)} parameters: {ids[:8]}")
    t = time.perf_counter()
    i.batch([{"op": op, "param": x, **p} for x in names])
    return {"addMsEach": round((time.perf_counter() - t) * 1000 / n), **reading(i), **lag(i, "T0")}


def lfos(i, n):
    return modulated(i, n, "setModifier", type="lfo", wave="sine", rate=2, depth=0.3)


def automation_curves(i, n):
    return modulated(i, n, "setAutomation", points=[{"time": k / 2, "value": 0.2 + 0.5 * (k % 2)} for k in range(60)])


def automation_points(i, n):
    """n points on one volume curve."""
    audio_track(i)
    pts = [{"time": round(k * 30 / n, 5), "value": -20 + 15 * (k % 2)} for k in range(n)]
    ms, _ = i.timed("setAutomation", timeout=300, param="t0.volume", points=pts)
    rd, _ = i.timed("automation", timeout=300, param="t0.volume")
    return {"setMs": round(ms), "readMs": round(rd), **reading(i), **lag(i), **reopen(i)}


# ---- song tree --------------------------------------------------------------

def tree_nodes(i, n, wide=False):
    audio_track(i)
    t = time.perf_counter()
    for k in range(n):
        i.cmd("treeBranch", 300, label=f"n{k}", **({"node": 1} if wide else {}))
        i.cmd("trackMix", 300, track="T", volumeDb=-(k % 20) - 1)
    each = (time.perf_counter() - t) * 1000 / n
    out = {"branchAndEditMs": round(each), "treeStateMs": round(i.timed("treeState")[0]), "treeStateMb": round(i.bytes / 1e6, 2),
           "toSeedMs": round(i.timed("treeCheckout", node=1)[0]), "toLastMs": round(i.timed("treeCheckout", node=n + 1)[0])}
    out["diskMb"] = round(sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(i.dir) for f in fs) / 1e6, 1)
    return {**out, **lag(i), **reopen(i)}


def tree_wide(i, n):
    return tree_nodes(i, n, wide=True)


def undo_steps(i, n):
    audio_track(i)
    ram = i.ram_mb()
    i.batch([{"op": "trackMix", "track": "T", "volumeDb": -(k % 20) - 1} if k % 2 else {"op": "addMarker", "name": f"m{k}", "time": k * 30 / n} for k in range(n)])
    out = {"ramGrowthMb": i.ram_mb() - ram, "undo1Ms": round(i.timed("undo")[0])}
    try:
        ms, r = i.timed("undo", timeout=600, steps=n - 2)
        out.update(undoAllMs=round(ms), undone=r.get("undone") if not isinstance(r.get("undone"), list) else len(r["undone"]))
    except Failed as e:
        out["undoAll"] = str(e)[:200]
    return {**out, **lag(i)}


def open_projects(i, n):
    strand(i, COMP, 4, 0)
    for k in range(1, n):
        i.cmd("treeSeed", dir=os.path.join(WORK, f"p{k}"), keepOpen=True)
        i.cmd("treeSettings", autoBranch=False)
        s = i.cmd("state")["sections"][0]["name"]
        i.cmd("updateSection", name=s, length=30)
        i.cmd("createTrack", type="audio", name="T")
        i.cmd("addClip", track="T", file=material("a.wav"), section=s, start=0)
        i.cmd("addPlugin", track="T", name="Compressor", format="builtin")
    out = {"switchMs": round(i.timed("switchProject", project=i.dir)[0])}
    return {**out, **reading(i), **lag(i)}


# ---- render, freeze, record, API --------------------------------------------

def render(i, n):
    """n tracks 4OSC + EQ + compressor, 30 s."""
    mixed_make(i)
    grow(i, n)
    a, _ = i.timed("render", timeout=600, file=os.path.join(WORK, "r.wav"))
    f, _ = i.timed("freezeTrack", timeout=600, track="T")
    i.cmd("undo", 300)
    s, _ = i.timed("renderStems", timeout=600, dir=os.path.join(WORK, "stems"))
    return {"renderMs": round(a), "renderX": round(30000 / a, 1), "freezeMs": round(f), "stemsMs": round(s), "stemsX": round(30000 / s, 2), "ramMb": i.ram_mb()}


def mixed_make(i):
    i.cmd("createTrack", type="midi", instrument="4OSC", name="T")
    i.cmd("addPlugin", track="T", name="Equaliser", format="builtin")
    i.cmd("addPlugin", track="T", name="Compressor", format="builtin")
    i.cmd("addMidiClip", track="T", section=SEC, startBeat=0, lengthBeats=60, notes=chord(4))


def record_tracks(i, n):
    """n tracks record the same (silent) stereo input at once for 5 s."""
    i.batch([{"op": "createTrack", "type": "audio", "name": f"T{k}"} for k in range(n)])
    dev = next(x["name"] for x in i.cmd("listInputs")["inputs"] if x["type"] == "audio")
    i.batch([{"op": "armTrack", "track": f"T{k}", "input": dev} for k in range(n)])
    on, _ = i.timed("record", timeout=300, on=True, section=SEC)
    time.sleep(1.5)
    top = Top()
    time.sleep(5)
    m = top.stop()
    ram, cpu = i.ram_mb(), None
    off, r = i.timed("record", timeout=600, on=False)
    # Seconds of sound per track (24 bit stereo), a lost take is 0: clips alone do not show an empty file
    secs = [max(0, os.path.getsize(f) - 784) / 288000 for f in r.get("files", [])] + [0] * n
    full = sum(x > 5 for x in secs[:n])
    return {"startMs": round(on), "stopMs": round(off), "xruns": m["xruns"], "late": m["late"], "dspP99": m["p99"], "dspMax": m["max"],
            "breaks": m["xruns"] != 0 or m["late"] > 0 or full < n, "ramMb": ram, "clips": i.cmd("state").get("clips"), "fullTakes": full}


def api_clients(i, n):
    """n clients call at the same time for 3 s: a read without the main thread (position) and one on it (treeState)."""
    strand(i, COMP, 4, 0)
    grow(i, 4)
    out = {}
    for op in ("position", "treeState"):
        end, ms, bad = time.time() + 3, [], []

        def client(_):
            while time.time() < end:
                t = time.perf_counter()
                try:
                    i.raw(op, 30)
                    ms.append((time.perf_counter() - t) * 1000)
                except Exception as e:
                    bad.append(repr(e)[:80])
        with concurrent.futures.ThreadPoolExecutor(n) as pool:
            list(pool.map(client, range(n)))
        ms.sort()
        out.update({op + "PerS": round(len(ms) / 3), op + "P50": round(ms[len(ms) // 2], 1), op + "P99": round(ms[int(len(ms) * .99)], 1), op + "Errors": len(bad)})
    return out


def batch_size(i, n):
    """One batch of n fader moves."""
    audio_track(i)
    r = {}
    try:
        ms, r = i.timed("batch", timeout=600, commands=[{"op": "trackMix", "track": "T", "volumeDb": -(k % 20) - 1} for k in range(n)])
        return {"ms": round(ms), "msEach": round(ms / n, 2)}
    except Failed as e:
        return {"refused": str(e)[:160], "breaks": True}


SERIES = {   # name: (function, sizes, instance options)
    "audio_tracks": (audio_tracks, (16, 64, 128, 256, 384), {}),
    "warped_tracks": (warped_tracks, (8, 16, 32, 64, 128), {}),
    "stretched_tracks": (stretched_tracks, (16, 64, 128), {}),
    "audio_clips": (audio_clips, (80, 320, 1280, 2560, 5120), {}),
    "midi_clips": (midi_clips, (80, 320, 1280, 2560, 5120), {}),
    "notes_in_a_clip": (notes_in_a_clip, (1000, 4000, 16000, 64000), {}),
    "song_minutes": (song_minutes, (4, 16, 60, 180), {}),
    "chain_length": (chain_length, (8, 32, 64, 128, 256, 384), {}),
    **{f"buffer_{b}": (mixed_buffer, (4, 8, 16, 32, 48, 64, 96), {"buffer": b}) for b in (32, 64, 128, 256, 512, 1024)},
    "groups": (groups, (8, 32, 64, 128), {}),
    "sends": (sends, (16, 64, 128, 256, 1024), {}),
    "sidechains": (sidechains, (8, 32, 64, 128), {}),
    "lfos": (lfos, (16, 64, 128, 256, 512, 1024), {}),
    "automation_curves": (automation_curves, (16, 64, 128, 256, 512, 1024), {}),
    "automation_points": (automation_points, (100, 1000, 10000, 50000, 200000), {}),
    "tree_deep": (tree_nodes, (20, 100, 300, 1000), {}),
    "tree_wide": (tree_wide, (20, 100, 300, 1000), {}),
    "undo_steps": (undo_steps, (50, 200, 1000), {}),
    "open_projects": (open_projects, (2, 8, 24, 48), {}),
    "render": (render, (4, 16, 32, 48), {}),
    "record_tracks": (record_tracks, (4, 8, 13, 14, 32, 64, 128), {}),
    "api_clients": (api_clients, (1, 8, 32, 128), {}),
    "batch_size": (batch_size, (50, 200, 201), {}),
}


def main():
    for name in sys.argv[1:] or SERIES:
        fn, sizes, opts = SERIES[name]
        have = {r["n"]: r for r in done(name)}
        for n in sizes:
            if n not in have:
                LOCK.breathe("unidaw limits: " + name)
                t = time.time()
                try:
                    with Instance(**opts) as i:
                        i.seed()
                        row = fn(i, n)
                except Exception as e:
                    row = {"error": f"{type(e).__name__}: {e}"[:400]}
                have[n] = record(name, {"n": n, **row, "seconds": round(time.time() - t)})
            r = have[n]
            if r.get("error") or r.get("breaks") or max([v for k, v in r.items() if k.endswith("Ms") and v] or [0]) > STOP_MS:
                break


if __name__ == "__main__":
    main()
