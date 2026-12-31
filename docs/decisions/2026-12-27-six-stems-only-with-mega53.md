# Six stems only with MVSep Mega 53

- **Status:** valid (with the approval of the PR)
- **Date:** 2026-12-27
- **Amends:** [2026-12-26](2026-12-26-six-stems-with-mega53.md), point 1
  (`stems: 6` without a model stayed with HT-Demucs 6s)

## Context

Two models computed six stems: Mega 53 for the button ⧈6, HT-Demucs 6s for
`stems: 6` in the API, `describeLayers` (Layers) and `compareSeparated`
(Cross-check). The author of HT-Demucs provides its weights "only for
scientific purposes", and Mega 53 separates guitar and keys better (table in
the decision of 2026-12-26).

## Decision

1. All six stems come from Mega 53: `separateStems {stems: 6}` (also by the
   names guitar and keys), `describeLayers` and `compareSeparated`. unidaw
   neither loads nor downloads HT-Demucs 6s any more.
2. The stem is called `keys`; the old name `piano` still works in `stems`.
3. `describeLayers` and `compareSeparated` are background jobs (`jobStatus`)
   with progress and Cancel in the result card, because the separation takes
   minutes. At most 60 s per range (before: 120 s).
4. Without the model the ops say what is missing and how to get it. There is
   no fallback to another model.
5. Two rules of `describeLayers` fit the new stems:
   - A layer with three or more chord hits per bar is still "held" when the
     hits have no edge: legato, less than 6 dB of re-attack per beat, attack of
     40 ms or more or none found. Pads from Mega 53 wobble in level, and the notes heard in
     them start again and again.
   - other more than 14 dB below the loudest layer does not count as a layer
     (a hint names it). From 8 dB below, a hint says that it may be bleed.

Checked on 14 new mixes of 10 s that were not used to find the first rule:

| | right |
| --- | --- |
| pads in a stem of their own called held | 6 of 7 (without the rule 1 of 7) |
| struck chords called struck or short hits | 11 of 11 |
| rest without an instrument not counted | 3 of 4 |
| real quiet pad (10 dB below) kept, with the hint | 1 of 1 |

In two mixes the model put one synth into other and keys at the same level, so
one instrument shows as two layers. When both have the same role, a hint says
so. In one mix it put a pad and an electric piano into the same stem.

## Consequences

- Layers and Cross-check need the optional download of 1.4 GB
  (`fetch-models --mega53`) and about 10 GB of memory. The normal download is
  0.3 GB smaller.
- They are slower: about 4 s and more per second of audio, before about real
  time.
- Stems in the cache folders "… 6s" are not read any more. They stay on the
  disk and can be deleted.
- Four stems come from SCNet XL IHF
  ([decision](2026-12-27-scnet-for-the-four-stems.md)).
