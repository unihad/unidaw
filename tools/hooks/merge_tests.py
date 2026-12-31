#!/usr/bin/env python3
"""Smaller test selection after a merge of main into a branch
(tools/hooks/pre-commit, tools/hooks/pre-push, tests/run.sh).

    merge_tests.py <main ref> <tests>            the working tree; <tests> is the choice
                                                 of push_tests.py and gets no other
                                                 tests: only those that are still green
                                                 after the merge fall out
    merge_tests.py <main ref> <tests> --staged   the index (a merge commit: the
                                                 hook runs its own small selection
                                                 and takes only the second line)

<tests>: the selection without this rule (value of UNIDAW_TESTS, may be
empty). Prints two lines: the selection to run, and the tests that are green
for this state too once it is green (may be empty).

If the state of the branch before a merge of main was noted as green
(tools/suite_stamp.sh), the tests of the branch that were green then stay green,
unless something new since that state affects them: what main brought, or what
was changed by hand while merging or later. They fall out of <tests>. Nothing is
added: neither tests of what main brought alone nor tests of the branch that were
not chosen before. The second line has the ones that stay green, and those the
selection runs again (docs/decisions/2026-12-27-hooks-run-only-the-missing-tests.md).
A merge of anything but main does not count, nor does the state before it if a
file changed by hand since then could affect any test (`full` in
tests/test_map.txt). (docs/decisions/2026-12-25-tests-after-merging-main.md,
docs/decisions/2026-12-29-push-runs-direct-and-random-tests.md)
"""
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True   # no __pycache__ in the tree: the hook compares it with the pushed state
from commit_tests import ML_FILES, git  # noqa: E402


def names(value):
    return {n.strip() for n in value.split(",")} - {"", "none"}


def without(tests, have):
    """The tests that `have` does not cover; a whole test covers its parts
    (guides_all_flow covers guides_all_flow:<guide>)."""
    return {t for t in tests if t not in have and t.split(":", 1)[0] not in have}


def still_green(tests, green, new, ran):
    """The ones of `tests` that were green before and are for this state too
    once `ran` is green: nothing in `new` touches them, or `ran` has it."""
    def touches(n, t):   # the same test, or one of the two is the whole of the other's part
        return n == t or n == t.split(":", 1)[0] or t == n.split(":", 1)[0]
    return {t for t in tests if ("full" in green or not without({t}, green))
            and not without({n for n in new if touches(n, t)}, ran)}


def affected(*args):
    """(tests, files that could affect any test and so select none)"""
    p = subprocess.run([sys.executable, os.path.join(TOOLS, "affected_tests.py"), *args],
                       capture_output=True, text=True, check=True)
    return names(p.stdout), set(re.findall(r"no tests for (.*), only the nightly", p.stderr))


def after_merge(main_ref, today, staged):
    """(selection, tests green too after it) or None."""
    def in_main(commit):
        return subprocess.run(["git", "merge-base", "--is-ancestor", commit, main_ref]).returncode == 0

    merging = subprocess.run(["git", "rev-parse", "-q", "--verify", "MERGE_HEAD"],
                             capture_output=True, text=True).stdout.strip()
    if merging and not in_main(merging) or staged and not merging:
        return None
    # the states before a merge of main, the newest first
    before = ["HEAD"] if merging else []
    base = merging or git("merge-base", main_ref, "HEAD").strip()
    for line in git("rev-list", "--first-parent", "--merges", "--parents", f"{base}..HEAD").splitlines():
        _, first, *others = line.split()
        if all(in_main(c) for c in others):
            before.append(first)

    def files(since):
        out = git("diff", *(["--cached"] if staged else []), "--name-only", "-z", since)
        if not staged:
            out += git("ls-files", "--others", "--exclude-standard", "-z")
        return set(out.split("\0")) - {""}

    def by_hand(commit):
        """The files that differ from what git makes of the commit and main:
        solved conflicts and changes after the merge."""
        p = subprocess.run(["git", "merge-tree", "--write-tree", commit, base], capture_output=True, text=True)
        if p.returncode not in (0, 1):   # 1: with conflicts
            p.check_returncode()
        return files(p.stdout.split("\n", 1)[0])

    def change(since):
        """The tests for what is new since a commit, with "ml" for ML code."""
        changed = files(since)
        if subprocess.run(["bash", "-c", f'. "{HERE}/docs_only.sh"; docs_only'], text=True,
                          input="\n".join(changed)).returncode == 0:
            return set(), set()   # nothing that needs a test run
        tests, unknown = affected("--staged" if staged else "--since", since)
        if any(ML_FILES.match(f) for f in changed):
            tests.add("ml")
        return tests, unknown

    branch = None
    states = []   # (green tests, tests for what is new since then) per green state before
    for commit in before:
        tree = git("rev-parse", commit + "^{tree}").strip()
        p = subprocess.run(["bash", os.path.join(TOOLS, "suite_stamp.sh"), "green", tree],
                           capture_output=True, text=True)
        if p.returncode != 0:
            continue   # not noted as green
        green = names(p.stdout)
        if branch is None:
            branch, _ = change(base)
        new, unknown = change(commit)
        if unknown & by_hand(commit):
            continue
        states.append((green, new))
    if not states:
        return None
    best = names(today)
    if not staged:   # the commit runs its own small selection
        best -= set().union(*[still_green(branch, green, new, set()) for green, new in states])
        if best - {"ml"}:   # what a test needs before it
            best = affected("--tests", ",".join(best - {"ml"}))[0] | (best & {"ml"})
        if len(best) >= len(names(today)):
            best = names(today)
    return best, set().union(*[still_green(branch, green, new, best) for green, new in states])


def main(main_ref, today, *flags):
    try:
        found = after_merge(main_ref, today, "--staged" in flags)
    except Exception as e:   # whatever it is: the caller needs the two lines
        print(f"merge_tests: failed, the selection stays: {e} {getattr(e, 'stderr', '') or ''}", file=sys.stderr)
        found = None
    smaller = found and len(found[0]) < len(names(today))
    if smaller:
        print(f"merge_tests: main was merged into a green state, {len(found[0])} instead of "
              f"{len(names(today))} tests", file=sys.stderr)
    print(",".join(sorted(found[0])) if smaller else today)
    print(",".join(sorted(found[1])) if found else "")


if __name__ == "__main__":
    main(*sys.argv[1:])
