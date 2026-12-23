#!/usr/bin/env python3
"""Rebuild the material a UI replay needs when the original run folders are gone.

Usage:
  python3 tools/ui_replay/material.py --ops OPSDIR --out MATERIAL \
      [--config ~/.config/unidaw] [--unidaw BINARY] [--port 8190] [--no-separate]

Reads the op logs of extract.py and writes MATERIAL/:
  config/      template for --config (BASE_CONFIG of run.sh): plugin list,
               recipes, repo recipes, links to the references and cached stems
  runs/<run>/  stems the agent had in the run folder (separated once)
  samples/     stand-ins for sample files that are not mounted: synthetic
               sounds with the logged name, folder and length
  paths.json   [[prefix in the log, prefix here], ...] for replay.js
  README.txt   what is original, what is a stand-in

What is real and what is not:
- references and stems of whole songs come from the user's config (links);
  missing stems are separated for real (one unidaw instance, ML)
- without the 53-class model (mega53.onnx beside the binary) its stems are
  links to the nearest stem of the 6-stem model, named after the class
- recipes that have been replaced by newer versions are put together from the
  sub-ops applyRecipe logged; the module states come from the newest recipe of
  the same family (same plugins, slightly other values)
- the user's config is only read. MATERIAL can be deleted at any time.
"""
import argparse
import glob
import json
import math
import os
import random
import re
import shutil
import struct
import subprocess
import time
import urllib.request
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
AUDIO = (".wav", ".flac", ".ogg", ".mp3")
CONFIG_RE = re.compile(r"^/home/[^/]+/\.config/(?:unidaw|dawd)(?=/|$)")


def strings(v):
    """All strings in a JSON value."""
    if isinstance(v, str):
        yield v
    elif isinstance(v, dict):
        for x in v.values():
            yield from strings(x)
    elif isinstance(v, list):
        for x in v:
            yield from strings(x)


def link(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if not os.path.lexists(dst):
        os.symlink(src, dst)


# ── Stand-in samples ─────────────────────────────────────────────────

def synth(path, seconds):
    """A sound that fits the file name: a kick is a falling sine, the rest noise."""
    name = os.path.basename(path).lower()
    kick = "kick" in name
    rise = "revers" in name
    decay = 3.0 if "crash" in name or "cymbal" in name else 25.0 if "hat" in name or "hh" in name else 12.0
    rate, rnd, frames, phase = 44100, random.Random(name), bytearray(), 0.0
    n = max(1, round(seconds * rate))
    for i in range(n):
        t = i / rate
        env = math.exp(-decay * ((n - i) / rate if rise else t))
        if kick:
            phase += 2 * math.pi * (45 + 120 * math.exp(-t * 40)) / rate
            x = math.sin(phase)
        else:
            x = rnd.uniform(-1, 1)
        frames += struct.pack("<h", int(24000 * env * x))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(bytes(frames))


def sample_root(files):
    """Library folder of the logged samples: findSamples names it per hit."""
    return files[0]["library"].rstrip("/") if files else None


def stand_ins(ops, out):
    """Stand-ins for the sample library; returns (old root, new root) or None."""
    hits = {}
    for es in ops.values():
        for e in es:
            if e["op"] == "findSamples":
                for s in (e.get("result") or {}).get("samples") or []:
                    hits[s["file"]] = s
    root = sample_root(list(hits.values()))
    if not root or os.path.isdir(root):
        return None
    used = {s for es in ops.values() for e in es for s in strings(e["params"]) if s.startswith(root + "/")}
    # length of files that were used as a clip or a sample without being a hit
    for es in ops.values():
        for e in es:
            f = e["params"].get("file")
            if e["op"] == "addClip" and f in used and "length" in (e.get("result") or {}):
                hits.setdefault(f, {})["duration"] = e["result"]["length"]
    new = os.path.join(out, "samples", "library")
    for f in sorted(used | set(hits)):
        if f.lower().endswith(".wav"):
            synth(new + f[len(root):], min(10.0, hits.get(f, {}).get("duration") or 0.6))
    return root, new


# ── Recipes ──────────────────────────────────────────────────────────

def family(rid):
    return re.sub(r"-v\d+(-.*)?$", "", rid)


def sub_ops(es, i):
    """The ops applyRecipe logged before itself (without the branch)."""
    n, out = es[i]["result"].get("steps", 0), []
    j = i - 1
    while j >= 0 and len(out) < n:
        if es[j]["op"] not in ("ping", "state", "treeState", "jobStatus"):
            out.append(es[j])
        j -= 1
    return out[::-1]


def rebuild_recipes(ops, cfg, src, samples):
    """recipe.json of the recipes in the logs that the catalogue no longer has."""
    have = {os.path.basename(d): d for d in glob.glob(os.path.join(src, "recipes", "*", "*"))}
    info = {}      # id -> title, kind, goal ... from findRecipes/recipeInfo
    for es in ops.values():
        for e in es:
            r = e.get("result") or {}
            for x in r.get("recipes") or []:
                info.setdefault(x["id"], {}).update(x)
            if isinstance(r.get("recipe"), dict):
                info.setdefault(r["recipe"]["id"], {}).update(r["recipe"])
    made = []
    for es in ops.values():
        for i, e in enumerate(es):
            rid = e["params"].get("id")
            if e["op"] not in ("applyRecipe", "recipeInfo", "rateRecipe") or not (e.get("result") or {}).get("ok"):
                continue
            if rid in have or (rid in made and e["op"] != "applyRecipe"):
                continue
            x = info.get(rid, {})
            kind = x.get("kind") or "chain"
            dst = os.path.join(cfg, "recipes", kind, rid)
            rec = {k: x[k] for k in ("title", "goal", "tags", "notes", "tracks", "modules", "edges", "steps", "plugins") if x.get(k)}
            rec = {"version": 1, "id": rid, "title": rid, "goal": "", "kind": kind, "tags": [], "status": "draft",
                   "tracks": [], "modules": [], "edges": [], "steps": [], "plugins": [],
                   "rating": {"stars": 0, "comment": ""}, "stats": {"applied": 0, "used": 0, "ok": 0}, "feedback": [], **rec}
            if e["op"] == "applyRecipe":
                back = {v: k for k, v in e["result"].get("bound", {}).items()}
                rec["steps"], rec["modules"] = [], []
                if "track" in e["params"]:
                    rec["tracks"] = [{"ref": "$track", "type": "midi"}]
                for s in sub_ops(es, i):
                    p = {k: v for k, v in s["params"].items() if k != "op"}
                    if "track" in p:
                        p["track"] = "$track"
                    for k in ("plugin", "before", "after"):
                        if k in p:
                            p[k] = back.get(p[k], p[k])
                    if "plugins" in p:
                        p["plugins"] = [back.get(q, q) for q in p["plugins"]]
                    step = {"op": s["op"], "params": p}
                    if s["op"] == "addPlugin":
                        step["bind"] = back[s["result"]["id"]]
                        rec["modules"].append({"ref": step["bind"], "plugin": p["name"], "class": p.get("class"),
                                               "format": p.get("format", "builtin"), "uid": p.get("uid"), "wet": 1.0,
                                               "state": "state/" + step["bind"][1:] + ".dawdpreset"})
                    if s["op"] == "loadPreset" and "/state/" in p.get("path", ""):
                        p["path"] = "$recipe/state/" + os.path.basename(p["path"])
                    rec["steps"].append(step)
                rec["steps"] += [{"text": t} for t in e["result"].get("manual") or []]
                rec["plugins"] = sorted({m["plugin"] for m in rec["modules"]})
                label = next((s["params"].get("label") for s in es[max(0, i - 25):i][::-1]
                              if s["op"] == "treeBranch" and re.match(r"(Rezept|Recipe): ", s["params"].get("label", ""))), None)
                if e["result"].get("branched") and label:
                    rec["title"] = label.split(": ", 1)[1]
                states(rec, dst, [have[h] for h in sorted(have, key=version, reverse=True) if family(h) == family(rid)],
                       list(have.values()))
            os.makedirs(dst, exist_ok=True)
            with open(os.path.join(dst, "recipe.json"), "w") as f:
                json.dump(rec, f, indent=1, ensure_ascii=False)
            made.append(rid)
    # Sampler states name files of old runs: stand-ins for what is gone
    for f in glob.glob(os.path.join(cfg, "recipes", "*", "*", "state", "*")):
        with open(f, errors="surrogateescape") as h:
            text = h.read()

        def there(m):
            if os.path.exists(m[1]):
                return m[0]
            new = os.path.join(samples, os.path.basename(m[1]))
            if not os.path.exists(new):
                synth(new, 0.6)
            return '<SOUND source="' + new + '"'
        new = re.sub(r'<SOUND source="([^"]+)"', there, text)
        if new != text:
            with open(f, "w", errors="surrogateescape") as h:
                h.write(new)
    return sorted(set(made))


def version(rid):
    m = re.search(r"-v(\d+)", rid)
    return int(m[1]) if m else 0


def states(rec, dst, relatives, others):
    """Module states from the newest relative: same plugin, same position among its kind."""
    os.makedirs(os.path.join(dst, "state"), exist_ok=True)
    seen = {}
    for m in rec["modules"]:
        k = seen[m["plugin"]] = seen.get(m["plugin"], -1) + 1
        src = None
        for d in relatives + others:
            with open(os.path.join(d, "recipe.json")) as f:
                same = [x for x in json.load(f).get("modules", []) if x["plugin"] == m["plugin"] and x.get("state")]
            if same:
                src = os.path.join(d, same[min(k, len(same) - 1)]["state"])
                break
        if src is None:   # no state anywhere: the module keeps its defaults
            rec["steps"] = [s for s in rec["steps"] if s.get("op") != "loadPreset" or s["params"]["plugin"] != m["ref"]]
            m.pop("state")
            continue
        shutil.copy(src, os.path.join(dst, m["state"]))


# ── Stems ────────────────────────────────────────────────────────────

class Unidaw:
    def __init__(self, binary, port, cfg, log):
        self.port, self.token = port, os.urandom(16).hex()
        self.log = open(log, "w")
        self.proc = subprocess.Popen([binary, "--port", str(port), "--config", cfg, "--interface-sim", "--no-audio"],
                                     stdout=self.log, stderr=self.log, env={**os.environ, "UNIDAW_TOKEN": self.token})
        for _ in range(60):
            try:
                self.api("ping")
                return
            except OSError:
                time.sleep(1)
        raise SystemExit("unidaw does not answer, see " + log)

    def api(self, op, **params):
        rq = urllib.request.Request(f"http://127.0.0.1:{self.port}/command", json.dumps({"op": op, **params}).encode(),
                                    {"Content-Type": "application/json", "Authorization": "Bearer " + self.token})
        with urllib.request.urlopen(rq, timeout=600) as r:
            return json.load(r)

    def separate(self, **params):
        t0 = time.time()
        r = self.api("separateStems", **params)
        while r.get("ok") and r.get("status", "running") == "running":
            r = self.api("jobStatus", job=r["job"], wait=10)
        if not r.get("ok") or r.get("status") != "done":
            raise SystemExit("separateStems failed: " + json.dumps(r)[:400])
        print("  separated", params.get("dir"), f"({time.time() - t0:.0f} s)", flush=True)
        return r

    def close(self):
        try:
            self.api("quit")
            self.proc.wait(20)
        except Exception:
            self.proc.terminate()
        self.log.close()


def duration(f):
    return float(subprocess.check_output(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", f]))


# Without the 53-class model: the stem of the 6-stem model that holds the class
STEM6 = {"guitar": "guitar", "electric-guitar": "guitar", "keys": "piano", "bass": "bass", "double-bass": "bass",
         "drums": "drums", "kick": "drums", "snare": "drums", "hh": "drums", "toms": "drums"}


def class_stems(app, ops_run, folder, ref, dst, classes):
    """Stems of the 53-class model the agent had for the whole song: separate only
    the ranges the ops read (at most 60 s per call) and put them at their place.
    classes = 53, or 6 as a stand-in (STEM6, everything else from "other")."""
    ranges = []
    names = {os.path.basename(s)[:-len(".wav")] for e in ops_run for s in strings(e["params"])
             if s.startswith(folder + "/") and re.fullmatch(r"[a-z-]+\.wav", s[len(folder) + 1:])}
    for e in ops_run:
        p = e["params"]
        for q in (p, p.get("reference") or {}, *(p.get("pairs") or [])):
            if isinstance(q, dict) and str(q.get("file", "")).startswith(folder + "/") and "start" in q and "end" in q:
                ranges.append((q["start"], q["end"]))
    total, merged = duration(ref), []
    for a, b in sorted(set(ranges)):
        a, b = max(0.0, a - 1), min(total, b + 1)
        if merged and a <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], b)
        else:
            merged.append([a, b])
    parts = []
    for a, b in merged:
        while b > a:
            c = min(b, a + 59)
            d = dst + f".part-{a:.2f}"
            if not glob.glob(d + "/*.wav"):
                app.separate(file=ref, start=round(a, 3), end=round(c, 3), stems=classes, dir=d)
            parts.append((a, d))
            a = c
    os.makedirs(dst, exist_ok=True)
    for name in sorted({os.path.basename(f) for _, d in parts for f in glob.glob(d + "/*.wav")}):
        mine = [(a, os.path.join(d, name)) for a, d in parts if os.path.exists(os.path.join(d, name))]
        cmd = ["ffmpeg", "-v", "error", "-y"]
        for _, f in mine:
            cmd += ["-i", f]
        flt = "".join(f"[{i}]adelay={round(a * 1000)}:all=1[a{i}];" for i, (a, _) in enumerate(mine))
        flt += "".join(f"[a{i}]" for i in range(len(mine))) + f"amix=inputs={len(mine)}:duration=longest:normalize=0,apad=whole_dur={total}"
        subprocess.check_call(cmd + ["-filter_complex", flt, "-c:a", "pcm_s16le", os.path.join(dst, name)])
    for _, d in parts:
        shutil.rmtree(d)
    if classes != 53:
        for n in sorted(names):
            if n != STEM6.get(n, "other"):
                link(os.path.join(dst, STEM6.get(n, "other") + ".wav"), os.path.join(dst, n + ".wav"))


def run_stems(ops, out, src, cfg, args):
    """Stems in the run folders; returns path pairs for folders no op writes."""
    todo, pairs = [], []
    classes = 53 if os.path.exists(os.path.join(os.path.dirname(args.unidaw), "models", "mega53.onnx")) else 6
    for run, es in ops.items():
        written = set()
        for e in es:
            p = e["params"]
            if e["op"] != "separateStems" or not p.get("dir") or not CONFIG_RE.match(p.get("file", "")):
                continue
            written.add(p["dir"])
            if not any(s.startswith(p["dir"] + "/") for x in es for s in strings(x["params"])):
                continue   # nobody reads them
            dst = os.path.join(out, "runs", run, os.path.basename(p["dir"]))
            ref = CONFIG_RE.sub(src, p["file"])
            whole = os.path.join(src, "stems", os.path.splitext(os.path.basename(ref))[0])
            if "start" not in p and "stems" not in p and len(glob.glob(whole + "/*.wav")) >= 4:
                for f in glob.glob(whole + "/*.wav"):
                    link(f, os.path.join(dst, os.path.basename(f)))
            elif not glob.glob(dst + "/*.wav"):
                todo.append(lambda app, ref=ref, dst=dst, p=p: app.separate(
                    file=ref, dir=dst, **{k: p[k] for k in ("start", "end", "stems") if k in p}))
        # stems<N> folders from before the log starts: the N-class model on the run's reference
        refs = [s for e in es for s in strings(e["params"]) if CONFIG_RE.match(s) and "/references/" in s]
        for folder in sorted({os.path.dirname(s) for e in es for s in strings(e["params"]) if re.search(r"/stems53/[^/]+\.wav$", s)}):
            if folder in written or not refs:
                continue
            dst = os.path.join(out, "runs", run, os.path.basename(folder))
            pairs.append([folder, dst])
            if not glob.glob(dst + "/*.wav"):
                ref = CONFIG_RE.sub(src, max(set(refs), key=refs.count))
                todo.append(lambda app, es=es, folder=folder, ref=ref, dst=dst: class_stems(app, es, folder, ref, dst, classes))
    if todo and args.no_separate:
        print(len(todo), "stem folders missing (--no-separate)")
    elif todo:
        app = Unidaw(args.unidaw, args.port, cfg, os.path.join(out, "unidaw.log"))
        try:
            for f in todo:
                f(app)
        finally:
            app.close()
    return pairs, classes


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    home = os.path.expanduser("~/.config/")
    ap.add_argument("--ops", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--config", default=home + ("unidaw" if os.path.isdir(home + "unidaw") else "dawd"))
    ap.add_argument("--unidaw", default=os.path.join(REPO, "dawd/build/unidaw_artefacts/Release/unidaw"))
    ap.add_argument("--port", type=int, default=8190)
    ap.add_argument("--no-separate", action="store_true")
    args = ap.parse_args()
    out, src = os.path.abspath(args.out), os.path.abspath(os.path.expanduser(args.config))
    ops = {}
    for f in sorted(glob.glob(os.path.join(args.ops, "*.ops.jsonl"))):
        with open(f) as h:
            ops[os.path.basename(f)[:-len(".ops.jsonl")]] = [json.loads(line) for line in h]

    cfg = os.path.join(out, "config")
    shutil.rmtree(cfg, ignore_errors=True)
    os.makedirs(os.path.join(cfg, "stems"))
    shutil.copy(os.path.join(src, "Settings.xml"), cfg)
    shutil.copytree(os.path.join(src, "recipes"), os.path.join(cfg, "recipes"))
    shutil.copytree(os.path.join(REPO, "recipes"), os.path.join(cfg, "recipes-repo"))
    for f in glob.glob(os.path.join(src, "references", "*")):
        link(f, os.path.join(cfg, "references", os.path.basename(f)))
    for d in glob.glob(os.path.join(src, "stems", "*")):
        link(d, os.path.join(cfg, "stems", os.path.basename(d)))

    pairs = []
    lib = stand_ins(ops, out)
    if lib:
        pairs.append(list(lib))
        with open(os.path.join(cfg, "libraries.json"), "w") as f:
            json.dump({"libraries": [lib[1]]}, f)
    elif os.path.exists(os.path.join(src, "libraries.json")):
        shutil.copy(os.path.join(src, "libraries.json"), cfg)
        shutil.copytree(os.path.join(src, "index"), os.path.join(cfg, "index"))
    made = rebuild_recipes(ops, cfg, src, os.path.join(out, "samples", "recipes"))
    found, classes = run_stems(ops, out, src, cfg, args)
    pairs += found
    with open(os.path.join(out, "paths.json"), "w") as f:
        json.dump(pairs, f, indent=1)
    with open(os.path.join(out, "README.txt"), "w") as f:
        f.write("Material for tools/ui_replay (built by material.py)\n\n"
                "original: references, stems of the references (cache or separated again)\n"
                "stand-in: " + ("sample library " + lib[0] if lib else "no samples") + "\n"
                + ("" if classes == 53 else "stand-in: stems53/ from the 6-stem model (no mega53.onnx beside the binary)\n") +
                "rebuilt recipes (steps from the log, states of the newest relative):\n  " + "\n  ".join(made) + "\n")
    print("recipes rebuilt:", len(made), "- material in", out)


if __name__ == "__main__":
    main()
