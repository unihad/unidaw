# At a limit of the engine an op is an error and changes nothing

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-28

## Context

The Tracktion Engine limits a song: 1,500 clips per track, 400 tracks, 16
plugins per track, 5 per clip. At a limit it leaves the clip or plugin out and
goes on. unidaw answered `ok: true`, and the material was missing: clip 1,501
of a track, and the 14th send of a track (every send is a plugin on it).

## Decision

- **An op that hits a limit is an error** that names the limit, and the song
  stays as it was before the op — also when a part of it would have fit
  (several copies, a section, a track preset). One place checks this for all
  ops: `executeOp`.
- **Sends: the limit goes up** (`maxPluginsOnTrack` 16 → 1000). A track has at
  most one send per target and the 400 tracks bound the targets, so it is
  never reached.
- **Clips stay at 1,500 per track and tracks at 400.** Songs get slow long
  before 400 tracks (`docs/limits.md`), and 1,500 clips on one track are a
  clip every 0.16 s in a song of 4 minutes; another track has room again.
- **Plugins on a clip: 5**, as the engine means it. Until now it refused the
  fifth, because it also counts the list of a clip as a master list (limit 4).
  The error names the number.

## Consequences

- A recording checks the room for its lanes before it starts.
- Where a refused op had already changed something, the song is loaded again,
  which stops playback.
