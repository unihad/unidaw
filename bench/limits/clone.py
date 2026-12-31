"""Multiplies a small project: addPlugin gets slower with every module, so a
song with hundreds of them is built once through the API (one strand: all user
tracks of the project with their modules) and copied n times in the project
file, with new ids, buses and module numbers."""
import copy
import glob
import os
import re
import xml.etree.ElementTree as ET

REFS = {"id", "rackType", "src", "dst", "source"}


def edit_file(folder):
    return next(f for f in glob.glob(os.path.join(folder, "node-1.tracktionedit")))


def multiply(folder, n, original):
    """Writes n strands into the closed project; original = text of the file with one."""
    root = ET.fromstring(original.replace("base64:", "base64__"))
    racks = root.find("RACKS")
    tracks = [t for t in root.findall("TRACK")]
    users = [t for t in tracks if t.get("dawdRole") is None]
    modules = [t for t in tracks if t.get("dawdRole") == "module"]
    void = len(users) + 1                      # "track <n>": the silent track behind the user tracks
    rack_list = list(racks)
    ids = [int(e.get("id")) for e in root.iter() if (e.get("id") or "").isdigit()]
    stride = max(ids) + 1
    mods = max([int(m.get("dawdModule")) for m in modules] or [0])
    buses = max([int(e.get("busNum")) for e in root.iter("PLUGIN") if e.get("busNum")] or [0])
    strand_ids = {e.get("id") for part in users + modules + rack_list for e in part.iter() if e.get("id")}
    at = list(root).index(users[0])

    def shifted(part, k):
        c = copy.deepcopy(part)
        for e in c.iter():
            for a in REFS:
                v = e.get(a)
                if v in strand_ids:
                    e.set(a, str(int(v) + k * stride))
            b = e.get("busNum")
            if b and b != "0":
                e.set("busNum", str(int(b) + k * buses))
            if e.get("dawdModule"):
                e.set("dawdModule", str(int(e.get("dawdModule")) + k * mods))
            f = e.get("dawdFaderOf")
            if f:
                e.set("dawdFaderOf", "t" + str(int(f[1:]) + k * len(users)))
            if e.tag == "DEVICE":
                m = re.fullmatch(r"track (\d+)", e.get("name", ""))
                if m:
                    t = int(m.group(1))
                    e.set("name", f"track {n * len(users) + 1}" if t == void else f"track {t + k * len(users)}")
        if part in users and k:
            c.set("name", f"S{k} {part.get('name')}")
        return c

    new_users = [shifted(t, k) for k in range(n) for t in users]
    new_modules = [shifted(t, k) for k in range(n) for t in modules]
    new_racks = [shifted(r, k) for k in range(n) for r in rack_list]
    for t in users + modules:
        root.remove(t)
    for r in rack_list:
        racks.remove(r)
    racks.extend(new_racks)
    for i, t in enumerate(new_users):
        root.insert(at + i, t)
    root.extend(new_modules)
    text = ET.tostring(root, encoding="unicode").replace("base64__", "base64:")
    with open(edit_file(folder), "w", encoding="utf-8") as f:
        f.write('<?xml version="1.0" encoding="UTF-8"?>\n\n' + text)


def grow(inst, n, original=None):
    """Closes the project, writes n strands, opens it. Returns the milliseconds of treeOpen."""
    inst.cmd("treeClose")
    if original is None:
        with open(edit_file(inst.dir), encoding="utf-8") as f:
            original = f.read()
    multiply(inst.dir, n, original)
    ms, _ = inst.timed("treeOpen", dir=inst.dir, timeout=600)
    return ms, original
