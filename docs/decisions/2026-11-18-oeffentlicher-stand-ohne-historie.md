# Public state without Git history, without the Diva catalog

- **Status:** accepted — both proposals accepted on 2026-11-18 (question
  "weg": frischer-stand, question "diva": yes).
- **Date:** 2026-11-18, draft by Claude Code

## Context

agent-daw is to become public. The check of the current
state and the history (859 commits) found no credentials
and no large files. But it found material that should not go
outside and is in almost every commit:

- `todos` with internal agent logs, session IDs and private paths. The
  internal planning commits the todos to main all the time.
- Old closed-source planning.
- The preset catalog of Diva (`dawd/plugin-profiles/vst3-357abb5a-presets.json`):
  u-he, commercial, 1,432 presets, 871 of them from third-party banks, with
  names and sound vectors. The license of u-he is not checked.

Freeing the history from this would mean rewriting it across all commits
(`git filter-repo`): main in the internal repo, all worktrees, open branches and
PRs would have to be set up again. AGPLv3 requires the source code, not
the history.

## Decision

1. **Fresh state instead of the whole history.** The working repo stays internal,
   with the full history and the todos. What appears publicly is an export
   of the tree of main without the internal paths; first commit = first
   version, after that one export commit per release. No mirror that
   copies the history of the working repo one to one.
2. **The Diva preset catalog stays out.** The file
   `vst3-357abb5a-presets.json` does not go into the public state.
   The plugins Surge, Dexed, Helm, MDA and sfizz are free; their catalogs
   stay. The profile `vst3-357abb5a.json` (measured parameters, no preset
   names) is not covered by the question. Since 2026-12-25 the
   explored sounds of the same plugin (`vst3-357abb5a-sounds.json`) stay out
   too: they name its presets.

## Alternatives

- **Publish the whole history:** rejected — todos, sales planning and the
  Diva catalog would be in every old commit, and new todos would keep
  coming in via the mirror.
- **Rewrite the history:** rejected — breaks main in the working repo, worktrees
  and open PRs, without the license requiring any of it.

## Consequences

- Implementation (export script, exclusion list, relative paths in
  `dawd/plugin-profiles/`, `play-src.wav` gone, defuse references to
  internal systems). The export
  script puts the tree of main without the internal paths
  as a commit on the local branch `public`, first export without a
  parent; it does not push. Catalogs carry paths relative to the preset
  folder of the plugin.
- The Diva catalog stays usable internally. It is missing in the public
  state; whoever owns Diva can generate the catalog themselves
  (`tools/profile_presets.py`).
