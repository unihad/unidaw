#!/usr/bin/env python3
"""Module map of an instrument: which controls act under which model.

    tools/profile_modules.py "<instrument>" [--format VST3] [--workers 6] [--presets 8]

Some instruments have switches that exchange a whole module (oscillator or
filter model). Most controls of a module then act only under some models.
The switches are named in dawd/plugin-profiles/coreset.json (`modules`):
- switches: the module switches in the order of the parameter list. The
  controls of a module are the parameters after its switch, up to the next one
- until: the first parameter after the last module
- hold: settings during the measurement (effects off, random drift off)
What acts is measured:

1. Every preset of the preset catalog is loaded and its models are read.
2. Per model up to --presets presets that use it, spread over the classes,
   play one note. Every control goes to its ends; it acts if a third-octave
   band moves by more than 1.5 dB and twice the spread of repeated renders,
   in at least one of the presets. Every hit is confirmed with two more renders
   on each side, so that a random phase does not count. A modulation depth
   is tested with a source set.
3. In the same presets the other switches go through their models. If nothing
   moves in any preset, that module is idle under this model.

Result: `modules` in the profile (<format>-<uid>.json: per switch the options
with their values, per option the acting controls with the change in dB, and
under which models it is idle) and `modules` per preset in the preset catalog
("Triple VCO + Ladder", without idle modules). tools/explore_sounds.py uses both.
"""
import argparse
import datetime
import json
import os
import queue
import random
import re
import sys
import tempfile
import threading

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import explore_sounds as es  # noqa: E402
import profile_plugin as pp  # noqa: E402
import profile_presets as ppr  # noqa: E402

SECONDS = 1.5
NOTE = [{"pitch": 48, "beat": 0, "beats": 2.8, "velocity": 100}]
SIGNAL = "MIDI: C3 1.4 s, velocity 100 (120 BPM)"
MIN_DB, NOISE_FACTOR = 1.5, 2.0
CHUNK = 12   # controls per job
CENTRES = [40 * 2 ** (i / 3) for i in range(27)]


def bands(path):
    """Level per third-octave band (dB) from 40 Hz to 16 kHz."""
    x, rate = pp.read_wav(path)
    x = np.asarray(x, float)
    p = np.abs(np.fft.rfft(x * np.hanning(len(x)))) ** 2
    f = np.fft.rfftfreq(len(x), 1 / rate)
    return 10 * np.log10(np.array([p[(f >= c / 2 ** (1 / 6)) & (f < c * 2 ** (1 / 6))].sum() for c in CENTRES]) + 1e-9)


def distance(a, b):
    """Largest change of a band that is within 45 dB of the loudest one."""
    top = max(a.max(), b.max())
    audible = (a > top - 45) | (b > top - 45)
    return float(np.abs(np.maximum(a, top - 60) - np.maximum(b, top - 60))[audible].max())


def source_of(control, names):
    """The source parameter of a modulation depth ("PWModDepth" -> "PWModSrc")."""
    m = re.match(r"(.*)(?:Depth|Dpt)( \(\d+\))?$", control)
    src = m and f"{m[1]}Src{m[2] or ''}"
    return src if src in names else None


def sections(order, spec):
    """{switch: its controls} from the parameter order."""
    ends = spec["switches"][1:] + [spec["until"]]
    return {s: order[order.index(s) + 1:order.index(e)] for s, e in zip(spec["switches"], ends)}


class Probe(es.Worker):
    def setup(self, info, hold):
        api = self.api
        api("updateSection", name="Section 1", length=SECONDS)
        t = api("createTrack", type="midi", instrument=info["name"], format=info["format"])
        if not t.get("ok"):
            raise RuntimeError(t.get("error"))
        self.pid, self.hold = t["id"], hold
        api("addMidiClip", track=t["index"], section="Section 1", startBeat=0, lengthBeats=3, notes=NOTE)
        self.sound()
        params = api("listParameters", plugin=self.pid, limit=2000)["parameters"]
        self.order = [p["name"] for p in sorted(params, key=lambda p: p["index"])]
        self.state = {"start": {p["name"]: p["value"] for p in params}}
        return self

    def set(self, **kw):
        r = self.api("setParameter", plugin=self.pid, **kw)
        if not r.get("ok"):
            raise RuntimeError(r.get("error"))
        return r

    def sound(self):
        r = self.api("render", file=self.out, section="Section 1", tail=0, force=True)
        if not r.get("ok"):
            raise RuntimeError(r.get("error"))
        return bands(self.out)

    def preset(self, p):
        r = ppr.load_clean(self.api, self.pid, self.state, **es.where(p))
        if not r.get("ok"):
            raise RuntimeError(r.get("error"))

    def values_named(self, names):
        """Values of these parameters: all of them take a second (their texts)."""
        found = {}
        for query in {re.sub(r" \(\d+\)$", "", n) for n in names}:
            r = self.api("listParameters", plugin=self.pid, query=query, limit=2000)
            found.update({p["name"]: p["value"] for p in r["parameters"]})
        return {n: found[n] for n in names}

    def options(self, switch):
        """[(text, value)] of a switch."""
        # options are only listed with samples
        p = next(p for p in self.api("listParameters", plugin=self.pid, samples=5, limit=2000)["parameters"] if p["name"] == switch)
        n = len(p["options"])
        return [(o, round(i / (n - 1), 4)) for i, o in enumerate(p["options"])]

    def probe(self, p, controls, others, acts, moved):
        """One preset: adds to acts {control: dB} and moved {switch} what moves
        the sound. False if the preset is too quiet to measure."""
        self.preset(p)
        self.set(texts=self.hold)
        start = ppr.parameter_values(self.api, self.pid)
        self.state["changed"] = set(start)
        self.sound()   # the first render can still hold the previous sound
        ref = [self.sound() for _ in range(3)]
        if max(x.max() for x in ref) < 30:
            return False

        def spread_of(xs):
            return max(distance(a, b) for i, a in enumerate(xs) for b in xs[:i])

        def differ(xs):
            """Smallest change between the two sides if it is above the spread."""
            db = min(distance(a, b) for a in xs for b in ref)
            spreads = [spread_of(ref)] + ([spread_of(xs)] if len(xs) > 1 else [])
            return db if db > max(MIN_DB, NOISE_FACTOR * max(spreads)) else None

        def change(name, values, extra):
            for v in values:
                if abs(start[name] - v) < 0.02:
                    continue
                there, back = {**extra, name: v}, {n: start[n] for n in (*extra, name)}
                self.set(values=there)
                xs, hit = [self.sound()], None
                if differ(xs):
                    self.set(values=back)
                    ref.extend(self.sound() for _ in range(2))
                    self.set(values=there)
                    xs += [self.sound() for _ in range(2)]
                    hit = differ(xs)
                self.set(values=back)
                if hit:
                    return hit
            return None

        for name in controls:
            if name in acts:
                continue
            src = source_of(name, start)
            db = change(name, (0.0, 1.0), {src: 0.25} if src and start[src] < 0.02 else {})
            if db:
                acts[name] = round(db, 1)
                if src:
                    acts.setdefault(src, round(db, 1))
        for sw, values in others.items():
            if sw not in moved and change(sw, values, {}):
                moved.add(sw)
        return True


def spread(presets, rng):
    """Presets in turn across the classes."""
    groups = {}
    for p in presets:
        groups.setdefault(p["class"], []).append(p)
    for v in groups.values():
        rng.shuffle(v)
    return es.in_turn(groups)


def pool(workers, jobs, run):
    """run(worker, job) for all jobs; an error of a job stops the tool."""
    q, errors = queue.Queue(), []
    for j in jobs:
        q.put(j)

    def loop(w):
        while not errors:
            try:
                run(w, q.get_nowait())
            except queue.Empty:
                return
            except Exception as e:   # noqa: BLE001
                errors.append(e)

    ts = [threading.Thread(target=loop, args=(w,)) for w in workers]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    if errors:
        raise errors[0]


def write(path, data):
    with open(path + ".tmp", "w") as fh:
        json.dump(data, fh, indent=1, ensure_ascii=False)
    os.replace(path + ".tmp", path)


def measure(name, fmt, args, log=es.log_now):
    spec = next((c["modules"] for c in json.load(open(os.path.join(pp.PROFILES, "coreset.json")))["plugins"]
                 if c["name"] == name and c.get("modules") and fmt in (None, c["format"])), None)
    if not spec:
        raise SystemExit(f"no modules for {name} in coreset.json")
    workdir = tempfile.mkdtemp(prefix="dawd-modules-")
    workers = []
    try:
        for _ in range(args.workers):
            workers.append(Probe(tempfile.mkdtemp(prefix="w-", dir=workdir)))
        first = workers[0]
        info = first.api("pluginInfo", name=name, **({"format": fmt} if fmt else {}), limit=1)
        if not info.get("ok"):
            raise RuntimeError(info.get("error"))
        pool(workers, workers, lambda _, w: w.setup(info, spec.get("hold", {})))
        slug = info["profileId"]
        profile = json.load(open(os.path.join(pp.PROFILES, slug + ".json")))
        catalog = json.load(open(os.path.join(pp.PROFILES, slug + "-presets.json")))
        controls = sections(first.order, spec)
        options = {s: first.options(s) for s in spec["switches"]}
        log(f"{name}: " + "; ".join(f"{s}: {len(options[s])} models, {len(c)} controls" for s, c in controls.items()))

        # 1. The models of every preset
        models = {}

        def read(w, i):
            w.preset(catalog["presets"][i])
            now = w.values_named(options)
            models[i] = {s: min(o, key=lambda x: abs(x[1] - now[s]))[0] for s, o in options.items()}

        pool(workers, range(len(catalog["presets"])), read)
        log(f"  models of {len(models)} presets read")

        # 2. + 3. What acts under each model
        rng = random.Random(1)
        keys = [(s, o) for s, opts in options.items() for o, _ in opts]
        acts, moved, used = {k: {} for k in keys}, {k: set() for k in keys}, {k: set() for k in keys}
        users = {(s, o): spread([p for i, p in enumerate(catalog["presets"]) if models[i][s] == o and not es.too_quiet(p["features"])],
                                rng)[:args.presets] for s, o in keys}
        # small jobs, one preset after the other: what already acts is not tested again
        jobs = [(k, n, c) for n in range(args.presets) for k in keys if n < len(users[k])
                for c in range(0, len(controls[k[0]]), CHUNK)]

        def act(w, job):
            k, n, c = job
            others = {x: [v for _, v in opts] for x, opts in options.items() if x != k[0]} if c == 0 else {}
            if w.probe(users[k][n], controls[k[0]][c:c + CHUNK], others, acts[k], moved[k]):
                used[k].add(n)

        pool(workers, jobs, act)
        still = {k: sorted(set(options) - {k[0]} - moved[k]) for k in keys}
        for k in keys:
            if not used[k]:
                raise RuntimeError(f"{k}: no audible preset uses it")
            log(f"  {k[0]} = {k[1]}: {len(acts[k])} of {len(controls[k[0]])} controls act ({len(used[k])} presets)"
                + (f", idle: {', '.join(still[k])}" if still[k] else ""))
    finally:
        for w in workers:
            w.close()

    profile["modules"] = {
        "generated": datetime.datetime.now().isoformat(timespec="seconds"),
        "signal": SIGNAL, "unit": "dB, largest change of a third-octave band", "presets": args.presets,
        "switches": [{"name": s, "options": dict(options[s]), "controls": controls[s],
                      "acts": {o: acts[s, o] for o, _ in options[s]},
                      "idle": {x: [o for o, _ in options[x] if s in still[x, o]] for x in options
                               if any(s in still[x, o] for o, _ in options[x])}} for s in spec["switches"]]}
    modules = es.Modules(profile["modules"])
    for i, p in enumerate(catalog["presets"]):
        p["modules"] = modules.label(models[i])
    write(os.path.join(pp.OUT, slug + ".json"), profile)
    write(os.path.join(pp.OUT, slug + "-presets.json"), catalog)
    log(f"wrote {slug}.json and {slug}-presets.json to {pp.OUT}: {len({p['modules'] for p in catalog['presets']})} combinations")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("name")
    ap.add_argument("--format")
    ap.add_argument("--workers", type=int, default=6)
    ap.add_argument("--presets", type=int, default=8, help="presets per model")
    args = ap.parse_args()
    # plugin in the unidaw process: reading all values is ten times faster
    os.environ.setdefault("UNIDAW_PLUGIN_SANDBOX", "0")
    measure(args.name, args.format, args)


if __name__ == "__main__":
    main()
