# A change behind a widely used op selects only the tests about it

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-24
- **Supersedes in part:** [2026-12-14 Which tests a change affects](2026-12-14-tests-mapped-to-source-files.md)
  — `code` and `lines` no longer select every test that names an op

## Context

Commits and pushes run only the affected tests, but one changed line often
selected most of the suite: up to 403 of about 410 tests. Four causes,
measured on merged changes:

- **Ops most tests only prepare or read with.** `state` is named by 237
  tests, `addClip` by 145, `render` by 139, `addPlugin` by 121. One changed
  field in the reply of `state` selected 234 tests.
- **A new `#include`.** It lies in no function, so the whole file counted
  instead of the changed functions.
- **Code no op reaches** (it runs at the start): the whole file counted, with
  everything behind its functions — 148 tests for one line of
  `installPluginSandbox`.
- **The chain.** `node_save_atomic_flow` brought 171 tests of group A,
  `inputs_flow` 58, although each brings its own song.

## Decision

- **Wide op** = more than 20 tests name it (`WIDE` in
  `tools/affected_tests.py`). Of its tests only these count (`Suite.about`):
  - the tests with the op in their name,
  - the 8 that call it most often and the 8 with the largest share of it in
    their quoted words (`ABOUT`); calls in shared helpers do not count,
  - with changed lines: the tests that name a string of these lines (a field,
    a parameter), unless that string is as widely used itself.
- An op with 20 tests or fewer keeps all of them.
- `#include` lines count like comments: the lines that use the file count.
- Changed code no op reaches selects the tests of the ops that use the file
  directly. If there is none, the whole file counts as before.
- `node_save_atomic_flow` closes the open song first, and `inputs_flow` runs
  alone since it waits for the MIDI port itself: both left `CHAIN_TESTS`.
- `PluginSandbox.cpp` names `plugin_scan_no_sandbox_flow` in
  `tests/test_map.txt`: that test calls only wide ops.

## Measured

The last 20 merged changes with code, selected again with the old and the new
rules:

- The five largest: 403 → 184, 348 → 134, 285 → 127, 170 → 120, 90 → 90.
  The others stay or shrink; none grows.
- The largest one (184) brought a second branch along: ARA editors, with
  changes in clip ops, plugin windows, sandbox and the Flow UI. 89 of its
  tests are the browser tests, which every change of `flow.html` selects.
- In every change with daemon code the rules for the source files still select
  the daemon tests that the change itself edited. Two changes also edited the
  head of the suite, so this could not be checked for them; the tests of their
  new features are selected.
- The thresholds matter little: 12 instead of 20 and 5 instead of 8 change the
  two largest selections by at most 10 tests, apart from the chain.

## Consequences

- More faults show up only in the nightly full run: a break of `state` or
  `render` that only a test about something else notices. This is accepted.
- A new test that calls only wide ops may be reached by no source file;
  `test_map_flow` then asks for a line in `tests/test_map.txt`.
- A change of `flow.html` still selects all browser tests: one file, shared
  styles and functions, no way to tell which test a line belongs to.
- Checked in `test_map_flow`.
