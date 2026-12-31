# A new built-in plugin runs its own tests and those of the shared lists

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-27
- **Supersedes in part:** [2026-12-14 Which tests a change affects](2026-12-14-tests-mapped-to-source-files.md)
  — a new profile and a changed guide no longer select everything that uses
  profiles or walks guides

## Context

A pull request that only adds a built-in effect selected 69 tests, 35 to
66 min per run. Each merge of another new plugin into `main` started nearly
the same selection again, so the rule for merges
([2026-12-25](2026-12-25-tests-after-merging-main.md)) saved little. Causes:

- The measured profile and the note of the plugin counted like a change of the
  code that reads profiles: about 50 tests.
- A new guide walked all guides and places in the browser.
- The settings the plugin adds to `tools/profile_plugin.py` counted like a
  change of the tool: 11 tests.

## Decision

- **A new profile or note of a built-in plugin** (`builtin-<type>.json`,
  `notes/builtin-<type>.md`, target `plugin` in `tests/test_map.txt`) selects
  the tests of that plugin and `PLUGIN_LIST_TESTS`. unidaw reads both files
  only by the type of the plugin at hand, so a test that never loads the new
  plugin cannot see them.
- `PLUGIN_LIST_TESTS` also has the tests that read these files for all
  plugins: `plugin_info_flow`, `profile_same_name_flow`, `catalog_paths_flow`,
  `builtin_views_flow`, `export_public_flow`.
- Added entries in `CONTEXTS` of `tools/profile_plugin.py` count as
  registering the plugin.
- **As before** for everything else: a changed or deleted profile, a catalog
  of presets or sounds, `PluginProfiles.cpp`, any other line of these files.
- **A new or changed guide walks only this guide**, desktop and phone size:
  the selection says `guides_all_flow:<guide>`. A change of the Flow UI, of
  the test (also `GUIDE_WALK`) or a deleted guide walks all of them.
- `<test>:<part>` is an entry of its own in the notes about green runs. The
  whole test covers its parts; a part never covers the whole test or another
  part. The second run of red tests walks the same guides again.
- The nightly full run is unchanged: every test, every guide.

## Measured

Three merged pull requests that each add one effect: 69 → 22 tests each.
The new selection of one of them ran in 10 min 19 s, a full build of the
daemon included; runs with 69 tests on the same day took 35 to 66 min.

## Consequences

- After a merge of `main` that only brings a new plugin, the tests of that
  plugin, the lists and its guide run.
- More faults show up only at night: a new plugin that breaks a test which
  neither names it nor reads the lists.
- The plugin needs its line in `tests/test_map.txt` and the usual form of the
  registering lines; otherwise the wide selection stays.
- Checked in `test_map_flow` and `tests/check_hooks.sh`.
