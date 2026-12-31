# Ableton Link: the playback follows the session, the song stays

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-23

## Context

unidaw should play in time with other apps on the network through Ableton
Link. In unidaw the tempo belongs to the sections of a song, and a new
tempo of a section changes the song: MIDI follows, audio clips stay at
their seconds. In Link any app may change the tempo at any time.

License: Link is dual-licensed, GPL-2.0-or-later or proprietary. Taken as
GPLv3, its § 13 allows the combination with AGPLv3 (as for Tracktion
Engine and Rubber Band). The proprietary license is only needed for
closed-source apps. Asio, which Link brings along, is BSL-1.0.

## Decision

- **Ableton Link 4.1.1**, the last stable release (5.0 is a pre-release),
  as GPL code. Fetched by `tools/fetch_ml.sh` like Rubber Band; without
  the sources unidaw builds without Link.
- **The song is never changed by the session.** The playback runs faster
  or slower and is held on the bar of the session; section tempos and
  renders stay. A tempo more than about 1.4 times away plays in half or
  double time.
- **Joining changes nothing for the others.** The song tempo goes out only
  while unidaw is alone in the session, when the user sets the session
  tempo, or with "Song tempo leads" (off by default).
- **Play starts on the bar of the session**: up to one bar earlier than
  asked, so nothing of the song is skipped.
- **Start and stop are shared only if switched on**, as in other Link apps.
  A running recording is never stopped from outside; a take records at the
  speed of the song.
- **Off by default**: Link announces unidaw to the local network. A setting
  of the computer, not of the song.
- **One session per process**, not the engine's class (one per edit).

## Consequences

- To keep a session tempo in the song, set it in the sections by hand.
- A recording made while the session has another tempo is in time with the
  song, not with the other apps.
- Arrangement sync and Link Audio (Link 5.0) are not included.

Details: `ARCHITECTURE.md`, section Ableton Link.
