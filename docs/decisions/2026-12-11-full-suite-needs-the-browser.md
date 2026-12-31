# A full suite run needs the browser checks of the Flow UI

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-11

## Context

About 37 tests of `tests/run_tests.py` drive the Flow UI in headless
Chromium through playwright — among them the walk through every guide and
every place in desktop and phone size (`guides_all_flow`). Each of them
looked for playwright on `NODE_PATH` and printed "skip Browser" without it.
The pre-push hook and most runs have no `NODE_PATH`: the full suite was
green and stamped (`tools/suite_stamp.sh`) without a single browser check,
so a broken control, guide or highlight reached `main` unnoticed.

## Decision

- playwright is a pinned test dependency of the repo: `tests/package.json`
  and `tests/package-lock.json`, installed into `tests/node_modules`
  (unversioned). `tests/run.sh` puts it on `NODE_PATH` for every run.
- A full run (no `UNIDAW_TESTS`) and a run with `UNIDAW_TESTS=…,ui` call
  `tests/check_browser.sh` before the build: it installs playwright with
  `npm ci` if it is missing or another version, and stops the run if
  headless Chromium does not start. No green full run, no stamp and no
  push of a branch without the browser checks.
- Runs of single tests while developing (`UNIDAW_TESTS=a,b`) still skip
  the browser checks when playwright is missing.
- `UNIDAW_TESTS=ui` runs every browser test: the group is derived from the
  code (tests that look for playwright), so a new browser test is in it
  without a list to keep up.

## Consequences

- A full run needs node and npm; Chromium itself comes from the playwright
  cache (`npx --prefix tests playwright install chromium` once per
  machine).
- The walk through all guides and places and every other UI check runs
  before every push of a branch.
- playwright is only a test tool, not shipped: no entry in
  `THIRD_PARTY_LICENSES.md`.
