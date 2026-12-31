#!/usr/bin/env python3
"""Tests of a push of a branch (tools/hooks/pre-push) and of a run by hand
(tests/run.sh without UNIDAW_TESTS).

    push_tests.py <main ref>    e.g. origin/main

Prints the value for UNIDAW_TESTS for the change of the branch: the diff
from the merge base of <main ref> to the working tree, with uncommitted and
untracked files. The pre-push hook calls it only if the working tree is the
pushed state, so a run by hand and the push of the same state get the same tests.

- Always: the tests that belong directly to this change
  (tools/affected_tests.py --direct, rules in tests/test_map.txt), and "ml"
  if ML code changed (ML_FILES in tools/hooks/commit_tests.py).
- Of the other tests the change affects at most RANDOM, chosen at random. The
  choice depends only on the state of the code: the same state gets the same
  tests, also if only todos, docs and .md files differ. The ML tests and the
  walk through all guides are too slow for this part. A test that needs others
  before it (CHAIN_TESTS) counts with them.

How many tests that makes, and how many do not run, goes to stderr. Prints
nothing if no test is known to cover the change — a central file, a file
without a rule, a file without tests: then only the build runs, the full
suite runs at night. Exit code not 0 if the tool fails: no pull request
without its tests.
(docs/decisions/2026-12-29-push-runs-direct-and-random-tests.md)
"""
import contextlib
import hashlib
import io
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.dirname(HERE)]
sys.dont_write_bytecode = True   # no __pycache__ in the tree: the hook compares it with the pushed state
import affected_tests as at  # noqa: E402
from commit_tests import ML_FILES, git, merging_main  # noqa: E402

RANDOM = 30   # the most tests of the random part


def state(tree):
    """A hash of the files of the tree whose change needs a test run."""
    files = dict(reversed(e.split("\t", 1)) for e in git("ls-tree", "-r", "-z", tree).split("\0")[:-1])
    needed = subprocess.run(["bash", "-c", f'. "{HERE}/docs_only.sh"; needs_tests'], input="\n".join(files),
                            capture_output=True, text=True, check=True).stdout.splitlines()
    return hashlib.sha256("\n".join(f"{files[p]} {p}" for p in sorted(needed)).encode()).hexdigest()


def draw(mapper, direct, rest, seed):
    """At most RANDOM tests of `rest`, with what they need before them."""
    chosen = set(direct)
    # each test has its own number: one test more in `rest` changes at most one place
    for t in sorted(rest, key=lambda t: hashlib.sha256(f"{seed} {t}".encode()).digest()):
        more = set(mapper.expand(chosen | {t}))
        if len(more - set(direct)) <= RANDOM:
            chosen = more
    return chosen - set(direct)


def main(ref):
    # the working tree as a git tree: a new file has its lines in the diff
    # before it is committed too, so the commit does not change the choice
    tree = subprocess.run(["bash", os.path.join(os.path.dirname(HERE), "suite_stamp.sh"), "tree"],
                          stdout=subprocess.PIPE, text=True, check=True).stdout.strip()
    # while main is merged: the change of the branch only, as after the merge commit
    start = merging_main(ref) or git("merge-base", ref, "HEAD").strip()
    files = git("diff", "--name-only", "-z", start, tree).split("\0")[:-1]
    base = f"{at.WORK}{start} {tree}"
    at.UNTRACKED[:] = git("ls-files", "--others", "--exclude-standard", "-z").split("\0")[:-1]
    mapper = at.Mapper()
    whole = mapper.affected(files, base)   # says on stderr which files select no tests
    mapper.direct = True
    with contextlib.redirect_stderr(io.StringIO()):
        direct = mapper.affected(files, base)
    ml = any(ML_FILES.match(f) for f in files)
    if whole or ml:
        direct = set(mapper.expand(direct))
    slow = {at.GUIDES_TEST, *mapper.suite.lists.get("ML_TESTS", ())}
    random = draw(mapper, direct, whole - direct - slow, state(tree))
    tests = mapper.ordered(direct | random)
    left = whole - direct - random
    if ml:
        tests.append("ml")   # all of them
        left -= set(mapper.suite.lists.get("ML_TESTS", ()))
    if tests:
        print(f"push_tests: {len(tests) - len(random)} direct tests, {len(random)} random ones; "
              f"{len(left)} more affected tests do not run, only the nightly run has them", file=sys.stderr)
    print(",".join(tests))


if __name__ == "__main__":
    main(sys.argv[1])
