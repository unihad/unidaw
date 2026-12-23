#!/usr/bin/env python3
"""Measure the glide time (features.glideMs) of a preset or sound catalog
again with the current legato_glide (tools/profile_plugin.py).

    tools/remeasure_glide.py dawd/plugin-profiles/lv2-422e5194-sounds.json [--workers 4]

Since 2026-12-17 legato_glide scales the glide time up to the whole note
step like dawd (glideMs = setting with linear portamento); the catalogs
before held the time of the measured middle part. Only entries with a
glideMs are rendered again (the share "glide" did not change with the
method). The new render writes glideMs; if it no longer glides (synths
with random parts), the old value is scaled by the median ratio new/old
of the others. The file is written in place (UNIDAW_PROFILE_OUT: there).
"""
import argparse
import json
import os
import statistics
import sys
import tempfile
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import explore_sounds as es  # noqa: E402
import profile_plugin as pp  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("catalog")
    ap.add_argument("--workers", type=int, default=4)
    args = ap.parse_args()
    cat = json.load(open(args.catalog))
    entries = cat.get("sounds") or cat.get("presets") or []
    todo = [e for e in entries if "glideMs" in e.get("features", {})]
    info = cat["plugin"]
    workdir = tempfile.mkdtemp(prefix="dawd-glide-")
    workers = [es.Worker(tempfile.mkdtemp(prefix="w-", dir=workdir)).setup(info) for _ in range(args.workers)]
    lock, queue, new, failed = threading.Lock(), list(todo), {}, []
    print(f"{info['name']}: {len(todo)} of {len(entries)} entries with glideMs, {args.workers} workers", flush=True)

    def run(w):
        while True:
            with lock:
                if not queue:
                    return
                e = queue.pop()
            base = e["base"] if "base" in e else e
            try:
                w.evaluate(base, dict(e.get("params", {})), dict(e.get("texts", {})))
                x, rate = pp.read_wav(w.out)
                _, ms = pp.legato_glide(x, rate)
            except Exception as ex:   # noqa: BLE001 — one broken entry does not stop the run
                w.base, ms = None, None
                print(f"  failed: {e.get('id') or e.get('name')}: {ex}", flush=True)
            with lock:
                if ms is None:
                    failed.append(e)
                else:
                    new[id(e)] = ms
                done = len(new) + len(failed)
                if done % 100 == 0:
                    print(f"  {done}/{len(todo)}", flush=True)

    threads = [threading.Thread(target=run, args=(w,), daemon=True) for w in workers]
    try:
        for t in threads:
            t.start()
        for t in threads:
            t.join()
    finally:
        for w in workers:
            es.stop_dawd(w.api, w.proc)
    ratios = [new[id(e)] / e["features"]["glideMs"] for e in todo if id(e) in new]
    factor = statistics.median(ratios) if ratios else 1.0
    for e in todo:
        e["features"]["glideMs"] = round(new[id(e)] if id(e) in new else e["features"]["glideMs"] * factor)
    out = os.path.join(pp.OUT, os.path.basename(args.catalog))
    tmp = out + ".tmp"
    with open(tmp, "w") as fh:
        json.dump(cat, fh, indent=1, ensure_ascii=False)
    os.replace(tmp, out)
    print(f"{info['name']}: {len(new)} measured again, {len(failed)} without glide in the new render "
          f"(scaled by the median ratio {factor:.2f}) -> {out}", flush=True)


if __name__ == "__main__":
    main()
