"""Every plugin on its own: how many instances play without a dropout.

    python3 plugins.py [name part ...]      goes on after a stop

Effects: audio tracks with four instances in a row each. Instruments: MIDI
tracks with one instance each and a held chord of 4 voices, then 16 voices at
the same number of instances for the cost of a voice. Upper bound: CAP modules
(a larger song hardly opens any more, see the series "modules")."""
import wave

import numpy as np

from clone import grow
from rig import *

CAP = 128
CHAIN = 4


def material(name, seconds=30, seed=1):
    """Stereo music-like test signal: chords, a pulse and noise bursts."""
    path = os.path.join(OUT, "material", name)
    if not os.path.exists(path):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        rng, sr = np.random.default_rng(seed), 48000
        t = np.arange(int(seconds * sr)) / sr
        x = sum(np.sign(np.sin(2 * np.pi * f * (1 + seed / 50) * t)) * 0.05 for f in (110, 165, 220, 277))
        env = np.exp(-(t % 0.5) * 12)
        l, r = (x * (0.5 + 0.5 * env) + rng.normal(0, 0.12, len(t)) * env for _ in range(2))
        with wave.open(path, "wb") as w:
            w.setnchannels(2), w.setsampwidth(2), w.setframerate(sr)
            w.writeframes((np.stack([l, r], 1).clip(-1, 1) * 30000).astype("<i2").tobytes())
    return path


def chord(n):
    return [{"pitch": 36 + int(k * 60 / max(n, 1)), "beat": 0, "beats": 59, "velocity": 90} for k in range(n)]


def catalog():
    """listPlugins, once per data folder. Starts an instance if there is no list yet."""
    path = os.path.join(OUT, "plugins.json")
    if not os.path.exists(path):
        with Instance() as i:
            while (r := i.cmd("listPlugins", 900)).get("scanPending"):
                time.sleep(5)
        with open(path, "w") as f:
            json.dump(r, f)
    with open(path) as f:
        return json.load(f)["plugins"]


def strand(i, p, chain, voices):
    ref = {"name": p["name"], "format": p["format"], "uid": p["uid"]}
    if p["class"] == "instrument":
        made = i.cmd("createTrack", type="midi", instrument=p["name"], format=p["format"], uid=p.get("real", p["uid"]), name="T")
        if p.get("swap"):
            i.cmd("setCable", plugin=made["id"], swap=p["swap"][0], **{"with": p["swap"][1]})
    elif p["class"] == "midiFx":
        i.cmd("createTrack", type="midi", instrument="4OSC", name="T")
        for _ in range(chain):
            i.cmd("addPlugin", track="T", at="start", **ref)
    else:
        i.cmd("createTrack", type="audio", name="T")
        for _ in range(chain):
            i.cmd("addPlugin", track="T", **ref)
    if p["class"] == "audioFx":
        i.cmd("addClip", track="T", file=material("a.wav"), section="Section 1", start=0)
    else:
        i.cmd("addMidiClip", track="T", section="Section 1", startBeat=0, lengthBeats=60, notes=chord(voices))


def build(p, chain, voices, buffer=512):
    i = Instance(buffer=buffer)
    try:
        i.seed()
        t = time.perf_counter()
        strand(i, p, chain, voices)
        return i, (time.perf_counter() - t) * 1000
    except BaseException:
        i.kill()
        raise


def muted(ok, n, m):
    """Above 98 % load the engine falls silent instead of dropping out: the next
    size then looks cheap. True when n should be too much by the load of the
    size before, but takes far less CPU for each."""
    k = max((x for x in ok if x < n), default=None)
    return k is not None and ok[k]["dspP99"] * n / k > 85 and m["cpuCores"] / n < 0.75 * ok[k]["cpuCores"] / k


def capacity(p, chain, voices, start, cap, buffer=512):
    i, load_ms = build(p, chain, voices, buffer)
    with i:
        state = {"o": None, "openMs": {}}

        def probe(n):
            ms, state["o"] = grow(i, n, state["o"])
            state["openMs"][n] = round(ms)
            first = not state["openMs"].get("sound")
            m = i.play(2.5, 1.5, meters=first)
            state["openMs"]["sound"] = True
            if first:
                state["mainDb"] = m["mainDb"]
            if broken(m):
                m = i.play(2.5, 1.0, meters=False)
            if muted(state.setdefault("ok", {}), n, m):
                m = {**m, "late": m["late"] + 1, "muted": True}
            if not broken(m):
                state["ok"][n] = m
            say("  ", p["name"], p.get("swap", ""), buffer, n * chain, "open", round(ms), "dsp", m["dspP99"], "max", m["dspMax"], "xruns", m["xruns"], m["late"])
            return m

        lo, hi, rows = edge(probe, start, cap)
        state["openMs"].pop("sound")
        return lo, hi, rows, state["openMs"], load_ms, state["mainDb"]


def measure(p):
    fx = p["class"] != "instrument"
    chain = CHAIN if fx else 1
    lo, hi, rows, opens, load_ms, db = capacity(p, chain, 4, 16, CAP // chain)
    if lo == 0 and chain > 1:                       # four in a row are too much for one core
        chain = 1
        lo, hi, rows, opens, load_ms, db = capacity(p, 1, 4, 4, 64)
    ns = sorted(rows)
    good = rows[lo] if lo else rows[ns[0]]
    n = (lo or ns[0]) * chain
    row = {"instances": lo * chain, "breaks": hi * chain if hi else None, "chain": chain, "loadMs": round(load_ms),
           "at": n, "dspMean": good["dspMean"], "dspP99": good["dspP99"], "cpuCores": good["cpuCores"], "ramMb": good["ramMb"],
           "mainDb": db, "steps": {k * chain: {a: rows[k][a] for a in ("xruns", "late", "dspP99", "dspMax", "cpuCores", "ramMb")} for k in ns},
           "openMs": {k * chain: v for k, v in opens.items()}}
    if len(ns) > 1:
        a, b = ns[0], ns[-1]
        row["ramPerInstanceMb"] = round((rows[b]["ramMb"] - rows[a]["ramMb"]) / (b - a) / chain, 2)
        row["cpuPerInstance"] = round((rows[b]["cpuCores"] - rows[a]["cpuCores"]) / (b - a) / chain * 100, 3)
    if not fx and lo:
        k = max(1, lo // 4)
        i, _ = build(p, 1, 16)
        with i:
            grow(i, k)
            many = i.play(2.5, 1.5, meters=False)
        i, _ = build(p, 1, 4)
        with i:
            grow(i, k)
            few = i.play(2.5, 1.5, meters=False)
        row["cpuPerVoice"] = round((many["cpuCores"] - few["cpuCores"]) / k / 12 * 100, 3)
        row["voices16"] = {"instances": k, "dspP99": many["dspP99"], "cpuCores": many["cpuCores"], "xruns": many["xruns"], "late": many["late"]}
    if p["format"] == "builtin":                    # ours: also with the buffer for playing live
        lo, hi, rows, *_ = capacity(p, chain, 4, 8, CAP // chain, 64)
        row["buffer64"] = {"instances": lo * chain, "breaks": hi * chain if hi else None, "steps": {k * chain: {a: v[a] for a in ("dspP99", "dspMax", "cpuCores", "xruns", "late")} for k, v in rows.items()}}
    return row


# Modules of Pergola that its first patch leaves out: (in the patch, instead of it)
SWAPS = [("Trivet", x) for x in ("Twine", "Tally", "Yoke", "Facet")] + [("Trestle", x) for x in ("Terrace", "Junction", "Thistle", "Fulcrum")] + [("Weir", "Skim")]


def main():
    want = [a.lower() for a in sys.argv[1:] if a != "all"]
    plugins = catalog()
    plugins += [{**p, "uid": f"{p['uid']}:{new}", "real": p["uid"], "swap": (old, new)} for p in plugins if p["name"] == "Pergola" for old, new in SWAPS]
    order = {"builtin": 0, "VST3": 1, "LV2": 2}
    plugins.sort(key=lambda p: (order[p["format"]], p["class"], p["name"]))
    if len(sys.argv) == 1:                          # without arguments: our own, not those of the engine
        plugins = [p for p in plugins if p["format"] == "builtin" and p["uid"].startswith("dawd")]
    seen = {(r["format"], r["uid"]) for r in done("plugins")}
    for p in plugins:
        if (p["format"], p["uid"]) in seen or (want and not any(w in p["name"].lower() for w in want)):
            continue
        LOCK.breathe("unidaw limits: plugins")
        t = time.time()
        try:
            row = measure(p)
        except Exception as e:   # the next plugin still counts
            row = {"error": f"{type(e).__name__}: {e}"[:400]}
        record("plugins", {**{k: p.get(k) for k in ("name", "format", "uid", "class", "vendor")}, **({"module": p["swap"][1]} if p.get("swap") else {}), **row, "seconds": round(time.time() - t)})


if __name__ == "__main__":
    main()
