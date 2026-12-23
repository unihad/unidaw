#pragma once

#include "Ops.h"
#include "../MusicAnalysis.h"

// Source and grid of the analysis ops (detectTempo, detectKey, extractGroove,
// audioToMidi, describeVoice …): a file (reference, stem) or the own
// mix, both measured with the same tool.
namespace dawd
{
    struct AnalysisSource
    {
        analysis::MonoAudio audio;                // ~22 kHz mono (onsets, chroma)
        std::vector<float> audio22k;              // exactly 22050 Hz (basic-pitch)
        std::vector<std::vector<float>> stereo;   // 2 channels at stereoRate (sound)
        static constexpr double stereoRate = 44100.0;
        bool want22k = false, wantMono = true, wantStereo = false;
        juce::String file;                        // empty = mix
        double start = 0.0, end = 0.0;            // file or song seconds
        int track = -1;
        // Peak (magnitude, the mix is float and can be above 1) and
        // flat peaks from 0.99: a 16/24-bit render clips above
        // 0 dBFS, the own track is measured as float
        float peak = 0.0f;
        int clipRuns = 0;
        // Comparisons (compareVoice/compareStems): if an external instrument
        // plays in the mix, a second render and its distance to the first
        // (2026-10-27, A):
        // {plugins, deltaLufs, correlation, extraSec}, otherwise void
        bool wantSpread = false;
        juce::var spread;
        // Licence block (folders with noAnalysis): true = group A (ML model, audio -> MIDI) also rejects
        // mix/track with blocked material; false = measurement, there only
        // a hint. A blocked file is rejected by both.
        bool ml = false;
    };

    // File from a folder without analysis (sampleLibraries noAnalysis) or
    // made from one (originsOf): error text, otherwise ""
    juce::String blockedFileError (DawdContext&, const juce::File&);

    // Mix/track in the range (song seconds, track like renderMixRange) with
    // material from a blocked folder: ml = error text with track and
    // file; otherwise a hint in ctx.licenceNotes and ""
    juce::String checkMixLicence (DawdContext&, double start, double end, int track, bool ml);

    // Hint on the spread of two renders (spread above) or "" if they
    // are equal enough. who: "yours" | "reference"
    juce::String spreadHint (const AnalysisSource&, const juce::String& who);

    // file (+ start/end in seconds of the file) or the mix like in analyze
    // (section, start/end, track). Loads what want* asks for. Error text or "".
    juce::String loadAnalysisSource (DawdContext&, const juce::var& cmd, AnalysisSource&);

    // Source into the answer: source file|mix, range, track
    void describeAnalysisSource (juce::DynamicObject&, const AnalysisSource&);

    // Grid: given (bpm, firstDownbeat in source seconds, beatsPerBar)
    // > project grid (source is the own mix) > estimated (from f).
    // from: given | project | detected. Error text or "".
    juce::String analysisGrid (DawdContext&, const juce::var& cmd, const AnalysisSource&,
                               const analysis::Features& f, analysis::TempoResult& g, juce::String& from);

    // Two files of the same excerpt (comparison): if only one side gives
    // the grid (bpm, firstDownbeat, beatsPerBar), it applies to both —
    // the downbeat relative to the respective start (field test 1e: compareDrums
    // {file} without bpm detected the grid of the own file wrongly)
    void shareGrid (juce::var& a, juce::var& b);

    // Like above, but the file without a grid only takes it over if its
    // own tempo fits (equal, half or double) — an own
    // render in a different tempo (field test 2: remix 120 BPM against the
    // reference with 90 BPM) was otherwise gridded in the foreign tempo; then
    // each side keeps its grid and hints says so. a = own side.
    void shareGrid (DawdContext&, juce::var& a, juce::var& b, juce::StringArray& hints);

    // A reference song of the open project by id or name (ops/References.cpp):
    // the entry with missing, stems and stemFiles, or void and an error text
    juce::var findReference (DawdContext&, const juce::var& key, juce::String& error);

    // A mark of the project's references by id (m<N>): its reference entry
    // (like findReference) and the mark in mark, or void and an error text
    juce::var findReferenceMark (DawdContext&, const juce::String& id, juce::var& mark, juce::String& error);

    // Source shorthand of the analysis ops: {reference: id|name, source?:
    // mix|vocals|bass|drums|other} becomes {file, bpm, firstDownbeat,
    // beatsPerBar} from the project's references (the grid only when none is
    // given). {reference?, mark: m<N>} also takes source and range of the
    // mark (start/end, referenceStart/referenceEnd for compareReference and
    // compareClasses) unless the command gives its own. Applies to the command of an analysis op and to the objects in
    // it (reference side of compareVoice, pairs of compareStems …). cmd is
    // changed in place (the caller passes a clone). Error text or "".
    juce::String resolveReferenceShorthand (DawdContext&, const juce::String& op, juce::var& cmd);
    bool usesReferenceShorthand (const juce::String& op, const juce::var& cmd);

    // Bar/beat (1-based) of a time via the beat list; before the
    // first downbeat <= 0 (pickup)
    std::pair<int, int> barBeatAt (const analysis::TempoResult&, double t);
}
