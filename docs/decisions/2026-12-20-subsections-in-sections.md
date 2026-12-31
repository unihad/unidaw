# Subsections: named ranges inside a section, up to 3 levels

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-20

## Context

A section (Verse, Chorus) is often too coarse to say which part of the
song is meant — "the fill at the end of the second half of the verse". The
user wants to split a section into finer named parts, and the agent should
name and highlight such a part as precisely as a section. Sections carry
tempo, time signature and the time ranges that every section op cuts,
moves and copies; nesting sections themselves would touch all of that.

## Decision

- A **subsection** is a named time range inside one section, stored in the
  edit next to markers and song marks (`DAWDSUBSECTIONS`), so it is per
  node and comes back with undo. It carries no tempo, time signature or
  colour of its own; the section stays the unit of the song structure.
- Subsections nest **up to 3 levels below the section**: a subsection
  inside another one is one level deeper. The level follows from the
  containment and is never stored — two subsections lie either beside each
  other or one inside the other; a partial overlap is refused, so is a
  fourth level. Equal ranges: the older one is the outer one.
- The **name is the address**, unique among sections and subsections. The
  ops that take a range by section name (`loop`, `render`, the analysis
  ops, `addSongMark`/`updateSongMark`) also take a subsection name. Ops
  that change the structure or place material in a section (`addClip`,
  `addMidiClip`, `moveSection` …) stay section-only.
- Section edits take subsections along like song marks: inserting time
  shifts them (one over the spot grows), removing time shortens them or
  removes the ones inside, moving a section moves them with it, copying a
  section copies them with a suffix ("Fill" → "Fill 2").
- Ops `addSubsection` / `updateSubsection` (collect, coalesced per name)
  and `deleteSubsection` (process, the inner ones move up a level) — node
  actions like the markers. Deleting a subsection never deletes material.
- Flow UI: a row "Subsections" under the sections with one strip per level
  (24 px bands), `+ Sub` makes the ruler selection a subsection, a click
  selects and loops it, a double-click renames or deletes it. Guides and
  the agent highlight one with the place `section {section}` or the
  selector `.subsec[data-name="…"]`.

## Consequences

- Tempo changes of a section keep the subsections at their seconds, like
  song marks and markers; they do not follow bars.
- A section renamed to a subsection's name is refused ("a subsection has
  that name"), and the other way round.
