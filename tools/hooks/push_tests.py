#!/usr/bin/env python3
"""Tests of a push of a branch (tools/hooks/pre-push).

    push_tests.py <main ref>    e.g. origin/main

Prints the value for UNIDAW_TESTS for the change of the branch: the diff
from the merge base of <main ref> to HEAD (not only the new commits — after
main was merged into the branch, the push tests the change of the pull
request). The tests come from the mapping of source files to tests
(tools/affected_tests.py --base, rules in tests/test_map.txt) plus "ml" if
ML code changed (same list as tools/hooks/commit_tests.py). Prints `full`
if the mapping says so (a central file, a file without a rule) or the tool
fails, the base tests if no test covers the change (tests/run.sh then
still runs its checks of literals, patches and hooks).
(docs/decisions/2026-12-14-push-runs-affected-tests.md)
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True   # no __pycache__ in the tree: the hook compares it with the pushed state
from commit_tests import BASE, ML_FILES  # noqa: E402


def main(ref):
    tool = os.path.join(os.path.dirname(HERE), "affected_tests.py")
    p = subprocess.run([sys.executable, tool, "--base", ref], capture_output=True, text=True)
    out = p.stdout.strip()
    if p.returncode != 0 or not p.stdout.endswith("\n"):
        print(f"push_tests: tools/affected_tests.py failed, full suite: {p.stderr.strip()[-500:]}", file=sys.stderr)
        print("full")
        return
    if out == "full":
        print(out)
        return
    if not out:   # no test covers it: the base tests (tests/run.sh also runs its checks)
        out = ",".join(BASE)
    files = subprocess.run(["git", "diff", "--name-only", f"{ref}...HEAD"], capture_output=True,
                           text=True, check=True).stdout.split()
    if any(ML_FILES.match(f) for f in files):
        out += ",ml"
    print(out)


if __name__ == "__main__":
    main(sys.argv[1])
