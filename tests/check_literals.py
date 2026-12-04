#!/usr/bin/env python3
"""Finds C++ string literals with non-ASCII characters (e.g. "—", umlauts)
that are not inside juce::String::fromUTF8 (...). JUCE does not read const char*
as UTF-8 — such texts arrive garbled in the API answers
("â\\x80\\x94"). Runs in tests/run.sh before the build; exit 1 on hits."""
import pathlib
import re
import sys

fix = "--fix" in sys.argv   # wrap hits right away in fromUTF8 (...)

root = pathlib.Path(__file__).resolve().parent.parent / "dawd" / "source"
literal = re.compile(r'"(?:[^"\\]|\\.)*"')
bad = []
for path in sorted(root.rglob("*.cpp")) + sorted(root.rglob("*.h")):
    if fix:
        lines = path.read_text(encoding="utf-8").split("\n")
        wrap = re.compile(r'(?<!fromUTF8 \()("(?:[^"\\]|\\.)*[^\x00-\x7f](?:[^"\\]|\\.)*")')
        new = [l if l.lstrip().startswith("//") else wrap.sub(r"juce::String::fromUTF8 (\1)", l) for l in lines]
        if new != lines:
            path.write_text("\n".join(new), encoding="utf-8")
            print("fixed", path.relative_to(root.parent.parent))
    for no, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        code = line.split("//")[0] if not line.lstrip().startswith("//") else ""
        for m in literal.finditer(code):
            if any(ord(ch) > 127 for ch in m.group(0)):
                before = code[:m.start()].rstrip()
                if not before.endswith("fromUTF8 ("):
                    bad.append(f"{path.relative_to(root.parent.parent)}:{no}: {m.group(0)[:70]}")
if bad:
    print("Nicht-ASCII-Literale ohne juce::String::fromUTF8 (kommen als Zeichensalat an):")
    print("\n".join("  " + b for b in bad))
    sys.exit(1)
