# Pitch correction in audio: own pitch tracker, Rubber Band R3 with formants

- **Status:** accepted (with the approval of the PR)
- **Date:** 2026-12-11

## Context

unidaw shall correct the pitch of recorded audio (mainly a sung or played
monophonic line): show the notes of an audio clip, move a note to another
pitch, pull it to the nearest semitone or a scale, flatten drift inside a
note. The repo is AGPL-3.0-only (`LICENSE`), so every building block must
have a license that can be combined with it.

What unidaw has today:

- **Pitch from audio**: basic-pitch (model, Apache-2.0,
  `THIRD_PARTY_LICENSES.md`) gives notes and a contour
  (`dawd/source/Transcription.h`, `Contour`: 3 bins per semitone, about 33
  cents per bin). `VoiceAnalysis.h` (`pitchBends`) reads bends from it,
  "+-133 cents (window of the contour)".
- **Pitch shifting**: audio `transpose` in `setClip` goes through the
  engine's time-stretcher with Rubber Band. The engine creates the
  stretcher with `OptionProcessRealTime | OptionPitchHighConsistency`
  (`tracktion_engine/.../timestretch/tracktion_TimeStretch.cpp`,
  `getOptionFlags`): R2 engine, no formant option — formants move with the
  pitch. One value per clip (`AudioClipBase::setPitchChange`).

Options compared (license from the license file of the source; quality and
effort are estimates — nothing was measured for this decision):

| Option | License (file) | Fits AGPL-3.0-only? | Quality for voice | Effort |
| --- | --- | --- | --- | --- |
| A. Engine only: split the clip at each note, `pitchChange` per part | engine: GPL-3.0-or-later (`tracktion_engine/LICENSE.md`) | yes, already in use (`docs/lizenzen-agpl.md`) | low: formants move (no formant option), one value per note, no drift or vibrato edit, many clips per take | S |
| B. Rubber Band R3 directly, time-varying pitch scale, formants preserved, offline render | GPL-2.0-or-later (`dawd/third_party/rubberband/COPYING`, README "either version 2 of the License, or (at your option) any later version") | yes: taken as GPLv3, GPLv3 § 13 allows the combination with AGPLv3 (`docs/lizenzen-agpl.md`); already linked | high: R3 is described as better "especially [for] vocals and other sounds that have soft onsets and smooth pitch changes"; `OptionFormantPreserved` keeps the spectral envelope; `setPitchScale` may change during processing with `OptionPitchHighConsistency` (header `RubberBandStretcher.h`) | M |
| C. Signalsmith Stretch, same way as B | MIT (`tracktion_engine/.../3rd_party/signalsmith-stretch/LICENSE.txt`) | yes; in the engine tree, switched off | unknown for voice; has `setTransposeFactor` and `setFormantFactor` (`signalsmith-stretch.h`) | M (plus switching it on in the build) |
| D. SoundTouch | LGPL-2.1-or-later (header of `soundtouch/include/SoundTouch.h`) | yes; in the engine tree, switched off | low for voice: no formant handling in its sources | M |
| E. WORLD vocoder (analysis and resynthesis of speech) | BSD-3-Clause ("modified-BSD", `LICENSE.txt` of `github.com/mmorise/World`, Copyright (c) 2010 M. Morise) | yes; new dependency | good for clean speech and large shifts with formant control; resynthesis sounds synthetic on noisy or breathy parts | L |
| F. Own PSOLA (shifting by pitch periods) | own code, AGPL | yes | good for clean monophonic voice if the pitch marks are right; fails on noise, polyphony, wrong marks | L–XL |
| G. ARA plugin through the engine | needs the ARA SDK and a commercial plugin | not part of unidaw then; since 2026-12-23 a clip can use an installed ARA editor ([decision](2026-12-23-ara-editors-on-a-clip.md)) | — | — |

Pitch detection: the basic-pitch contour is too coarse for cent-exact
correction (33-cent bins, ±133-cent window). A frame-wise pitch tracker of
the YIN family (published algorithm, own code) gives the curve at a few
milliseconds; basic-pitch keeps doing what it does well — note borders and
octaves.

## Decision

- **Pitch shifting: option B.** Rubber Band R3 (`OptionEngineFiner`),
  `OptionFormantPreserved`, real-time mode with
  `OptionPitchHighConsistency`, fed with a pitch curve that changes over
  time. unidaw renders the clip offline into a file next to the source;
  the edits are stored as data on the clip (way back like `DAWDFX` of clip
  FX), and every change renders again. No new dependency.
- **Pitch detection: own tracker of the YIN family** for the curve, notes
  and octaves from basic-pitch.
- **Scope of the first version**: monophonic audio clips; per note move the
  pitch, pull it to the nearest semitone or a scale (amount 0–100 %),
  flatten drift; notes shown over the waveform in the audio editor; the
  same through ops (read-only analysis op, one editing op), undo, tests in
  the suite, test project and guided steps.
- **Fallback: option C.** If R3 does not hold up on voice in the first
  measurements of the implementation, Signalsmith Stretch (MIT) is the
  next candidate — same pipeline, only the shifting library changes.
- Rubber Band stays optional as today (`tools/fetch_ml.sh`): without it the
  pitch correction op reports the missing building block, like audio
  `transpose`.

## Consequences

- `THIRD_PARTY_LICENSES.md` needs no new row: Rubber Band is listed
  (GPL-2.0-or-later); the tracker is own code.
- The engine's own `transpose` path stays as it is (no formant option);
  pitch correction does not go through it.
- Not in the first version: polyphonic audio, vibrato editing, formant
  shift as its own control, time-stretching of single notes, real-time
  correction while recording. Each comes later in its own piece of work.
