#!/usr/bin/env python3
"""Measure every entry of a preset or sound catalog again.

    tools/remeasure_catalog.py dawd/plugin-profiles/vst3-d7709eec-sounds.json [--workers 4]

Every entry is loaded the way loadPreset loads it for the user, without
leftovers of the entry before (profile_presets.load_clean), and rendered. If
that render sounds like the stored one (loudness within 1 LU, CLAP similarity
from 0.95 — two renders of the same sound are 0.96-0.99 similar), the entry is
confirmed and keeps its values. Otherwise it is rendered again and measured:
features, words, class, CLAP vector. Id, base and parameters stay.
Needed when a catalog no longer matches what its entries sound like — until
2026-12-22 the sound catalogs held values of the previous sound's Cutoff
(Dexed) and of effect types loadPreset {sound} does not set (Surge XT).

Sounds (-sounds.json) that are silent or below -45 LUFS are dropped, like
tools/explore_sounds.py rejects them. An entry that fails keeps its values.
The file is written in place at the end (UNIDAW_PROFILE_OUT: there). Until then
every result goes to <catalog>.partial.jsonl next to it; a run that was
stopped continues there.
"""
import argparse
import json
import os
import statistics
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import explore_sounds as es  # noqa: E402
import profile_plugin as pp  # noqa: E402
import profile_presets as ppr  # noqa: E402


def measure(w, e):
    """(features, clap, sound) of one entry on worker w, None if the stored
    values still fit."""
    if "base" in e:
        w.load(e["base"], e["params"])
    else:
        r = ppr.load_clean(w.api, w.pid, w.state, **es.where(e))
        if not r.get("ok"):
            raise RuntimeError(r.get("error"))
    m, clap, _ = w.render()
    old = e["features"]
    if (clap and e.get("clap") and not m["silent"] and abs(m["lufs"] - (old.get("lufs") or -70)) <= 1
            and es.cos(es.decode(clap), es.decode(e["clap"])) >= 0.95):
        return None
    # the first render can hold the previous sound, see explore_sounds.Worker.evaluate
    m, clap, sound = w.render()
    return (ppr.features_of(m) if m["silent"] else w.voice(m)), clap, sound


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("catalog")
    ap.add_argument("--workers", type=int, default=4)
    ap.add_argument("--limit", type=int, help="only the first n entries (trial run)")
    args = ap.parse_args()
    cat = json.load(open(args.catalog))
    kind = "sounds" if "sounds" in cat else "presets"
    entries, info = cat[kind], cat["plugin"]
    out = os.path.join(pp.OUT, os.path.basename(args.catalog))
    partial = out + ".partial.jsonl"
    new, confirmed, failed = {}, [], []
    done = set()
    if os.path.exists(partial):
        lines = [x for x in open(partial) if x.endswith("\n")]   # not one cut off by the stop
        with open(partial, "w") as fh:
            fh.writelines(lines)
        for i, got in map(json.loads, lines):
            done.add(i)
            if got is None:
                confirmed.append(entries[i])
            else:
                new[id(entries[i])] = got
    todo = [(i, e) for i, e in enumerate(entries[:args.limit]) if i not in done]
    workdir = tempfile.mkdtemp(prefix="dawd-remeasure-")
    with ThreadPoolExecutor(args.workers) as pool:   # each one waits for its plugin scan
        workers = list(pool.map(lambda _: es.Worker(tempfile.mkdtemp(prefix="w-", dir=workdir)).setup(info), range(args.workers)))
    lock, queue = threading.Lock(), list(reversed(todo))
    print(f"{info['name']}: {len(todo)} of {len(entries)} {kind}, {args.workers} workers", flush=True)

    def run(w):
        while True:
            with lock:
                if not queue:
                    return
                i, e = queue.pop()
            try:
                got = measure(w, e)
            except Exception as ex:   # noqa: BLE001 — one broken entry does not stop the run
                if w.proc.poll() is not None:   # the instance is gone: the others take over
                    with lock:
                        queue.append((i, e))
                    print(f"  a worker died: {ex}", flush=True)
                    return
                got = ex
                print(f"  failed: {e.get('id') or e.get('name')}: {ex}", flush=True)
            with lock:
                if isinstance(got, Exception):
                    failed.append(e)
                else:
                    if got is None:
                        confirmed.append(e)
                    else:
                        new[id(e)] = got
                    with open(partial, "a") as fh:
                        fh.write(json.dumps([i, got]) + "\n")
                n = len(new) + len(confirmed) + len(failed)
                if n % 100 == 0:
                    print(f"  {n}/{len(entries)}, {len(new)} changed", flush=True)

    threads = [threading.Thread(target=run, args=(w,), daemon=True) for w in workers]
    try:
        for t in threads:
            t.start()
        for t in threads:
            t.join()
    finally:
        for w in workers:
            w.close()

    named = es.named_presets(json.load(open(args.catalog.replace("-sounds.json", "-presets.json")))) if kind == "sounds" else []
    kept, dropped, moved = [], 0, []
    for e in entries:
        if id(e) not in new:
            e.pop("texts", None)   # loadPreset {sound} never set them
            kept.append(e)
            continue
        f, clap, sound = new[id(e)]
        if kind == "sounds" and (es.too_quiet(f) or not clap):
            dropped += 1
            continue
        moved.append(abs((f["lufs"] or -70) - (e["features"].get("lufs") or -70)))
        e.pop("texts", None)   # loadPreset {sound} never set them
        for k, v in (("clap", clap), ("sound", sound)):
            e.pop(k, None)
            if v:
                e[k] = v
        e["features"], e["words"], e["phrase"] = f, ppr.words_for(f), ppr.PHRASE
        if kind == "sounds":
            e["class"], e["classFrom"] = es.class_of(f, es.decode(clap), named)
            e["name"] = es.sound_name(e["words"], e["class"], e["base"])
        else:
            e["class"], e["classFrom"] = ppr.classify(e["category"], e["name"], f)
        kept.append(e)
    cat[kind] = kept
    with open(out + ".tmp", "w") as fh:
        json.dump(cat, fh, indent=1, ensure_ascii=False)
    os.replace(out + ".tmp", out)
    if os.path.exists(partial):
        os.remove(partial)
    print(f"{info['name']}: {len(confirmed)} confirmed, {len(moved)} measured again, {len(failed)} failed, "
          f"{dropped} silent or quiet ones dropped, "
          f"loudness moved by {statistics.median(moved or [0]):.1f} LU (median), more than 3 LU: "
          f"{sum(d > 3 for d in moved)} -> {out}", flush=True)


if __name__ == "__main__":
    main()
