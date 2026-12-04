# Public state without internal workflows and references

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-03, draft Claude Code
- **Extends:** [2026-11-18 Public state without Git history](2026-11-18-oeffentlicher-stand-ohne-historie.md)

## Context

The export (`tools/export_public.sh`) left out only the todos, the app
profile, the old sales planning and the Diva catalog. The public state
still contained: the agents' working rules, the production of the shorts,
the sample disk of the development machine with the manufacturers'
license clauses, the internal planning, about 60 files with the name of
the maintainer and over 100 references to todos that are not public.

## Decision

1. **Left out of the export completely** (list `EXCLUDE` in the script):
   the agents' working rules (`AGENTS.md`), the sample disk
   (`docs/sample-bibliothek.md`), the decisions on sound analysis per
   manufacturer and on analysis ops on locked samples (they quote
   licenses of the manufacturers), the decision on open source and
   donations, the feature longlist, the shorts with the demo video
   (`docs/shorts.md`, `docs/demo-video.md`, `tools/short/`, decision on
   it). The functions themselves (lock analysis per folder, origin) stay
   in the code and in `ARCHITECTURE.md`. Building and testing is in the
   README.
2. **The remaining files become neutral:** no personal name
   ("decision 2026-10-24", "the maintainer"), no reference to a todo file
   or a todo name (the date or the content instead), no internal tools
   and repos. This applies in the repo itself, not only in the export —
   main and the public state have the same tree.
3. **The script checks it:** a deny list (`tools/export_public.deny`,
   one string per line, not in the export) aborts the export with file
   and line. `export_public_flow` exports the working state, so the suite
   stops every commit that writes something internal into an exported
   file again.

## Consequences

- New decisions carry the status "valid (date)" or "valid (with the
  approval of the PR)", without names (rule also in `README.md` here).
- A new internal file goes into `EXCLUDE`; its decisions are not in the
  list in `README.md`.
- The names of excluded files appear only in `EXCLUDE`, in the export
  test and in the decision on the public state — there on purpose.
