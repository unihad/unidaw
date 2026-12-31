#!/usr/bin/env python3
"""Explore the sounds of an instrument: combine the parameters of the presets
in a targeted way, measure, and catalog new sounds (quality-diversity,
MAP-Elites-like).

    tools/explore_sounds.py "MDA JX10" --format LV2 [--budget 3000] [--workers 4] [--seeds 40]

Procedure:
- Starting points are presets from the preset catalog (<format>-<uid>-presets.json,
  tools/profile_presets.py), spread over the classes.
- A step changes 2–5 parameters of a catalog entry coarsely (±35 % of the
  control range or a random value). Which parameters is in the profile
  (tools/profile_plugin.py): strong ones more often, pure volume and
  pitch controls never, dependencies (needs) are set along.
- The run learns as it goes: parameters whose change rarely makes the sound
  a new one (CLAP similarity to the parent sound stays above --similar —
  controls of an unused scene or LFO, empty effect slot) are drawn less
  often after five tries. The count is stored in the catalog
  (explore.learned, overview explore.effective), a new run keeps learning
  there. The same phrase rendered twice is only 0.96–0.99 similar to
  itself (Surge, Helm) — a smaller threshold measures noise.
- Instruments with exchangeable modules (oscillator, filter model): with a
  module map in the profile (tools/profile_modules.py) a step only draws
  controls that act under the models of the sound, and learning counts per
  model. About every tenth candidate (--swap) exchanges one module instead:
  another model, with the values its controls have in a preset that uses it.
  Starting points go in turn across the combinations of models, and every
  sound names its models (modules: "Triple VCO + Ladder").
- Every candidate plays the same phrase as the preset catalog and is
  measured (loudness, brightness, attack, sustain, tail, width) and
  embedded (CLAP, analyze {embed}).
- The features divide the sound space into cells (bright/dark × attack ×
  sustain × tail × width). A cell holds up to --per-cell sounds that
  differ audibly (CLAP similarity below --similar). New is a
  sound that fills an empty cell or fits into a cell that is not full; in
  a full cell it displaces the most similar neighbor (does not count as
  new). Calibration: factory presets of MDA JX10 are 0.90 similar to their
  nearest neighbor in the median.
- Stop when fewer than --stop-rate of the last --window candidates were
  new (the sound space is exhausted) or the budget is used up.

Result: dawd/plugin-profiles/<format>-<uid>-sounds.json — findPresets
finds the sounds (kind "sound", also with text/like), loadPreset {plugin,
sound: id} loads them. A new run continues the archive: ids stay, but a
sound displaced from a full cell is gone with its id — loadPreset {plugin,
sound: {base, params}} (as its result named them) still loads it.

Several dawd instances (--workers) run in parallel without an audio device (under
bwrap like the profiler, each with its own port and config folder).
"""
import argparse
import base64
import datetime
import json
import math
import os
import random
import re
import signal
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import profile_plugin as pp  # noqa: E402
import profile_presets as ppr  # noqa: E402

WEIGHT = {"strong": 1.0, "medium": 0.7, "weak": 0.5, "none": 0.25}
# Pitch only shifts the phrase, volume only the level — neither is a new sound
NOT_TIMBRE = re.compile(r"\b(tune|tuning|octave|transpose|pitch|fine|coarse|semi\w*|master|volume|output|out gain|level)\b"
                        # calculation accuracy and display: no sound either
                        r"|^(accuracy|offlineacc|multicore|led colour)$", re.I)

# Cells of the sound space: bounds per feature (units as in the preset catalog)
BINS = {
    "brightness": [-4.0, -3.0, -2.0, -1.0, 0.0],   # octaves around 1 kHz
    "attack": [10, 40, 120],                      # ms
    "sustain": [-18, -6],                         # dB
    "tail": [0.15, 0.5, 2.0],                     # s
    "width": [-38, -12, -6],                      # dB
}


def cell_of(f):
    if f.get("silent"):
        return None
    key = []
    for k, edges in BINS.items():
        v = f.get(k)
        if v is None:
            return None
        key.append(sum(1 for e in edges if v > e))
    return tuple(key)


def decode(vec):
    raw = base64.b64decode(vec)
    v = [b - 256 if b > 127 else b for b in raw]
    n = math.sqrt(sum(x * x for x in v)) or 1.0
    return [x / n for x in v]


def cos(a, b):
    return sum(x * y for x, y in zip(a, b))


class Archive:
    """Cells with up to per_cell different sounds each."""

    def __init__(self, per_cell, similar):
        self.per_cell, self.similar = per_cell, similar
        self.cells = {}
        self.entries = []
        self.lock = threading.Lock()

    def offer(self, entry, replace=True):
        """"added" (new cell or room in the cell), "replaced" (in a full
        cell displaces the most similar neighbor — only refines) or the reason
        for the rejection: "no cell" (feature missing), "similar" (too close to a
        sound in the cell), "full" (cell full, not more different than its
        most similar pair)."""
        cell = cell_of(entry["features"])
        if cell is None or "clap" not in entry:
            return "no cell"
        vec = decode(entry["clap"])
        with self.lock:
            members = self.cells.setdefault(cell, [])
            sims = [cos(vec, m["_vec"]) for m in members]
            if sims and max(sims) >= self.similar:
                return "similar"
            result = "added"
            if len(members) >= self.per_cell and not replace:
                return "full"
            if len(members) >= self.per_cell:
                # full: only take it if it differs more than the most similar pair in the cell
                pair = max(((i, j, cos(members[i]["_vec"], members[j]["_vec"]))
                            for i in range(len(members)) for j in range(i + 1, len(members))), key=lambda x: x[2])
                if max(sims) >= pair[2]:
                    return "full"
                out = members.pop(pair[1])
                self.entries.remove(out)
                result = "replaced"
            entry["_vec"], entry["_cell"] = vec, cell
            members.append(entry)
            self.entries.append(entry)
            return result

    def load(self, entry):
        """Take over a stored sound without checking: after a re-measurement
        (other phrase, new vectors) old sounds often lie in the same cell
        or above --similar — offer() dropped them (Surge 337 -> 167). A
        continuation must not shrink the catalog."""
        vec = decode(entry["clap"])
        cell = cell_of(entry["features"]) or ()
        with self.lock:
            entry["_vec"], entry["_cell"] = vec, cell
            if cell:
                self.cells.setdefault(cell, []).append(entry)
            self.entries.append(entry)

    def pick(self, rng):
        with self.lock:
            # younger entries somewhat more often: there the sound space is still unexplored
            n = len(self.entries)
            i = min(n - 1, int(n * (1 - rng.random() ** 1.5)))
            return self.entries[i]


def parse_needs(needs):
    """["Gain 1 = 14.4", "Filter type 0 = Bell", "Highpass"] -> {name: text | None}."""
    out = {}
    for n in needs or []:
        if n.startswith("other ") or n.endswith(" on (waves, effects)"):
            continue
        if " > 0" in n:
            continue
        name, _, text = n.partition(" = ")
        out[name.strip()] = text.strip() or None
    return out


def candidates(profile):
    """Parameters that change the sound: [(name, weight, needs)]."""
    params = profile["measured"]["parameters"]
    out = []
    for name, p in params.items():
        src = params.get(p["sameAs"], {}) if "sameAs" in p else p
        if NOT_TIMBRE.search(name):
            continue
        does = src.get("does") or []
        if does and all(d["metric"] == "lufs" for d in does):
            continue   # level only
        w = WEIGHT.get(src.get("strength") or "none", 0.25)
        out.append((name, w, parse_needs(src.get("needs"))))
    return out


def in_turn(groups, order=None):
    """One of each group in turn until all are used up."""
    groups = {k: list(v) for k, v in groups.items()}
    out = []
    while any(groups.values()):
        out += [groups[k].pop() for k in order or sorted(groups) if groups[k]]
    return out


def seeds_from(catalog, n, rng):
    """Up to n presets (never silent ones), in turn across the combinations of
    models, the most used one first, and in each across the classes. Without
    models only across the classes."""
    combos = {}
    for p in catalog["presets"]:
        if p["features"].get("silent"):
            continue
        combos.setdefault(p.get("modules", ""), {}).setdefault(p["class"], []).append(p)
    ordered = {}
    for m, by_class in combos.items():
        for v in by_class.values():
            rng.shuffle(v)
        ordered[m] = in_turn(by_class)[::-1]
    return in_turn(ordered, sorted(ordered, key=lambda m: (-len(ordered[m]), m)))[:n]


class Modules:
    """The module map of a profile (tools/profile_modules.py). models =
    {switch: model} of a sound."""

    def __init__(self, spec):
        self.switches = {s["name"]: s for s in (spec or {}).get("switches", [])}
        self.switch_of = {c: s["name"] for s in self.switches.values() for c in s["controls"]}

    def models(self, values):
        return {n: min(s["options"], key=lambda o: abs(s["options"][o] - values[n])) for n, s in self.switches.items()}

    def idle(self, switch, models):
        return any(models[x] in opts for x, opts in self.switches[switch]["idle"].items())

    def acts(self, control, models):
        """Does the control change the sound under these models?"""
        s = self.switch_of.get(control)
        return s is None or (not self.idle(s, models) and control in self.switches[s]["acts"][models[s]])

    def key(self, control, models):
        """Name under which the run learns: per model for controls of a module."""
        s = self.switch_of.get(control)
        return control if s is None else f"{control} @ {models[s]}"

    def label(self, models):
        return " + ".join(models[s] for s in self.switches if not self.idle(s, models))

    def swap(self, params, switch, model, donor):
        """params with another model; its controls get the values of donor
        (parameter values of a preset that uses the model)."""
        s = self.switches[switch]
        rest = {n: v for n, v in params.items() if n != switch and n not in s["controls"]}
        return {switch: s["options"][model], **{c: round(donor[c], 4) for c in s["acts"][model]}, **rest}


def where(p):
    if p["source"] == "program":
        return {"program": p["program"]}
    return {"path": p["path"], **({"program": p["program"]} if "program" in p else {})}


def snap(steps, name, value):
    """The nearest step of a stepped parameter."""
    return min(steps[name], key=lambda v: abs(v - value)) if name in steps else value


def base_of(p):
    return {"name": p["name"], "category": p["category"], "source": p["source"], **where(p)}


def named_presets(catalog):
    """Presets with a class from the name: models for the class of explored sounds."""
    return [(decode(p["clap"]), p["class"]) for p in catalog["presets"] if p.get("classFrom") == "name" and p.get("clap")]


def class_of(f, vec, named, class_similar=0.85):
    """Class of the most similar named presets (CLAP, majority of the three
    nearest, if they are close enough) — the sound alone only separates
    pad/pluck/synth."""
    votes = {}
    for sim, c in sorted(((cos(vec, v), c) for v, c in named), reverse=True)[:3]:
        if sim >= class_similar:
            votes[c] = votes.get(c, 0) + sim
    if votes:
        return max(votes, key=votes.get), "nearest presets"
    return ppr.classify("", "", f)


def sound_name(words, cls, base):
    return f"{' '.join(words[:2]) or 'plain'} {cls} · {base['name']}"


def too_quiet(m):
    return m["silent"] or (m.get("lufs") or -70) <= -45


def stop_dawd(api, proc):
    """quit, then wait: terminate alone only ends bwrap, the dawd below it
    would keep running (own session) and keep its port."""
    try:
        api("treeClose")
        api("quit")
        proc.wait(timeout=20)
    except Exception:   # noqa: BLE001
        proc.terminate()


class Worker:
    """A dawd instance with project, instrument and phrase."""

    starting = threading.Lock()

    def __init__(self, workdir):
        with Worker.starting:   # two instances starting at once would take the same port
            self.port = pp.free_port(7740)
            self.proc = pp.start_dawd(self.port, workdir)
        self.api = pp.Dawd(self.port)
        self.out = os.path.join(workdir, "x.wav")
        proj = tempfile.mkdtemp(prefix="explore-", dir=workdir)
        api = self.api
        # waits for the plugin scan after the start (pluginInfo and createTrack do not)
        api("listPlugins")
        api("treeClose")
        if not api("treeSeed", dir=proj, label="explore").get("ok"):
            raise RuntimeError("treeSeed failed")
        api("treeSettings", autoBranch=False)
        api("updateSection", name="Section 1", length=4)

    def setup(self, info):
        api = self.api
        t = api("createTrack", type="midi", instrument=info["name"], format=info["format"])
        if not t.get("ok"):
            raise RuntimeError(t.get("error"))
        self.pid = t["id"]
        r = api("addMidiClip", track=t["index"], section="Section 1", startBeat=0, lengthBeats=8, notes=ppr.NOTES)
        if not r.get("ok"):
            raise RuntimeError(r.get("error"))
        self.render()   # LV2 only takes over values after the first render (--no-audio)
        self.state, self.text_values = {"start": ppr.parameter_values(api, self.pid)}, {}
        return self

    def render(self):
        r = self.api("render", file=self.out, section="Section 1", tail=2, force=True)
        if not r.get("ok"):
            raise RuntimeError(r.get("error"))
        m = pp.metrics(self.api, self.out, ppr.STIM, embed=True)
        if not m["silent"]:
            m["sustain"] = ppr.sustain_db(self.out)
        return m, m.pop("clap", None), m.pop("sound", None)

    def voice(self, m):
        """Fetch the version 2+ measures (describeTimbre, velocity) on the last
        render — only for accepted sounds, the cells do not need
        them. Afterwards the features are the same as in
        profile_presets --sounds (same phrase, phrase = VERSION)."""
        m = dict(m, **pp.timbre_metrics(self.api, self.out))
        m["velocity"] = pp.velocity_db(self.out)
        return ppr.features_of(m)

    def value_of(self, name, text):
        """Normalized value of a parameter text (needs: "FX Type = Delay"),
        None if the plugin does not know it."""
        key = (name, text)
        if key not in self.text_values:
            ok = self.api("setParameter", plugin=self.pid, texts={name: text}).get("ok")
            self.state.setdefault("changed", set()).add(name)
            self.text_values[key] = ppr.parameter_values(self.api, self.pid).get(name) if ok else None
        return self.text_values[key]

    def load(self, base, params):
        """Load base + params like loadPreset {sound} does for the user —
        what the catalog stores is what was measured. Returns the names the
        plugin does not have with this base."""
        r = ppr.load_clean(self.api, self.pid, self.state, sound={"base": base, "params": params})
        if not r.get("ok"):
            raise RuntimeError(r.get("error"))
        return [n for n in params if n in r.get("missingParameters", "").split(", ")]

    def evaluate(self, base, params, needs_texts):
        # the switches a parameter needs come first: in some synths names
        # depend on them (Surge: effect and oscillator controls)
        needs = {n: v for n, v in ((n, self.value_of(n, t)) for n, t in needs_texts.items()) if v is not None}
        rest = {n: v for n, v in params.items() if n not in needs}
        params.clear()
        params.update(needs, **rest)
        # what the base preset does not have is dropped (also from the stored sound)
        for n in self.load(base, params):
            del params[n]
        # the first render after a change can still hold the previous sound (MDA
        # JX10: up to 17 dB louder, CLAP 0.65 to the second one) — discard it
        self.api("render", file=self.out, section="Section 1", tail=2, force=True)
        return self.render()

    def steps(self, base, names):
        """{parameter: its values} of the switches and stepped knobs, read back
        from a sweep of all parameters at once. A value between two steps
        can sound different in the sandbox than in the unidaw process. Loaded
        as a sound: after setParameter the plugin reports the value as set,
        after loadPreset the step."""
        seen = {n: set() for n in names}
        for i in range(65):
            self.load(base, {n: i / 64 for n in names})
            now = ppr.parameter_values(self.api, self.pid)
            for n in names:
                if n in now:
                    seen[n].add(round(now[n], 4))
        return {n: sorted(v) for n, v in seen.items() if 2 <= len(v) <= 30}

    def values(self, base):
        """Parameter values of a preset."""
        self.load(base, {})
        return ppr.parameter_values(self.api, self.pid)

    def close(self):
        stop_dawd(self.api, self.proc)


def log_now(*a):
    print(*a, flush=True)   # redirected to a file, otherwise only visible at the end


def explore(name, fmt, args, log=log_now):
    rng = random.Random(args.seed)
    workdir = tempfile.mkdtemp(prefix="dawd-explore-")
    first = Worker(tempfile.mkdtemp(prefix="w-", dir=workdir))
    info = first.api("pluginInfo", name=name, **({"format": fmt} if fmt else {}), limit=1)
    if not info.get("ok"):
        first.close()
        raise RuntimeError(info.get("error"))
    slug = info["profileId"]
    prof_path = os.path.join(pp.PROFILES, slug + ".json")
    cat_path = os.path.join(pp.PROFILES, slug + "-presets.json")
    # trial runs: UNIDAW_PROFILE_OUT=<folder> (continues there, otherwise at the repo's archive)
    out_path = os.path.join(pp.OUT, slug + "-sounds.json")
    src_path = out_path if os.path.exists(out_path) else os.path.join(pp.PROFILES, slug + "-sounds.json")
    if not os.path.exists(prof_path) or not os.path.exists(cat_path):
        first.close()
        raise RuntimeError(f"need the profile and the preset catalog first: {prof_path}, {cat_path}")
    profile = json.load(open(prof_path))
    catalog = json.load(open(cat_path))
    # only parameters the plugin really has (profile of another
    # version, Surge: "A Osc 1 Sub Mix")
    first.setup(info)
    present = {p["name"] for p in first.api("listParameters", plugin=first.pid, limit=1000)["parameters"]}
    modules = Modules(profile.get("modules"))
    # the needs of a module's controls are in the module map
    cands = [(n, w, {} if n in modules.switch_of else {d: t for d, t in nd.items() if d in present})
             for n, w, nd in candidates(profile) if n in present and n not in modules.switches]
    if not cands:
        first.close()
        raise RuntimeError("no parameters to vary")

    steps = first.steps(base_of(next(p for p in catalog["presets"] if not p["features"].get("silent"))), [c[0] for c in cands])

    named = named_presets(catalog)
    archive = Archive(args.per_cell, args.similar)
    seeds = {}
    learned = {}
    if os.path.exists(src_path):
        old = json.load(open(src_path))
        learned = old.get("explore", {}).get("learned", {})
        for s in old.get("sounds", []):
            archive.load(dict(s))
            seeds[json.dumps(s["base"], sort_keys=True)] = s["base"]
    # models of a preset ("Triple VCO + Ladder") -> presets that can lend a module
    donors = {}
    for p in catalog["presets"] if modules.switches else []:
        for m in p["modules"].split(" + ") if not p["features"].get("silent") else []:
            donors.setdefault(m, []).append(base_of(p))
    for p in seeds_from(catalog, args.seeds, rng):
        base = base_of(p)
        seeds[json.dumps(base, sort_keys=True)] = base
        # the preset itself is the first entry of its cell (is not stored)
        if "clap" in p:
            archive.offer({"base": base, "params": {}, "features": p["features"], "clap": p["clap"],
                           "class": p["class"], "classFrom": p.get("classFrom"), "preset": True}, replace=False)
    log(f"{info['name']} ({info['format']}): {len(cands)} parameters to vary "
        f"({len(candidates(profile)) - len(cands)} from the profile missing in the plugin), {len(seeds)} seeds, "
        f"{sum(1 for e in archive.entries if not e.get('preset'))} sounds so far, {args.workers} workers")

    with ThreadPoolExecutor(max(1, args.workers - 1)) as ex:   # each start waits for a plugin scan
        workers = [first, *ex.map(lambda _: Worker(tempfile.mkdtemp(prefix="w-", dir=workdir)).setup(info),
                                  range(args.workers - 1))]
    stats = {"evaluated": 0, "added": 0, "replaced": 0, "rejected": 0, "failed": 0, "failedInRow": 0, "recent": [],
             "swaps": 0, "swapsAdded": 0}
    # rejection reasons (silent, quiet, no cell, similar, full) and side counts:
    # "as parent" = CLAP similarity to the parent sound above --similar,
    # "unchanged" = no change was left (parameter missing in the base preset)
    reasons = {}
    stop = threading.Event()
    reason = ["budget"]
    t0 = time.time()
    names = [c[0] for c in cands]
    weights = [c[1] for c in cands]
    needs = {c[0]: c[2] for c in cands}

    # Learning along: per parameter, how often a change moved the sound audibly
    # (CLAP distance to the parent sound). What never moves anything (controls of an
    # unused scene, empty effect slot) is drawn less often.
    tried, moved = {}, {}
    for n, (t, mv) in learned.items():
        tried[n], moved[n] = t, mv

    def weight(key, start):
        t = tried.get(key, 0)
        return start if t < 5 else start * (0.1 + moved.get(key, 0) / t)

    preset_values = {}

    def values_of(w, base):
        key = json.dumps(base, sort_keys=True)
        if key not in preset_values:
            preset_values[key] = w.values(base)
        return preset_values[key]

    def child(w):
        """New candidate: parent entry + 2–5 coarse changes, or now and then
        another module. changed = {parameter: name under which it learns}."""
        parent = None
        if archive.entries and rng.random() < 0.85:
            parent = archive.pick(rng)
            base, params = parent["base"], dict(parent["params"])
        else:
            base, params = rng.choice(list(seeds.values())), {}
        models = modules.models({**values_of(w, base), **params}) if modules.switches else {}
        if models and rng.random() < args.swap:
            free = [s for s in modules.switches if not modules.idle(s, models)]
            with archive.lock:
                switch = rng.choices(free, weights=[weight(s, 1.0) for s in free])[0]
            model = rng.choice([o for o in modules.switches[switch]["options"] if o != models[switch] and donors.get(o)])
            params = modules.swap(params, switch, model, values_of(w, rng.choice(donors[model])))
            return base, params, {}, parent, {switch: switch}, modules.label({**models, switch: model})
        k = rng.randint(2, 5)
        texts = {}
        with archive.lock:
            w_now = [weight(modules.key(n, models), weights[i]) if modules.acts(n, models) else 0.0
                     for i, n in enumerate(names)]
        changed = {n: modules.key(n, models) for n in rng.choices(names, weights=w_now, k=k)}
        for n in changed:
            cur = params.get(n)
            if cur is None or rng.random() < 0.3:
                params[n] = round(rng.random(), 3)
            else:
                params[n] = round(min(1.0, max(0.0, cur + rng.gauss(0, 0.35))), 3)
            params[n] = snap(steps, n, params[n])
            for dep, text in needs[n].items():
                if text:
                    texts[dep] = text
        return base, params, texts, parent, changed, modules.label(models)

    def run(w):
        while not stop.is_set():
            with archive.lock:
                if stats["evaluated"] >= args.budget:
                    stop.set()
                    break
            try:
                base, params, texts, parent, changed, label = child(w)
                m, vec, sound = w.evaluate(base, params, texts)
            except Exception as e:   # noqa: BLE001 — a broken candidate does not stop the run
                with archive.lock:
                    stats["failed"] += 1
                    stats["failedInRow"] += 1
                    if stats["failedInRow"] >= 50:
                        reason[0] = f"50 failures in a row (last: {e})"
                        stop.set()
                log(f"  failed: {e}")
                continue
            feats = {k: m.get(k) for k in ("lufs", "brightness", "width", "attack", "sustain", "tail")}
            feats["silent"] = m["silent"]
            entry = {"base": base, "params": params, "features": feats, **({"modules": label} if label else {})}
            swapped = not modules.switches.keys().isdisjoint(changed)
            got = None
            if m["silent"]:
                why = "silent"
            elif (m.get("lufs") or -70) <= -45:
                why = "quiet"
            elif not vec:
                why = "no clap"
            else:
                entry["clap"] = vec
                if sound:
                    entry["sound"] = sound
                why = archive.offer(entry)
                if why in ("added", "replaced"):
                    got, why = why, None
                    try:
                        full = w.voice(m)
                    except Exception as e:   # noqa: BLE001
                        log(f"  voice metrics failed: {e}")
                        full = None
                    with archive.lock:
                        if full:
                            entry["features"], entry["phrase"] = full, ppr.PHRASE
                        elif entry in archive.entries:
                            # without full features not into the catalog (otherwise it would count as measured with the old phrase)
                            archive.entries.remove(entry)
                            archive.cells[entry["_cell"]].remove(entry)
            with archive.lock:
                if why:
                    reasons[why] = reasons.get(why, 0) + 1
                if parent is not None and params == parent["params"]:
                    reasons["unchanged"] = reasons.get("unchanged", 0) + 1
                if parent is not None and parent.get("_vec") and vec:
                    new = cos(decode(vec), parent["_vec"]) < args.similar
                    if not new:
                        reasons["as parent"] = reasons.get("as parent", 0) + 1
                    for key in (key for n, key in changed.items() if n in params):
                        tried[key] = tried.get(key, 0) + 1
                        moved[key] = moved.get(key, 0) + new

                stats["evaluated"] += 1
                stats["failedInRow"] = 0
                stats[got or "rejected"] += 1
                stats["swaps"] += swapped
                stats["swapsAdded"] += swapped and got == "added"
                # only growth counts for the stop — replacing only refines
                stats["recent"] = (stats["recent"] + [got == "added"])[-args.window:]
                n, rate = stats["evaluated"], sum(stats["recent"]) / max(1, len(stats["recent"]))
                if n >= args.min_evals and len(stats["recent"]) >= args.window and rate < args.stop_rate:
                    reason[0] = f"saturated ({rate:.1%} new in the last {args.window})"
                    stop.set()
            if n % 50 == 0:
                el = time.time() - t0
                log(f"  {n} evaluated, {len(archive.entries)} in archive, {len(archive.cells)} cells, "
                    f"{rate:.0%} new recently ({stats['replaced']} replaced), "
                    f"{stats['swapsAdded']} of {stats['swaps']} module swaps new, {n / el * 60:.0f}/min, "
                    f"rejected: {json.dumps(reasons, sort_keys=True)}")
            if n % 200 == 0:
                save()

    def save():
        with archive.lock:
            sounds = [e for e in archive.entries if not e.get("preset")]
            # ids stay when continuing (loadPreset {sound}), new sounds keep counting up
            top = max((int(e["id"][1:]) for e in sounds if e.get("id")), default=0)
            for e in sounds:
                if not e.get("id"):
                    top += 1
                    e["id"] = f"s{top:04d}"
        out = []
        for e in sorted(sounds, key=lambda e: e["id"]):
            f = e["features"]
            cls, by = class_of(f, e["_vec"], named, args.class_similar)
            words = ppr.words_for(f)
            base = dict(e["base"])
            if "path" in base:   # relative, without user name (profile_plugin.catalog_path)
                base["path"] = pp.catalog_path(base["path"])
            s = {"id": e["id"], "name": sound_name(words, cls, base),
                 "base": base, "params": e["params"], "class": cls, "classFrom": by, "words": words,
                 "features": f, "clap": e["clap"]}
            for k in ("sound", "phrase", "modules"):
                if k in e:
                    s[k] = e[k]
            out.append(s)
        result = {
            "plugin": {k: info.get(k) for k in ("name", "format", "uid", "vendor", "version")},
            "generated": datetime.datetime.now().isoformat(timespec="seconds"),
            "signal": ppr.SIGNAL,
            "phrase": ppr.PHRASE,
            "explore": {"parameters": names,
                        "effective": sorted(((n, round(moved.get(n, 0) / tried[n], 2)) for n in tried if tried[n] >= 5),
                                            key=lambda x: -x[1])[:40],
                        "learned": {n: [tried[n], moved.get(n, 0)] for n in sorted(tried)}, "evaluated": stats["evaluated"], "added": stats["added"], "replaced": stats["replaced"],
                        **({"swaps": stats["swaps"], "swapsAdded": stats["swapsAdded"]} if modules.switches else {}),
                        "failed": stats["failed"], "rejected": dict(sorted(reasons.items())),
                        "cells": len(archive.cells), "stopped": reason[0],
                        "perCell": args.per_cell, "similar": args.similar},
            "sounds": out,
        }
        tmp = out_path + ".tmp"
        with open(tmp, "w") as fh:
            json.dump(result, fh, indent=1, ensure_ascii=False)
        os.replace(tmp, out_path)

    # SIGTERM/SIGINT: finish computing, save, end the dawds via quit (when
    # started in the background the shell ignores SIGINT — hence both)
    def on_signal(signum, _frame):
        reason[0] = f"signal {signal.Signals(signum).name}"
        stop.set()

    for sig in (signal.SIGTERM, signal.SIGINT):
        signal.signal(sig, on_signal)
    threads = [threading.Thread(target=run, args=(w,), daemon=True) for w in workers]
    try:
        for t in threads:
            t.start()
        for t in threads:
            t.join()
    except KeyboardInterrupt:
        reason[0] = "interrupted"
        stop.set()
        for t in threads:
            t.join()
    finally:
        save()
        for w in workers:
            w.close()
    log(f"wrote {out_path}: {sum(1 for e in archive.entries if not e.get('preset'))} sounds in {len(archive.cells)} cells, "
        f"{stats['evaluated']} evaluated, stopped: {reason[0]}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("name")
    ap.add_argument("--format")
    ap.add_argument("--budget", type=int, default=3000, help="höchstens so viele Kandidaten")
    ap.add_argument("--workers", type=int, default=4, help="parallele dawd-Instanzen")
    ap.add_argument("--seeds", type=int, default=40, help="Presets als Startpunkte")
    ap.add_argument("--swap", type=float, default=0.1, help="share of candidates that exchange a module (only with a module map)")
    ap.add_argument("--per-cell", type=int, default=4, help="Klänge je Fach")
    ap.add_argument("--similar", type=float, default=0.92, help="CLAP-Ähnlichkeit, ab der zwei Klänge gleich gelten")
    ap.add_argument("--class-similar", type=float, default=0.85, help="Ähnlichkeit, ab der ein Preset seine Klasse vererbt")
    ap.add_argument("--window", type=int, default=300, help="Fenster für die Abbruch-Rate")
    ap.add_argument("--stop-rate", type=float, default=0.02, help="Schluss unter diesem Anteil neuer Klänge")
    ap.add_argument("--min-evals", type=int, default=500)
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()
    explore(args.name, args.format, args)


if __name__ == "__main__":
    main()
