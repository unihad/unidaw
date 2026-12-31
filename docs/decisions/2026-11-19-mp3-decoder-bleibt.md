# JUCE's MP3 decoder stays in the public release

- **Status:** accepted — decided on 2026-11-19 (question "mp3": stays).
- **Date:** 2026-11-19, draft by Claude Code

## Context

dawd builds JUCE's MP3 decoder with `JUCE_USE_MP3AUDIOFORMAT=1`
(`dawd/CMakeLists.txt`). With it dawd reads MP3 files, above all
reference songs for `compareReference` and MP3 as a clip.

The license fits: the decoder is JUCE code under AGPLv3
(`docs/lizenzen-agpl.md`). But the header of `juce_MP3AudioFormat.cpp`
disclaims any liability for third-party patents and copyrights and
advises checking for yourself.

## Decision

The MP3 decoder stays in the public release. `JUCE_USE_MP3AUDIOFORMAT`
stays on.

## Alternatives

- **Turn the decoder off:** rejected — dawd would no longer read MP3
  references; users would have to convert them to WAV themselves first.

## Consequences

- `THIRD_PARTY_LICENSES.md` names the decoder together with JUCE's
  disclaimer (unchanged).
- No code change.
