# Which tests a change affects: derived from the code, a small rule file for the rest

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-14
- **Superseded in part by:** [2026-12-24 The full suite runs only at night](2026-12-24-full-suite-only-at-night.md)
  — a `full` file selects no tests —,
  [2026-12-24 A change behind a widely used op](2026-12-24-smaller-selection-for-wide-ops.md)
  — of an op many tests name only the tests about it count —, and
  [2026-12-27 A new built-in plugin](2026-12-27-new-plugin-selects-its-own-tests.md)
  — a new profile and a changed guide select less
- **Builds on:** [2026-12-05 Targeted tests on a commit in a branch](2026-12-05-targeted-tests-on-commit-full-suite-before-push.md)
  (the hooks keep their behaviour; they can use the tool in a later step —
  the pre-commit hook does since the addendum below)

## Context

The suite has 340 tests and runs about 22 min. To run only the tests a
change affects, a tool needs to know which tests belong to which file:
`dawd/source`, the Flow UI, the test projects and guides, `mcp`, `tools`.
Until now the commit hook knew only the changed lines of
`tests/run_tests.py` itself.

Two ways were possible: a hand-written map (glob → test names) for every
file, or a map derived from the code. A hand-written map for about 120
source files and 340 tests goes stale with every new op and every new
test, and nobody notices when it does.

## Decision

- **`tools/affected_tests.py`**: changed files in (arguments, or
  `--base <ref>` = the change of the branch since the merge base), one line
  for `UNIDAW_TESTS` out — test names in suite order, or `full`.
  `--explain` shows rule and tests per file, `--check` checks the map.
- **Derived where the code says it** (no line to keep up):
  - `code` (dawd/source): the ops whose handler a changed file defines,
    and the ops whose handlers use code of the file — followed through
    calls, types and services of the context (`ctx.library.…`), but not
    through the core files (on `full` lines) and not through
    file-local helpers of other files. The tests are the ones that name
    one of these ops. An op that more than 15 % of the tests use
    (`state`, `treeSeed`, `treeOpen` …) counts only when its own handler
    file changes: every selected test runs it anyway.
  - `mentions`: the tests that name the file (test projects and guides by
    their name, tools by their file name, Python modules by import).
  - `ui`: every browser test (the same rule as `UNIDAW_TESTS=ui`).
  - `touched`: the tests whose lines a change of `tests/run_tests.py`
    touches.
- **`tests/test_map.txt` for the rest** (first matching line wins): the
  core of the daemon, the build and the engine are `full`; files no test
  of the suite covers are `none` (docs, todos, benchmarks, tools run by
  hand, the hooks — `tests/check_hooks.sh` checks them on every run);
  data folders point to the code that reads them (`like:<file>`); files
  the code analysis cannot reach (plugins made by the factory in the core,
  a process of its own) name their tests or a word (`names:Limiter`).
- **Safe default**: a file no line matches, or whose line reaches no test
  without saying `none`, means the full suite.
- **Tests that need the tests before them**: `CHAIN_TESTS` in
  `tests/run_tests.py` (measured: each test of group A alone after
  `health,treeSeed_fields`). The tool adds every test of group A before
  such a test. The base tests `health` and `treeSeed_fields` are always in.
  `GROUP_B`, `ML_TESTS` and `MIDI_TESTS` work as before on the selected
  tests.
- **Check in the suite** (`test_map_flow`): every file of the repo has a
  line that reaches a test or says `none`/`full`, every test is reached by
  at least one file, the names in the map exist; examples of each rule.

## Consequences

- A new op or test needs no line in the map; a new file that no test
  names fails `test_map_flow` until it gets a line.
- The analysis reads C++ by pattern (definitions at indent 4 or 8, Allman
  braces). It can miss a use (a call through a member of a local object, a
  function pointer) or find too many (a name that JUCE also uses). Misses
  are what the regular full runs are for; the selection is for speed, not a
  proof.
- Changes to the core (`Dawd.*`, `OpRegistry.*`, `EngineHelpers.*`,
  `Routing.*`, `Undo.*`, `main.cpp` …) and to the build keep running the
  full suite.

## Addendum 2026-12-14: the pre-commit hook uses the mapping

- **Status:** accepted (with the approval of the PR)
- A commit on a branch also runs the tests `tools/affected_tests.py
  --staged` selects: the staged files against `HEAD`, read from the index
  (a file whose working copy differs is read with `git show :<file>`).
  They come on top of the base tests, the touched lines of
  `tests/run_tests.py`, `UNIDAW_COMMIT_TESTS` and the ML tests
  (`tools/hooks/commit_tests.py`).
- If the mapping answers `full` (a core file, a file without a rule) or
  the tool fails, the commit adds no mapped tests and the hook says so:
  the full suite runs before the push anyway, a commit on a branch stays
  short.
- A commit on `main` and the pre-push hook keep their behaviour.
- Checked in `tests/check_hooks.sh`: a commit of only a mapped source file
  runs exactly its tests plus the base.

## Addendum 2026-12-16: registering a built-in effect is not a core change

- **Status:** accepted (with the approval of the PR)
- A new built-in audio effect adds a line or two to `dawd/CMakeLists.txt`,
  `dawd/source/Dawd.cpp`, `dawd/source/ops/Processing.cpp` and
  `dawd/plugin-profiles/coreset.json`. The first two meant `full`, the other
  two 249 and 53 tests, although no existing code changes.
- New target `plugin`, first on the lines of these four files: if every
  changed line is an added registration line (`REGISTERS` in
  `tools/affected_tests.py`: source file, include, `register<Name>Plugin`,
  entry of class `audioFx` in the list, core set entry) of a plugin that
  `Dawd.cpp` registers, the tests of `dawd/source/<Name>.cpp` count, plus
  the tests that check the whole plugin list (`PLUGIN_LIST_TESTS`).
- Anything else keeps the other targets of the line (`full`, `code` …): a
  removed or changed line, another source file, an include of something that
  is no plugin, an instrument or MIDI effect, a list of files without
  `--base`.
- Measured on the last built-in effect: 15 tests instead of `full` (351);
  on the six before it 15 to 21.
- The ML tests still run with every change of `dawd/CMakeLists.txt` (rule
  of the hooks, unchanged).
- Checked in `test_map_flow`, both ways.
