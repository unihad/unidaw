#pragma once

#include "Ops.h"
#include "../Jobs.h"
#include "../MusicAnalysis.h"

// Source and grid of the analysis ops (detectTempo, detectKey, extractGroove,
// audioToMidi, describeVoice …): a file (reference, stem) or the own
// mix, both measured with the same tool. A long source is loaded and measured
// in a background job (runAnalysis).
namespace dawd
{
    // Grid of the own song over the source, read on the message thread when the
    // source is opened (analysisGrid may run in a job)
    struct ProjectGrid
    {
        bool valid = false;
        analysis::TempoResult grid;
    };

    // A file in the temp folder that goes with its owner
    struct TempFile
    {
        TempFile() = default;
        ~TempFile() { if (file != juce::File()) file.deleteFile(); }
        TempFile (TempFile&& o) noexcept { std::swap (file, o.file); }
        TempFile& operator= (TempFile&& o) noexcept { std::swap (file, o.file); return *this; }
        juce::File file;
    };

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

        // Between opening and loading (loadOpened)
        TempFile render;                                     // the mix
        std::unique_ptr<juce::AudioFormatReader> reader;     // file or render
        juce::int64 firstSample = 0, numSamples = 0;
        ProjectGrid project;                                 // only the mix
        // After the render of the mix, on the message thread, with the edit
        // that was rendered (analyze: limiters)
        std::function<void (te::Edit&)> onRendered;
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

    // The two halves of it. Open (message thread): file or range of the mix,
    // licence, all checks — nothing is read or rendered yet. loadOpened: read
    // what want* asks for from the reader, on any thread.
    juce::String openAnalysisSource (DawdContext&, const juce::var& cmd, AnalysisSource&);
    juce::String openMix (DawdContext&, const juce::var& cmd, AnalysisSource&);   // the mix, without the licence check
    void loadOpened (AnalysisSource&);

    // The read-only analysis kind of an opened source: compute (src) gives the
    // reply ({ok, …}), and it gets the loaded source. Longer than
    // backgroundSeconds it becomes a background job, whose result is that
    // reply; the command decides otherwise with background: true | false.
    // The own song is rendered first: in the job a copy of it, in steps on the
    // message thread, so the result is the song as it was at the command.
    // compute runs on a job thread then: no edit, no context in it.
    using AnalysisWork = std::function<juce::var (AnalysisSource&)>;
    constexpr double backgroundSeconds = 60.0;
    juce::var runAnalysis (DawdContext&, const juce::String& kind, const juce::var& cmd,
                           std::shared_ptr<AnalysisSource> src, AnalysisWork compute);
    bool inBackground (const juce::var& cmd, double seconds);

    // Such a job without a source (clip files: analyzePitch, findClicks)
    juce::var startAnalysisJob (DawdContext&, const juce::String& kind, std::function<juce::var()> work);

    // Source into the answer: source file|mix, range, track
    void describeAnalysisSource (juce::DynamicObject&, const AnalysisSource&);

    // Grid: given (bpm, firstDownbeat in source seconds, beatsPerBar)
    // > project grid (source is the own mix) > estimated (from f).
    // from: given | project | detected. followTempo: an estimated grid
    // follows a changing tempo (g.curve). Error text or "".
    juce::String analysisGrid (const juce::var& cmd, const AnalysisSource&,
                               const analysis::Features& f, analysis::TempoResult& g, juce::String& from,
                               bool followTempo = false);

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
