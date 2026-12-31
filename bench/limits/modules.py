"""How the time of every action grows with the number of modules (audio tracks
with four compressors each): python3 modules.py [modules ...]"""
from clone import grow
from plugins import strand
from rig import *

COMP = {"name": "Compressor", "format": "builtin", "uid": "compressor", "class": "audioFx"}


def actions(i):
    """Milliseconds of the usual actions in the open song, in the order of a session."""
    out = {}

    def t(key, op, **p):
        try:
            out[key], r = i.timed(op, timeout=300, **p)
            out[key] = round(out[key])
            return r
        except Failed as e:
            out[key] = None
            say("  ", key, str(e)[:160])
            return {}
    t("state", "state", matrix=False)             # what the Flow UI asks for after every change
    out["stateMb"] = round(i.bytes / 1e6, 2)
    t("fullState", "state")                       # with every cell of the routing matrix
    out["fullStateMb"] = round(i.bytes / 1e6, 1)
    t("treeState", "treeState")
    t("position", "position")
    t("loop", "loop", section="Section 1", on=True)
    t("play", "play", on=True, **{"from": 0})
    time.sleep(1)
    t("levelsFirst", "levels")
    t("levels", "levels")
    t("faderPlaying", "trackMix", track="T", volumeDb=-3)
    t("parameterPlaying", "setParameter", plugin="p1", name="Threshold", real=-10)
    t("addPluginPlaying", "addPlugin", name="Low Pass", track="T")
    t("undoPlaying", "undo")
    t("stop", "play", on=False)
    t("addTrack", "createTrack", type="audio", name="New")
    t("undo", "undo")
    t("branch", "treeBranch")
    t("checkout", "treeCheckout", node=1)
    t("close", "treeClose")
    t("open", "treeOpen", dir=i.dir)
    return out


def main():
    sizes = [int(a) for a in sys.argv[1:]] or [16, 32, 64, 96, 128, 192, 256, 312]
    have = {r["modules"] for r in done("modules")}
    for n in sizes:
        if n in have:
            continue
        LOCK.breathe("unidaw limits: modules")
        with Instance() as i:
            i.seed()
            strand(i, COMP, 4, 0)
            grow(i, n // 4)
            record("modules", {"modules": n, "tracks": n // 4, **actions(i), "ramMb": i.ram_mb()})


if __name__ == "__main__":
    main()
