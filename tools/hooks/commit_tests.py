#!/usr/bin/env python3
"""Targeted tests of a commit on a branch (tools/hooks/pre-commit).

Prints the list for UNIDAW_TESTS: the base tests, the tests the mapping
of source files to tests selects for the staged change
(tools/affected_tests.py --staged, rules in tests/test_map.txt), every test
in tests/run_tests.py whose code the staged change touches, the names in
UNIDAW_COMMIT_TESTS (comma-separated, set by whoever commits) and "ml" if
ML code changed. Reads only the index (staged state). A change the mapping
answers with `full` (a central file, a file without a rule) adds no mapped
tests: the push of the branch runs the full suite for it anyway.
(docs/decisions/2026-12-05-targeted-tests-on-commit-full-suite-before-push.md,
docs/decisions/2026-12-14-tests-mapped-to-source-files.md)
"""
import os
import re
import subprocess
import sys

BASE = ["health", "treeSeed_fields"]
# same list as before: ML code = the ML separation tests run
# (docs/decisions/2026-10-25-ml-tests-vor-dem-push.md)
ML_FILES = re.compile(r"^(dawd/source/Separation\.(cpp|h)|dawd/source/ops/(Stems|Voice)\.cpp"
                      r"|tools/fetch_ml\.sh|dawd/CMakeLists\.txt)$")
SUITE = "tests/run_tests.py"


def git(*args):
    return subprocess.run(["git", *args], capture_output=True, text=True, check=True).stdout


def touched_tests():
    """Names of the tests whose lines the staged diff of SUITE touches."""
    if not git("diff", "--cached", "--name-only", "--", SUITE).strip():
        return []
    lines = git("show", f":{SUITE}").splitlines()
    # test i covers the lines from its @t("…") to the line before the next one
    starts = [(i + 1, m.group(1)) for i, l in enumerate(lines)
              if (m := re.match(r'@t\("([^"]+)"\)', l))]
    names = []

    def mark(lo, hi):
        for k, (start, name) in enumerate(starts):
            end = starts[k + 1][0] - 1 if k + 1 < len(starts) else len(lines)
            if start <= hi and lo <= end and name not in names:
                names.append(name)

    for m in re.finditer(r"^@@ -\S+ \+(\d+)(?:,(\d+))? @@", git("diff", "--cached", "-U0", "--", SUITE), re.M):
        start, count = int(m.group(1)), int(m.group(2) or 1)
        # count 0 = lines removed after line `start`: mark that spot
        mark(start, start + max(count, 1) - 1)
    return names


def mapped_tests():
    """The tests tools/affected_tests.py selects for the staged change; none
    for `full` or if the tool fails (a note on stderr)."""
    tool = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "affected_tests.py")
    p = subprocess.run([sys.executable, tool, "--staged"], capture_output=True, text=True)
    out = p.stdout.strip()
    if p.returncode != 0:
        print(f"commit_tests: tools/affected_tests.py failed, no mapped tests: {p.stderr.strip()[-500:]}", file=sys.stderr)
        return []
    if out == "full":
        print("commit_tests: the mapping says full suite (central file or no rule) — "
              "no mapped tests, the push of the branch runs the full suite", file=sys.stderr)
        return []
    return out.split(",") if out else []


def main():
    files = git("diff", "--cached", "--name-only").split()
    names = list(BASE)
    extra = [n.strip() for n in os.environ.get("UNIDAW_COMMIT_TESTS", "").split(",")]
    for n in mapped_tests() + touched_tests() + extra:
        if n and n not in names:
            names.append(n)
    if any(ML_FILES.match(f) for f in files):
        names.append("ml")
    print(",".join(names))


if __name__ == "__main__":
    main()
