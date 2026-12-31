#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <vector>

// Music analysis for agents that cannot hear: tempo, beats and
// downbeat (later key, chords, structure). Pure signal processing on
// JUCE — no engine, no new dependency. The ops (ops/Analysis.cpp)
// get the source (file or rendered mix) and translate into JSON.
namespace dawd::analysis
{
    // Mono signal at ~22 kHz (divided down by an integer) — enough for
    // onsets and pitch classes and halves memory and FFT load
    struct MonoAudio
    {
        std::vector<float> samples;
        double sampleRate = 0.0;
    };

    MonoAudio loadMono (juce::AudioFormatReader& reader, juce::int64 start, juce::int64 length);

    // Features per frame: onset strength (spectral flux, total and bass up to
    // 150 Hz; midOnset 200 Hz - 1 kHz without trend removal, the snare body) with
    // fps frames per second, chroma (12 pitch classes, C = 0) with
    // chromaFps. Time of a frame i = i / fps (middle of the analysis window).
    struct Features
    {
        double fps = 0.0;
        std::vector<float> onset, lowOnset, midOnset;
        double chromaFps = 0.0;
        std::vector<std::array<float, 12>> chroma;
        std::vector<float> chromaEnergy;   // Sum before normalization — detect silence
        // For the key: spectral peaks, overtones (3rd, 5th, 6th, 7th … of a
        // lower tone) onto its pitch class; not normalized
        std::vector<std::array<float, 12>> keyChroma;
        std::vector<std::array<float, 3>> bandEnergy;   // per onset frame: up to 250 Hz, up to 4 kHz, above
        double duration = 0.0;
    };

    Features computeFeatures (const MonoAudio& audio);

    struct TempoCandidate
    {
        double bpm = 0.0, score = 0.0;
    };

    // One stretch of the tempo curve: constant, or gliding linearly in beats
    // from bpm to bpmEnd (like a section with ramp)
    struct TempoSpan
    {
        double start = 0.0, end = 0.0;     // seconds from source start
        double bpm = 0.0, bpmEnd = 0.0;    // equal: constant
        double startBar = 1.0, bars = 0.0; // bar 1 = first downbeat (a span that starts before it: < 1)
        bool ramps() const { return bpm != bpmEnd; }
        double endBar() const { return startBar + bars; }
        double bpmAt (double bar) const { return bpm + (bpmEnd - bpm) * juce::jlimit (0.0, 1.0, (bar - startBar) / bars); }
    };

    struct TempoResult
    {
        bool valid = false;            // too short or without pulse: false
        double bpm = 0.0;              // from the regression over the beats
        double confidence = 0.0;       // 0..1: how clearly the beats stand out
        std::vector<TempoCandidate> candidates;   // best first, incl. half/double tempo
        std::vector<double> beats;     // seconds from source start
        std::vector<double> downbeats; // downbeats
        int beatsPerBar = 4;
        double meterConfidence = 0.0;  // 0..1
        double maxDriftMs = 0.0;       // largest deviation of the beats from the straight grid
        bool phaseShifted = false;     // grid shifted half a period away from the strongest onsets (syncopation)
        double offbeatVote = 0.0;      // -3..3: > 0.3 shifted, 0.1..0.3 uncertain
        double backbeatVote = 0.0;     // -1..1: share of the backbeat in it (> 0 speaks for the shift)
        bool phaseKept = false;        // vote > 0.3, but backbeat or kick on every beat hold the grid
        bool phaseUncertain = false;   // no backbeat, on "and" >= 60 % of the onset: beat phase open
        bool straightened = false;     // wandering beats replaced by a straight grid (onsets lie on its 16ths)
        bool snapped = false;          // single wandering beats put on the line of the others (>= 85 %)
        bool fromBars = false;         // beat from the bar repetition (the strongest rhythm was not a pulse)
        int fromBarsBeats = 0;         // beats per bar the bar repetition was split into (4 or 3)
        std::vector<TempoSpan> curve;  // only from detectTempoCurve and only if the tempo changes

        // Bar lines of the curve (only with curve; bar 1 = first downbeat,
        // outside of it the tempo of its edge goes on)
        const TempoSpan& spanAt (double bar) const;
        double timeOfBar (double bar) const;
        double barAt (double seconds) const;
    };

    TempoResult detectTempo (const Features& f);

    // Like detectTempo, but also follows a changing tempo (ramps, jumps):
    // curve is filled then, beats and downbeats follow it, bpm is the mean and
    // maxDriftMs the distance from one straight grid. A steady source gives
    // exactly the result of detectTempo.
    TempoResult detectTempoCurve (const Features& f);

    // Tempo of the file of a clip (stretchClip, warpClip): from 4 s on
    // detectTempoCurve or detectTempo. A shorter file is heard as a loop, played
    // several times in a row: valid only if it has a pulse and holds a whole
    // number of beats (bars of 4 or 3); bpm is then exactly beats / length.
    TempoResult detectClipTempo (const MonoAudio& audio, bool curve);

    // Key (Krumhansl-Kessler profiles, 24 keys) and chords per beat
    // (templates, Viterbi smoothing). Without beats (no pulse) per half second.
    struct KeyCandidate
    {
        int tonic = 0;        // pitch class, C = 0
        bool minor = false;
        double score = 0.0;   // correlation -1..1
    };

    struct Chord
    {
        double start = 0.0, end = 0.0;   // seconds from source start
        int root = -1;                    // -1 = no chord (silence/noise)
        int type = 0;                     // index in chordTypes()
        double confidence = 0.0;
    };

    struct KeyResult
    {
        bool valid = false;
        std::vector<KeyCandidate> keys;   // best first
        double confidence = 0.0;          // 0..1
        std::vector<Chord> chords;
    };

    struct ChordType
    {
        const char* suffix;               // "", "m", "7", "maj7", "m7", "dim", "sus4", "sus2", "5"
        std::vector<int> intervals;
    };

    const std::vector<ChordType>& chordTypes();

    // pitch class name, with sharp or b depending on the key
    juce::String pitchName (int pc, bool flats);
    bool keyUsesFlats (int tonic, bool minor);
    bool isRelativeKey (const KeyCandidate& a, const KeyCandidate& b);   // A minor <-> C major

    KeyResult detectKey (const Features& f, const std::vector<double>& beats);

    // Drum onsets (audioToMidi mode drums): spectral flux in three
    // bands (kick 35–150 Hz, snare 150–2500 Hz, hi-hat from 6 kHz), peaks
    // above a threshold relative to the loud rest of the band; simultaneous
    // onsets are assigned by the stronger band (the click of a
    // kick is not a snare, the noise of a snare is not a hi-hat).
    struct DrumHit
    {
        double time = 0.0;
        int note = 36;            // GM: 36 kick, 38 snare, 42 hi-hat
        double strength = 0.0;    // 0..1
    };

    std::vector<DrumHit> detectDrumHits (const MonoAudio& audio, double sensitivity = 1.0);

    // Structure: features per bar (loudness, timbre, onset density, chroma,
    // chord), sections via novelty between the bars (preferably at
    // 4-bar phrases), equal parts with the same letter, energy 1..5 and
    // a role guess (intro, verse, chorus, bridge, outro ...)
    struct BarInfo
    {
        double start = 0.0, end = 0.0;
        bool pickup = false;              // pickup before the first downbeat
        double rmsDb = -100.0;
        std::array<double, 3> bandsDb {}; // share of power: low, mid, high
        double density = 0.0;             // onsets per beat
        std::array<double, 12> chroma {};
        int chord = -1;                   // index in KeyResult::chords
    };

    struct Segment
    {
        int firstBar = 0, numBars = 0;
        double start = 0.0, end = 0.0;
        int label = 0;                    // 0 = A, 1 = B ...
        juce::String role;
        int energy = 1;                   // 1..5
        double rmsDb = -100.0, density = 0.0, highDb = 0.0;
    };

    struct StructureResult
    {
        bool valid = false;
        bool grid = false;                // bars from the pulse (else 2 s blocks)
        double barLength = 0.0, firstDownbeat = 0.0;
        std::vector<BarInfo> bars;
        std::vector<Segment> segments;
    };

    StructureResult analyzeStructure (const MonoAudio& audio, const Features& f, const TempoResult& tempo, const KeyResult& key);
}
