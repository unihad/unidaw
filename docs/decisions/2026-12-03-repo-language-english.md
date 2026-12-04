# The repo language is English

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-03, draft Claude Code
- **Supersedes:** the earlier convention "docs and code comments in German"

## Context

The public repo `github.com/unihad/unidaw` (built by
`tools/export_public.sh`) still contained German text: about 40 of 200
Markdown files (`ARCHITECTURE.md`, `docs/`, also `docs/decisions/`) and
German code comments. The user-facing parts (UI, API answers,
`README.md`, `CONTRIBUTING.md`, `SECURITY.md`) were already English.
Outside readers of the public repo cannot read the German parts.

## Decision

From now on the whole repo is English: all Markdown files and all code
comments. This includes `ARCHITECTURE.md`, `docs/`, the internal
instruction files for agents and new decisions in `docs/decisions/`.

- Existing German docs and comments were translated without changing
  their content.
- File names stay as they are, also German ones (e.g.
  `docs/lizenzen-agpl.md`, older decision files): renaming would break
  links from internal notes and logs. New files get English names.
- Internal planning notes that are not part of the public state keep
  their language.
- String literals in code and scripts (log and error output of dev tools,
  test messages) were not part of this translation; changing them changes
  behaviour. New ones are written in English.

## Consequences

- Agents write docs, comments and decisions in English.
- `README.md` no longer says that the developer docs are German.
- The next export (`tools/export_public.sh`) needs a new push to GitHub.
