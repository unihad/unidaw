#!/usr/bin/env python3
"""Targeted tests of a commit (tools/hooks/pre-commit).

Prints the list for UNIDAW_TESTS: the tests that belong directly to the
staged change (tools/affected_tests.py --direct --staged, rules in
tests/test_map.txt), every test in tests/run_tests.py whose code the staged
change touches and the names in UNIDAW_COMMIT_TESTS (comma-separated, set by
whoever commits) — with the base tests in front. Prints nothing if none of
these selects a test. Reads only the index (staged state). The push
adds random ones of the other affected tests, and the ML tests with ML code
(push_tests.py).

While main is merged, the staged change is what was done by hand: the
difference to what git makes of the two sides, i.e. solved conflicts. What
main brought was tested there; what it does to the branch, the push tests.
(docs/decisions/2026-12-27-small-commit-selection-before-pull-request.md,
docs/decisions/2026-12-14-tests-mapped-to-source-files.md)
"""
import os
import re
import subprocess
import sys

BASE = ["health", "treeSeed_fields"]
# ML code = the ML separation tests run before the pull request (push_tests.py)
# (docs/decisions/2026-10-25-ml-tests-vor-dem-push.md); not dawd/CMakeLists.txt,
# a central file selects no tests
ML_FILES = re.compile(r"^(dawd/source/Separation\.(cpp|h)|dawd/source/ops/(Stems|Voice)\.cpp"
                      r"|tools/fetch_ml\.sh)$")
SUITE = "tests/run_tests.py"


def git(*args):
    return subprocess.run(["git", *args], capture_output=True, text=True, check=True).stdout


def merging_main(ref):
    """The commit of main (`ref`) that is being merged right now; "" without a
    merge, for a merge of another branch, or without `ref`."""
    merging = subprocess.run(["git", "rev-parse", "-q", "--verify", "MERGE_HEAD"],
                             capture_output=True, text=True).stdout.strip()
    if not merging or subprocess.run(["git", "merge-base", "--is-ancestor", merging, ref],
                                     capture_output=True).returncode != 0:
        return ""
    return merging


def merged_by_git():
    """While main is merged: the tree git makes of both sides, conflicts with
    their markers; else HEAD. A merge of another branch, or no origin/main: HEAD."""
    merging = merging_main("refs/remotes/origin/main")
    if not merging:
        return "HEAD"
    p = subprocess.run(["git", "merge-tree", "--write-tree", "HEAD", merging], capture_output=True, text=True)
    return p.stdout.split("\n", 1)[0] if p.returncode in (0, 1) else "HEAD"   # 1: with conflicts


def touched_tests(base):
    """Names of the tests whose lines the staged diff of SUITE touches."""
    if not git("diff", "--cached", "--name-only", base, "--", SUITE).strip():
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

    for m in re.finditer(r"^@@ -\S+ \+(\d+)(?:,(\d+))? @@", git("diff", "--cached", "-U0", base, "--", SUITE), re.M):
        start, count = int(m.group(1)), int(m.group(2) or 1)
        # count 0 = lines removed after line `start`: mark that spot
        mark(start, start + max(count, 1) - 1)
    return names


def mapped_tests(base):
    """The tests that belong directly to the staged change; none
    if the tool fails (a note on stderr)."""
    tool = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "affected_tests.py")
    p = subprocess.run([sys.executable, tool, "--direct", "--staged", base], capture_output=True, text=True)
    out = p.stdout.strip()
    if p.returncode != 0:
        print(f"commit_tests: tools/affected_tests.py failed, no mapped tests: {p.stderr.strip()[-500:]}", file=sys.stderr)
        return []
    sys.stderr.write(p.stderr)   # which files select no tests
    return out.split(",") if out else []


def main():
    base = merged_by_git()
    names = []
    extra = [n.strip() for n in os.environ.get("UNIDAW_COMMIT_TESTS", "").split(",")]
    for n in mapped_tests(base) + touched_tests(base) + extra:
        if n and n not in names:
            names.append(n)
    print(",".join(BASE + [n for n in names if n not in BASE] if names else []))


if __name__ == "__main__":
    main()
