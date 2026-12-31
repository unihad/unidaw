"""The Flow UI with growing songs: python3 ui.py [series ...]. Needs playwright
(tests/check_browser.sh); node is started once per size."""
import series as S
from clone import grow
from plugins import chord, material
from rig import *

SEC = S.SEC
PANELS = ["mixer", "tree", "routing", "notes", "audioed", "recipes", "decisions", "goal", "reference", "analysis", "harmony", "spectrum3d", "spectrum", "goniometer", "loudness", "agent"]


def look(i, **spec):
    env = dict(os.environ, NODE_PATH=os.environ.get("NODE_PATH", os.path.join(REPO, "tests/node_modules")))
    r = subprocess.run(["node", os.path.join(HERE, "ui.js"), f"http://127.0.0.1:{PORT}/ui", json.dumps(spec)], env=env,
                       capture_output=True, text=True, timeout=400, preexec_fn=die_with_parent)
    try:
        return json.loads(r.stdout.strip().splitlines()[-1])
    except (IndexError, ValueError):
        raise Failed("ui.js: " + (r.stderr or r.stdout)[-300:]) from None


def ui_songs(i, n):
    """n MIDI tracks with 4OSC, equaliser and compressor, 8 clips each."""
    i.cmd("createTrack", type="midi", instrument="4OSC", name="T")
    i.cmd("addPlugin", track="T", name="Equaliser", format="builtin")
    i.cmd("addPlugin", track="T", name="Compressor", format="builtin")
    i.cmd("addMidiClip", track="T", section=SEC, startBeat=0, lengthBeats=7, name="N", notes=[{"pitch": 48 + k, "beat": k / 2, "beats": 0.4} for k in range(14)])
    i.cmd("duplicateClip", track="T", name="N", count=7)
    grow(i, n)
    return look(i, tabs=["mixer", "routing"], notes={"clip": "N"})


def ui_clips(i, n):
    clips(i, n)
    return look(i, tabs=["mixer"])


def clips(i, n):
    for k in range(8):
        i.cmd("createTrack", type="midi", instrument="4OSC", name=f"T{k}")
    step = 480 / n
    S.spread(i, n, 8, lambda t, k: {"op": "addMidiClip", "track": f"T{t}", "section": SEC, "startBeat": round(k * step, 4), "lengthBeats": round(step * .95, 4),
                                  "name": f"c{t}-{k}", "notes": [{"pitch": 60, "beat": 0, "beats": round(step / 2, 4)}]})


def ui_audio_clips(i, n):
    for k in range(8):
        i.cmd("createTrack", type="audio", name=f"T{k}")
    step, f = 240 / n, material("a.wav")
    S.spread(i, n, 8, lambda t, k: {"op": "addClip", "track": f"T{t}", "file": f, "section": SEC, "start": round(k * step, 4), "sourceStart": 0,
                                  "sourceLength": round(step * .95, 4), "name": f"c{t}-{k}"})
    return look(i, tabs=["mixer"])


def ui_notes(i, n):
    i.cmd("createTrack", type="midi", instrument="4OSC", name="T")
    i.cmd("addMidiClip", track="T", section=SEC, startBeat=0, lengthBeats=60, name="N", notes=chord(1))
    i.cmd("setMidiNotes", 300, track="T", name="N", notes=[{"pitch": 36 + k % 48, "beat": round(k * 59 / n, 5), "beats": 0.05} for k in range(n)])
    return look(i, notes={"clip": "N"})


def ui_tree(i, n):
    S.audio_track(i)
    for k in range(n):
        i.cmd("treeBranch", 300, label=f"n{k}", node=1 + k // 3)
        i.cmd("trackMix", 300, track="T", volumeDb=-(k % 20) - 1)      # a node needs an action to branch from
    return look(i, tabs=["tree"])


def ui_panels(i, n):
    """A song of 16 tracks, n components opened one after the other."""
    S.mixed_make(i)
    grow(i, 16)
    return look(i, tabs=PANELS[:n])


SERIES = {"ui_songs": (ui_songs, (4, 16, 32, 48, 64, 80, 96, 128, 160)), "ui_clips": (ui_clips, (80, 320, 1280, 2560, 5120)), "ui_audio_clips": (ui_audio_clips, (80, 320, 1280, 2560)),
          "ui_notes": (ui_notes, (500, 2000, 8000, 32000)), "ui_tree": (ui_tree, (20, 100, 300, 1000)), "ui_panels": (ui_panels, (1, 6, 16))}


def main():
    for name in sys.argv[1:] or SERIES:
        fn, sizes = SERIES[name]
        have = {r["n"] for r in done(name)}
        for n in sizes:
            if n in have:
                continue
            LOCK.breathe("unidaw limits: " + name)
            t = time.time()
            try:
                with Instance() as i:
                    i.seed()
                    row = fn(i, n)
            except Exception as e:
                row = {"error": f"{type(e).__name__}: {e}"[:400]}
            record(name, {"n": n, **row, "seconds": round(time.time() - t)})


if __name__ == "__main__":
    main()
