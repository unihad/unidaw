"""Hard limits (what is refused, and how) and realistic songs with everything
at once: python3 mix.py [hard] [songs] [own]"""
import series as S
from clone import grow
from modules import COMP
from plugins import catalog, chord, material, strand
from rig import *

SEC = S.SEC


def until_refused(i, make, cap):
    for k in range(cap):
        try:
            make(k)
        except Failed as e:
            return {"worked": k, "refused": str(e)[:300]}
    return {"worked": cap, "refused": None}


def hard_modules(i):
    strand(i, COMP, 4, 0)
    grow(i, 60)
    r = until_refused(i, lambda k: i.cmd("addPlugin", 300, name="Low Pass", format="builtin", track="T"), 60)
    r["modules"], r["tracks"] = 240 + r["worked"], 60
    return r


def hard_sends(i):
    """Sends out of one track, each into its own reverb."""
    S.audio_track(i)

    def make(k):
        i.cmd("addPlugin", name="Reverb", format="builtin", label=f"R{k}")
        i.cmd("connect", **{"from": f"R{k}", "to": "main"})
        i.cmd("connect", **{"from": "T", "to": f"R{k}", "level": 0.2, "send": True})
    r = until_refused(i, make, 400)
    edges = [e for e in i.cmd("routing")["edges"] if e["from"] == "t0" and e.get("send")]
    return {**r, "edges": len(edges)}


def hard_clips(i):
    """Clips on one track."""
    i.cmd("createTrack", type="midi", instrument="4OSC", name="T")
    cmds = [{"op": "addMidiClip", "track": "T", "section": SEC, "startBeat": round(k * 0.03, 3), "lengthBeats": 0.025, "name": f"c{k}",
             "notes": [{"pitch": 60, "beat": 0, "beats": 0.02}]} for k in range(1700)]
    ok = 0
    for a in range(0, len(cmds), 100):
        for r in i.raw("batch", 300, commands=cmds[a:a + 100])["results"]:
            if not r.get("ok", True):
                return {"worked": ok, "refused": str(r.get("error"))[:300], "clips": i.cmd("state")["clips"]}
            ok += 1
    return {"worked": ok, "refused": None, "clips": i.cmd("state")["clips"]}


HARD = {"modules": hard_modules, "sends": hard_sends, "clips": hard_clips}


def song(i, n):
    """n strands of a pop production: drums, bass, pad, lead, audio with warp, each
    with its chain, sends into a shared reverb, a group, LFO and automation."""
    i.cmd("createTrack", type="midi", instrument="Drum Kit", name="Drums")
    i.cmd("createTrack", type="midi", instrument="Pergola", name="Bass")
    i.cmd("createTrack", type="midi", instrument="4OSC", name="Pad")
    S.audio_track(i, "Vocal")
    S.audio_track(i, "Loop")
    i.cmd("addMidiClip", track="Drums", section=SEC, startBeat=0, lengthBeats=60, name="D", notes=[{"pitch": (36, 42, 38, 42)[k % 4], "beat": k / 2, "beats": .25} for k in range(118)])
    i.cmd("addMidiClip", track="Bass", section=SEC, startBeat=0, lengthBeats=60, name="B", notes=[{"pitch": 36 + k % 5, "beat": k, "beats": .9} for k in range(59)])
    i.cmd("addMidiClip", track="Pad", section=SEC, startBeat=0, lengthBeats=60, name="P", notes=chord(6))
    i.cmd("warpClip", track="Loop", name="Clip", markers=[{"source": 0, "beat": 0}, {"source": 14, "beat": 29}], sourceBpm=120)
    for t, fx in (("Drums", ["Girder"]), ("Bass", ["Compressor", "Equaliser"]), ("Pad", ["Equaliser", "Chorus"]), ("Vocal", ["Equaliser", "Compressor", "Delay"]), ("Loop", ["Low Pass"])):
        for f in fx:
            i.cmd("addPlugin", track=t, name=f, format="builtin")


def realistic(i, n):
    song(i, n)
    if n > 1:
        grow(i, n)
    names = [t["name"] for t in i.cmd("state", 300)["trackList"] if "." not in t["name"]]
    i.cmd("addPlugin", 300, name="Rotunda", format="builtin", label="Room")
    i.cmd("connect", 300, **{"from": "Room", "to": "main"})
    for t in names[3::5]:                           # the vocals
        i.cmd("connect", 300, **{"from": t, "to": "Room", "level": 0.2, "send": True})
    i.cmd("setModifier", 300, param="t0.volume", type="lfo", rate=2, depth=0.1)
    i.cmd("addPlugin", 300, name="Limiter", format="builtin", at="master")
    ms, _ = i.timed("render", timeout=900, file=os.path.join(WORK, "r.wav"))
    return {"tracks": 5 * n, "modules": 12 * n + 2, "renderMs": round(ms), **S.reading(i, 5, meters=False), **S.lag(i, names[0]), **S.reopen(i)}


def every_own(i, n):
    """n copies of a song with each of our own plugins once: effects four in a row
    on audio tracks, instruments with a chord of 4 on their own track."""
    own = [p for p in catalog() if p["format"] == "builtin" and p["uid"].startswith("dawd")]
    fx = [p for p in own if p["class"] == "audioFx"]
    for k, p in enumerate(p for p in own if p["class"] == "instrument"):
        i.cmd("createTrack", type="midi", instrument=p["name"], format="builtin", uid=p["uid"], name=f"I{k}")
        i.cmd("addMidiClip", track=f"I{k}", section=SEC, startBeat=0, lengthBeats=60, name="N", notes=chord(4))
    for k in range(0, len(fx), 4):
        S.audio_track(i, f"A{k}")
        for p in fx[k:k + 4]:
            i.cmd("addPlugin", track=f"A{k}", name=p["name"], format="builtin", uid=p["uid"])
    if n > 1:
        grow(i, n)
    return {"plugins": len(own), "modules": len(own) * n, **S.reading(i, 5, meters=False)}


def main():
    want = sys.argv[1:] or ["hard", "songs", "own"]
    if "own" in want:
        catalog()                                   # before the instance of a row runs
        for buffer in (512, 64):
            have = {r["n"] for r in done("own") if r["buffer"] == buffer}
            for n in (1, 2, 3, 4, 5, 6):
                if n in have:
                    continue
                LOCK.breathe("unidaw limits: every own plugin")
                try:
                    with Instance(buffer=buffer) as i:
                        i.seed()
                        row = every_own(i, n)
                except Exception as e:
                    row = {"error": f"{type(e).__name__}: {e}"[:400]}
                record("own", {"n": n, "buffer": buffer, **row})
                if row.get("breaks") or row.get("error"):
                    break
    if "hard" in want:
        have = {r["what"] for r in done("hard")}
        for what, fn in HARD.items():
            if what in have:
                continue
            LOCK.breathe("unidaw limits: hard limits")
            try:
                with Instance() as i:
                    i.seed()
                    row = fn(i)
            except Exception as e:
                row = {"error": f"{type(e).__name__}: {e}"[:400]}
            record("hard", {"what": what, **row})
    if "songs" in want:
        for buffer in (512, 64):
            have = {r["n"] for r in done("songs") if r["buffer"] == buffer}
            for n in (1, 3, 6, 9, 12, 16):
                if n in have:
                    continue
                LOCK.breathe("unidaw limits: songs")
                try:
                    with Instance(buffer=buffer) as i:
                        i.seed()
                        row = realistic(i, n)
                except Exception as e:
                    row = {"error": f"{type(e).__name__}: {e}"[:400]}
                record("songs", {"n": n, "buffer": buffer, **row})
                if row.get("breaks") or row.get("error"):
                    break


if __name__ == "__main__":
    main()
