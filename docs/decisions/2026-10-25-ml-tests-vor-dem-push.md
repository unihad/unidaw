# ML separation tests before the push instead of on every commit

- **Status:** accepted
- **Date:** 2026-10-25
- **Superseded in part by:** [2026-12-24 The full suite runs only at night](2026-12-24-full-suite-only-at-night.md)
  — `dawd/CMakeLists.txt` no longer counts as ML code

## Context

First measurement of the duration per test (suite 15.5 min, 182 tests,
commit 5549a37): `classes_flow` 142 s, `stems_flow` 142 s,
`befunde_1e_flow` 35 s — stem separation with large ML models is a good
third of the suite and needs ~10 GB RAM per instance. Most commits change
no ML code.

## Decision

- `tests/run_tests.py`: `ML_TESTS` = stems_flow, classes_flow,
  befunde_1e_flow, split_layer_flow. `DAWD_SKIP_ML=1` leaves them out,
  `DAWD_TESTS=…,ml` selects them.
- pre-commit hook: if the commit changes no ML file
  (`dawd/source/Separation.*`, `dawd/source/ops/Stems.cpp`,
  `dawd/source/ops/Voice.cpp`, `tools/fetch_ml.sh`, `dawd/CMakeLists.txt`),
  the suite runs without the ML tests.
- pre-push hook (new): runs the ML tests before every push; red blocks
  the push.
- Exception (2026-11-09): if all pushed commits only change `todos` and
  `docs`, no suite runs — as with the pre-commit hook
  ([decision](2026-10-25-doku-commits-ohne-suite.md)). For this the hook
  reads per ref the commits between the remote and the local state (stdin
  of the pre-push; new ref: what no remote knows). If the remote state is
  unknown locally, the suite runs.

## Consequences

- A commit without ML code saves ~5 min; a push takes ~5 min longer.
- If a commit only changes the ML tests themselves (in
  `tests/run_tests.py`), they only run before the push.
- The todo commits of the internal planning (`git push origin main`) no
  longer hang on a red suite.
- The hooks are not in the repo (`.git/hooks`). Since 2026-12-05 they are
  (`tools/hooks/`), and a push of a branch other than `main` needs the full
  suite ([decision](2026-12-05-targeted-tests-on-commit-full-suite-before-push.md)).
