#!/usr/bin/env python3
"""Check and fit a model of an audio effect against a measurement
(tools/measure_effect.py). Works for any effect: the model is an
offline renderer, the checks are the ones of measure_effect compare.

    tools/fit_effect.py check PROJECT.json [--params P.json] [--settings GLOB] [--strict] [--full] [--worst N] [--json OUT]
    tools/fit_effect.py fit   PROJECT.json [--params P.json] [--only a,b] [--settings GLOB] [--evals N] [--step S] [--out BEST.json]

check renders every setting of the measurement through the model and
counts the checks outside the thresholds: one line TOTAL (and one per
further reference), with --full per group (setting id before ":") and per
threshold key. fit searches the model parameters of "params" in one joint
fit over all settings (Nelder-Mead on the parameters scaled to their
bounds): the cost is the sum over all checks of min((diff / limit)^2, cap).
It writes the best parameters to --out after every improvement, so a fit
can be stopped and continued with --params.

The project file (JSON; paths relative to it):

    {"reference": "../effect-1",
     "model": ["./model", "{in}", "{out}"],
     "map": {"Drive": {"arg": "drive"},
             "Mode": {"arg": "mode", "values": {"A": 0, "B": 1}},
             "Cutoff": {"arg": "cutoff", "scale": 1.0, "offset": 0.0}},
     "fixed": {"oversample": 2},
     "params": [{"name": "kneeDb", "start": -6, "min": -24, "max": 0}],
     "thresholds": {"gain_db": 1.0, "shape": {"limit": 0.1}},
     "cap": 25}

- reference: folder of a measurement (measurement.json, calibration.wav),
  or a list of folders or {"dir", "name", "keys"}: each one is counted on its own
  line; keys limits it to these threshold keys (e.g. ["burst_db"] for a
  second measurement with bursts).
- model: command of the renderer. {in} is the calibration render as raw
  mono float32 (44.1 kHz), {out} the file it writes: raw float32, mono or
  ("channels": 2) interleaved stereo. The settings follow as key=value
  arguments: fixed, then the mapped parameters of the setting, then the
  fitted params.
- map: parameter of the measurement -> argument of the model, from the
  displayed text of the setting: "values" for choices, else the first
  number in the text times scale plus offset. Parameters not in map are
  not passed. "mapper": "map.py" instead: a file with
  args(setting) -> ["key=value", ...] (setting: id, params, texts of the
  measurement) for couplings a table cannot say.
- thresholds: limits that replace the ones of measure_effect (a number is
  the limit, an object is merged); --strict counts with the defaults.

check and fit take a share of the machine's budget for compute runs and wait
until it is free (tools/compute_run.py): at most 8 workers and 5 GB, also for
a script that imports Project and starts its own pool.

Needs numpy. The measurement data stay outside the repo; a project file
and its model live next to them.
"""
import argparse
import collections
import concurrent.futures as cf
import copy
import fnmatch
import importlib.util
import json
import math
import multiprocessing
import os
import re
import subprocess
import sys
import tempfile

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compute_run  # noqa: E402
import measure_effect as me  # noqa: E402

NUMBER = re.compile(r"[-+]?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?")


class Project:
    def __init__(self, path, strict=False):
        self.path = os.path.abspath(path)
        self.dir = os.path.dirname(self.path)
        p = json.load(open(self.path))
        self.raw = p
        rel = lambda x: x if os.path.isabs(x) else os.path.join(self.dir, x)
        orig = p["reference"] if "reference" in p else p["original"]   # older project files
        if isinstance(orig, str):
            orig = [{"dir": orig}]
        self.references = []
        self.tmp = compute_run.scratch("fit-effect-", self)
        for i, o in enumerate(orig):
            o = {"dir": o} if isinstance(o, str) else o
            d = rel(os.path.expanduser(o["dir"]))
            m = json.load(open(os.path.join(d, "measurement.json")))
            cal, rate = me.read_wav(os.path.join(d, "calibration.wav"))
            if rate != me.RATE:
                raise SystemExit(f"{d}: calibration at {rate} Hz, the model renders at {me.RATE} Hz")
            inp = os.path.join(self.tmp, f"in{i}.f32")
            cal.mean(axis=1).astype("<f4").tofile(inp)
            self.references.append({"name": o.get("name") or ("TOTAL" if i == 0 else os.path.basename(d.rstrip("/"))),
                                   "keys": set(o["keys"]) if o.get("keys") else None, "layout": m["layout"],
                                   "settings": m["settings"], "cal": cal, "in": inp})
        self.model = [rel(a) if a.startswith("./") or a.startswith("../") else a for a in p["model"]]
        self.channels = p.get("channels", 1)
        self.map = p.get("map", {})
        self.mapper = None
        if p.get("mapper"):
            spec = importlib.util.spec_from_file_location("fit_mapper", rel(p["mapper"]))
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
            self.mapper = mod.args
        self.fixed = p.get("fixed", {})
        self.params = p.get("params", [])
        self.cap = float(p.get("cap", 25))
        self.thresholds = copy.deepcopy(me.THRESHOLDS)
        if not strict:
            for k, v in p.get("thresholds", {}).items():
                if k not in self.thresholds:
                    raise SystemExit(f"unknown threshold key {k!r} (known: {', '.join(self.thresholds)})")
                self.thresholds[k].update(v if isinstance(v, dict) else {"limit": float(v)})

    def setting_args(self, s):
        if self.mapper:
            return list(self.mapper(s))
        out = []
        for name, rule in self.map.items():
            text = s["texts"].get(name)
            if text is None:
                raise SystemExit(f"{s['id']}: no text for parameter {name!r} in the measurement")
            if text in rule.get("values", {}):
                v = rule["values"][text]
            else:
                n = NUMBER.search(text)
                if not n:
                    raise SystemExit(f"{s['id']}: {name}={text!r} is no number and not in values")
                v = float(n.group(0)) * rule.get("scale", 1.0) + rule.get("offset", 0.0)
            out.append(f"{rule['arg']}={v:g}" if isinstance(v, (int, float)) else f"{rule['arg']}={v}")
        return out

    def jobs(self, pattern=None):
        """[(reference index, setting)] for the settings that match pattern."""
        return [(i, s) for i, o in enumerate(self.references) for s in o["settings"]
                if not pattern or fnmatch.fnmatch(s["id"], pattern)]


def fmt(v):
    return f"{v:.6g}"


def render(project, oi, s, values):
    o = project.references[oi]
    fd, out = tempfile.mkstemp(suffix=".f32", dir=project.tmp)
    os.close(fd)
    args = [f"{k}={v}" for k, v in project.fixed.items()] + project.setting_args(s) + \
        [f"{k}={fmt(v)}" for k, v in values.items()]
    cmd = [a.replace("{in}", o["in"]).replace("{out}", out) for a in project.model] + args
    r = subprocess.run(cmd, capture_output=True, text=True)
    try:
        if r.returncode != 0:
            raise RuntimeError(f"model failed on {s['id']} ({r.returncode}): {r.stderr.strip()[-300:]}")
        y = np.fromfile(out, dtype="<f4").astype(float)
    finally:
        os.unlink(out)
    y = y.reshape(-1, 2) if project.channels == 2 else np.stack([y, y], axis=1)
    n = len(o["cal"])
    return np.vstack([y[:n], np.zeros((max(0, n - len(y)), 2))])


def rows_of(project, oi, s, m):
    """[(metric, key, reference, model, ok)] of one setting."""
    th, keys = project.thresholds, project.references[oi]["keys"]
    fa, fb = me.flat(s["metrics"]), me.flat(m) if m else {}
    out = []
    for k, (key, va) in fa.items():
        if keys and key not in keys:
            continue
        vb = fb.get(k, (None, None))[1]
        if m is None:
            out.append((k, key, va, None, False))
            continue
        ok = me.judge(key, va, vb, th)
        if ok is not None:
            out.append((k, key, va, vb, ok))
    return out


def cost_of(project, rows):
    th, e = project.thresholds, 0.0
    for k, key, va, vb, ok in rows:
        if vb is None:
            e += project.cap
            continue
        t = th[key]
        lim = max(t["limit"] * abs(va), t.get("min", 0)) if t["kind"] == "rel" else t["limit"]
        fl = t.get("floor")
        if fl is not None and va < fl and vb < fl:
            continue
        d = (vb - va) / lim
        if t["kind"] == "max" and d < 0:
            d = 0
        e += min(d * d, project.cap)
    return e


_P = None


def _evaluate(job):
    oi, sid, values = job
    o = _P.references[oi]
    s = next(x for x in o["settings"] if x["id"] == sid)
    y = render(_P, oi, s, values)
    m = me.analyse(o["cal"], y, o["layout"])[0] if np.all(np.isfinite(y)) and np.max(np.abs(y)) < 100 else None
    return oi, sid, rows_of(_P, oi, s, m)


class Evaluator:
    """Renders and analyses settings in parallel worker processes."""

    def __init__(self, project, jobs=None):
        global _P
        _P = project
        self.project = project
        self.pool = cf.ProcessPoolExecutor(jobs,   # waits for its share: compute_run.guard()
                                           mp_context=multiprocessing.get_context("fork"))

    def run(self, values, pattern=None):
        """{(reference index, setting id): rows}"""
        work = [(oi, s["id"], values) for oi, s in self.project.jobs(pattern)]
        if not work:
            raise SystemExit(f"no setting matches {pattern!r}")
        return {(oi, sid): rows for oi, sid, rows in self.pool.map(_evaluate, work)}

    def close(self):
        self.pool.shutdown()


def group_of(sid):
    return sid.split(":")[0]


def summary(project, res, full=False, worst=0):
    lines = []
    for oi, o in enumerate(project.references):
        f = n = 0
        grp, gt, key, kt = (collections.Counter() for _ in range(4))
        for (i, sid), rows in sorted(res.items()):
            if i != oi:
                continue
            for k, kk, va, vb, ok in rows:
                n += 1
                f += not ok
                gt[group_of(sid)] += 1
                grp[group_of(sid)] += not ok
                kt[kk] += 1
                key[kk] += not ok
        if not n:
            continue
        lines.append(f"{o['name']} {f}/{n} {100 * f / n:.1f}%")
        if full:
            lines += [f"  {g:28s} {grp[g]:6d}/{gt[g]:6d}" for g in sorted(gt)]
            lines += [f"  {k:28s} {key[k]:6d}/{kt[k]:6d}" for k in sorted(kt)]
    if worst:
        th, bad = project.thresholds, []
        for (oi, sid), rows in res.items():
            for k, kk, va, vb, ok in rows:
                if not ok:
                    t = th[kk]
                    lim = max(t["limit"] * abs(va), t.get("min", 0)) if t["kind"] == "rel" else t["limit"]
                    bad.append((float("inf") if vb is None else abs(vb - va) / lim, sid, k, va, vb))
        bad.sort(key=lambda b: -b[0])
        lines.append(f"worst {min(worst, len(bad))} (diff / limit, setting, metric, reference, model):")
        lines += [f"  {x:7.1f}  {sid}  {k}  {va}  {vb}" for x, sid, k, va, vb in bad[:worst]]
    return "\n".join(lines)


def load_values(project, path=None, only=None):
    values = {p["name"]: float(p["start"]) for p in project.params}
    if path:
        got = json.load(open(path))
        got = got.get("params", got)
        unknown = set(got) - set(values)
        if unknown:
            raise SystemExit(f"{path}: not in params of the project: {sorted(unknown)}")
        values.update({k: float(v) for k, v in got.items()})
    names = [p["name"] for p in project.params]
    if only:
        miss = [x for x in only if x not in names]
        if miss:
            raise SystemExit(f"--only names unknown params: {miss}")
        names = [x for x in names if x in only]
    return values, names


def nelder_mead(f, x0, evals, step=0.1, log=lambda s: None):
    """Minimise f on the unit cube (coordinates clipped to 0..1)."""
    n = len(x0)
    clip = lambda x: np.clip(x, 0.0, 1.0)
    pts = [clip(np.asarray(x0, float))]
    for i in range(n):
        p = pts[0].copy()
        p[i] = p[i] + step if p[i] + step <= 1 else p[i] - step
        pts.append(p)
    vals = [f(p) for p in pts]
    used = len(pts)
    while used < evals:
        order = np.argsort(vals)
        pts, vals = [pts[i] for i in order], [vals[i] for i in order]
        if max(np.max(np.abs(p - pts[0])) for p in pts[1:]) < 1e-4:
            log("simplex converged")
            break
        c = np.mean(pts[:-1], axis=0)
        xr = clip(c + (c - pts[-1]))
        fr = f(xr)
        used += 1
        if fr < vals[0]:
            xe = clip(c + 2 * (c - pts[-1]))
            fe = f(xe)
            used += 1
            pts[-1], vals[-1] = (xe, fe) if fe < fr else (xr, fr)
        elif fr < vals[-2]:
            pts[-1], vals[-1] = xr, fr
        else:
            xc = clip(c + 0.5 * (pts[-1] - c))
            fc = f(xc)
            used += 1
            if fc < vals[-1]:
                pts[-1], vals[-1] = xc, fc
            else:
                for i in range(1, len(pts)):
                    pts[i] = clip(pts[0] + 0.5 * (pts[i] - pts[0]))
                    vals[i] = f(pts[i])
                    used += 1
    i = int(np.argmin(vals))
    return pts[i], vals[i]


def fit(project, ev, values, names, pattern, evals, out, log, step=0.1):
    spec = {p["name"]: p for p in project.params}
    lo = np.array([float(spec[n]["min"]) for n in names])
    hi = np.array([float(spec[n]["max"]) for n in names])
    for n in names:
        if not spec[n]["min"] <= values[n] <= spec[n]["max"]:
            raise SystemExit(f"{n}={values[n]} outside {spec[n]['min']}..{spec[n]['max']}")
    best = {"cost": math.inf, "values": dict(values), "fails": None}
    count = [0]

    def f(u):
        v = dict(values)
        v.update({n: float(lo[i] + u[i] * (hi[i] - lo[i])) for i, n in enumerate(names)})
        res = ev.run(v, pattern)
        rows = [r for rs in res.values() for r in rs]
        c = cost_of(project, rows)
        count[0] += 1
        if c < best["cost"]:
            fails = sum(not r[4] for r in rows)
            best.update(cost=c, values=v, fails=fails)
            log(f"[{count[0]}] cost {c:.1f}, failed {fails}/{len(rows)}: "
                + ", ".join(f"{n}={fmt(v[n])}" for n in names))
            if out:
                json.dump({"cost": round(c, 3), "failed": fails, "checks": len(rows), "settings": pattern or "*",
                           "params": {k: float(fmt(x)) for k, x in v.items()}}, open(out, "w"), indent=1)
        return c

    u0 = [(values[n] - lo[i]) / (hi[i] - lo[i]) if hi[i] > lo[i] else 0.0 for i, n in enumerate(names)]
    nelder_mead(f, u0, evals, step=step, log=log)
    return best


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for c in ("check", "fit"):
        p = sub.add_parser(c)
        p.add_argument("project")
        p.add_argument("--params", help="JSON with values of params (a fit result or {name: value})")
        p.add_argument("--settings", help="only the settings whose id matches this glob")
        p.add_argument("--strict", action="store_true", help="thresholds of measure_effect, not of the project")
        p.add_argument("--jobs", type=int)
        if c == "check":
            p.add_argument("--full", action="store_true", help="per group and per threshold key")
            p.add_argument("--worst", type=int, default=0, help="list the N largest failures")
            p.add_argument("--json", help="write all rows here")
        else:
            p.add_argument("--only", help="fit only these params (comma list), the rest stays")
            p.add_argument("--evals", type=int, default=200, help="at most N evaluations of all settings")
            p.add_argument("--out", help="best params as JSON (written after every improvement)")
            p.add_argument("--step", type=float, default=0.1,
                           help="first step per param as part of its range (smaller: fine search near a fit)")
    args = ap.parse_args()
    project = Project(args.project, args.strict)
    only = args.only.split(",") if getattr(args, "only", None) else None
    values, names = load_values(project, args.params, only)
    ev = Evaluator(project, args.jobs)
    try:
        if args.cmd == "check":
            res = ev.run(values, args.settings)
            print(summary(project, res, args.full, args.worst))
            if args.json:
                json.dump([{"reference": project.references[oi]["name"], "setting": sid, "metric": k, "key": kk,
                            "a": va, "b": vb, "ok": bool(ok)} for (oi, sid), rows in sorted(res.items())
                           for k, kk, va, vb, ok in rows], open(args.json, "w"), indent=0)
        else:
            if not names:
                raise SystemExit("no params to fit")
            best = fit(project, ev, values, names, args.settings, args.evals, args.out,
                       lambda s: print(s, flush=True), args.step)
            print(f"best: cost {best['cost']:.1f}, failed {best['fails']}; "
                  + ", ".join(f"{n}={fmt(best['values'][n])}" for n in names))
    except RuntimeError as e:
        raise SystemExit(str(e))
    finally:
        ev.close()


if __name__ == "__main__":
    main()
