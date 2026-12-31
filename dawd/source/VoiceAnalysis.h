#pragma once

#include "Transcription.h"

#include <juce_core/juce_core.h>

#include <limits>
#include <vector>

// Musicality and sound design of a track (stem or own track) for
// agents that cannot hear. Field test 1c: the reference synth played
// legato with glides, staggered voices and very wide; what got built was
// eighth-note staccato with block chords — the tools so far only measure
// averages (bands, pitch classes) and reported "close".
//
// describeVoice: notes (basic-pitch, fragments of held notes
// merged), pitch curve from the contour (glide, vibrato,
// fine tuning), articulation (legato, gaps per bar), voices and
// staggering, rhythm per bar on the grid, dynamics (attack, swells).
// describeTimbre: envelope (attack, decay, sustain, release), overtones
// (tilt, odd/even, waveform class, noise), filter movement
// per note and across the bars, stereo (correlation, side/mid per band,
// L/R offset, width wobble = chorus), detuning (width of the partials),
// level fluctuation, reverb tail.
// Pure signal processing on JUCE, no new dependency.
namespace dawd::voice
{
    // Grid in seconds from the source start (from analysisGrid)
    struct Grid
    {
        std::vector<double> beats, downbeats;
        int beatsPerBar = 4;
        bool valid = false;
    };

    constexpr double unknown = std::numeric_limits<double>::quiet_NaN();

    struct Note
    {
        double start = 0.0, end = 0.0;
        int pitch = 60;
        double velDb = 0.0;            // level at the onset relative to the loudest onset
        double tuneCents = unknown;    // deviation from the semitone in the held part (up to C3 from the signal, above from the contour)
        double glideCents = 0.0;       // onset from below (< 0) or above (> 0), 0 = straight
        double glideMs = 0.0;
        double glideFrom = 0.0;        // start of the glide (s), only from the contour (pitchShape)
        double glideCentsPerMs = 0.0;  // speed of the glide, only from the contour (pitchShape)
        double vibratoCents = 0.0, vibratoHz = 0.0;
        double swellDb = unknown;      // rise after the onset (swell)
        int fragments = 1;             // merged from this many basic-pitch notes
        double amplitude = 0.0;        // activation from basic-pitch (ghost filter)
    };

    struct Bar
    {
        int bar = 1;                   // 1 = first downbeat, <= 0 pickup
        double start = 0.0, end = 0.0;
        juce::String notes;            // "/F4~+A4~ C5": + simultaneous, ~ held (>= 1 beat), / \ glide from below/above
        juce::String pattern;          // per 16th: x onset, - sounding, . rest
        int gaps = 0;                  // dips > 9 dB below the bar maximum (count, scatters)
        double dipDb = 0.0;            // mean depth below the bar maximum (from 3 dB), stable
        double attackDb = 0.0;         // sum of rises > 3 dB in 30 ms per beat (re-attacks)
        double sustain = 0.0;          // share of the bar close to the maximum (0..1)
        std::vector<int> pitches;      // onsets in the bar (MIDI)
        std::vector<std::pair<int, double>> weights;   // pitch -> sounding duration in the bar x level
    };

    // A layer in the stem: notes with similar sound and similar
    // playing style (one instrument) — the other stem often mixes several
    struct Layer
    {
        int notes = 0;
        int lowest = 0, highest = 0;
        double medianBeats = unknown;
        juce::String role;              // "held notes (pad/chords)", "short decaying hits (pluck/stab)" …
        std::vector<size_t> members;    // indices into Voice::notes
    };

    // Pulses: onsets in the stem that are not new notes — a second
    // instrument strikes the same chord tones in 16ths while
    // a pad holds them (field test 1e: 263 onsets in 8 bars, the
    // note detection saw 8 notes per bar and reported "held pad")
    struct PulseBar
    {
        int bar = 1;
        juce::String pattern;          // per 16th: X strong, x, g quiet, . none
        juce::String chord;            // pitch classes of the new energy ("A C E")
        juce::String notes;            // only chordHits: the hidden hits with register ("F3+C4 A3+D4")
        int onsets = 0;
    };

    struct Pulse
    {
        bool analysed = false;
        int onsets = 0;                // onsets with a clear rise on the grid
        double perBar = unknown;       // median per bar
        double notesPerBar = unknown;  // note onsets per bar (chord = one) for comparison
        double offbeatShare = unknown; // share on e/a (16ths between the eighths)
        double decayMs = unknown;      // median: new energy -9 dB (until the next onset)
        double heldShare = unknown;    // share whose new energy holds until the next onset
        double addedDb = unknown;      // median: new energy against the whole sound at the onset
        double lockedShare = unknown;  // share of onsets on the 16th grid (+-18 % of a 16th)
        double excess = unknown;       // the same share above chance (0 = random, 1 = all on the grid)
        int lowest = 0, highest = 0;   // lowest strong partial of the new energy (10th/90th percentile)
        juce::String chord, grid;      // "A C E", "16ths" / "8ths" / "quarters"
        std::vector<PulseBar> bars;
        bool layer = false;            // clearly more onsets than notes: own rhythmic part
    };

    // Hidden chord hits: chords are struck again while
    // the same notes keep sounding — a second instrument with chords and
    // rests over a pad (intro of the reference song from field test 1c) or the same
    // instrument repeating chords with shared notes. The
    // note detection sees the hits (fragments), merging
    // held notes glues them together because the level never dips
    // (field test 1e/1f: intro 5.2 chord hits per bar raw, 2.7 after
    // merging). Whether it is two instruments is better shown by CLAP per bar.
    struct ChordHits
    {
        bool analysed = false;
        int raw = 0, hidden = 0;            // chord hits raw / of these lost in merging
        double perBar = unknown, hiddenPerBar = unknown;
        std::vector<PulseBar> bars;         // pattern: X lost, x also visible as a note; chord: notes of the lost ones
        int lowest = 0, highest = 0;        // register of the lost hits (field test 1h: hitTones without octave)
        bool layer = false;
    };

    // Hidden re-attacks of single notes: onsets in the middle of a
    // sounding note — the level hardly dips, basic-pitch does not see them
    // or only as an overtone (field test 1g: bass 13 instead of 48 notes).
    // Played on the grid = an instrument strikes; even
    // spacing off the grid = tremolo/LFO or beating (field test 1h)
    struct ReAttacks
    {
        int count = 0;                 // onsets in sounding notes
        int split = 0;                 // of these split into own notes (monophonic line, on the grid)
        double perBar = unknown;
        double intervalMs = unknown;   // median of the intervals (below 1 s)
        double regularity = unknown;   // spread of the intervals / median (0 = even)
        double onGrid = unknown;       // share on the 16th grid
        bool gridStep = false;         // the intervals are as long as a 16th, an eighth or a beat (+-8 %)
        double excess = unknown;       // the same share above chance (0 random, 1 all)
        int lowest = 0, highest = 0;   // notes that get re-attacked
        juce::String verdict;          // played | periodic | irregular, empty = too few
    };

    struct Voice
    {
        std::vector<Note> notes;
        std::vector<Bar> bars;
        int fragmentsMerged = 0;
        int lowNotesAdded = 0;         // low notes that basic-pitch missed, found from the level and the pitch of the signal
        double legato = unknown;       // median note length / distance to the next onset (0..1)
        double gapsPerBar = unknown, sustainShare = unknown, dipDb = unknown, attackDbPerBeat = unknown;
        int droppedShort = 0;          // short, weak false notes dropped
        double voices = 0.0;           // mean number of notes sounding at the same time
        int maxVoices = 0, chordOnsets = 0;
        double staggerMs = unknown;    // spread of simultaneous onsets (median)
        double chordSpan = unknown;    // distance lowest-highest note of simultaneous onsets (semitones)
        int lowest = 0, highest = 0, medianPitch = 0;
        double meanPitch = 0.0;        // weighted by duration x level (stable, also with two equally strong registers)
        int legatoChanges = 0;         // legato transitions (one note follows another alone, without a dip)
        double glideShare = 0.0, glideMs = unknown;   // share of legato transitions that glide
        double vibratoShare = 0.0, vibratoCents = unknown, vibratoHz = unknown;
        double tuneCents = unknown, tuneSpread = unknown;
        double onBeatShare = unknown, andShare = unknown, medianNoteBeats = unknown;
        double swellDb = unknown, dynamicsDb = unknown;
        bool hasContour = false, hasGrid = false;
        std::vector<Layer> layers;   // >= 2 only with clearly separated groups
        Pulse pulse;
        ChordHits chordHits;
        ReAttacks reattacks;
    };

    // raw: notes from basic-pitch (without ghost filter), plus contour,
    // stereo: 2 channels at rate (envelope), grid optional
    Voice describeVoice (const std::vector<transcription::Note>& raw, const transcription::Contour& contour,
                         const std::vector<std::vector<float>>& stereo, double rate, const Grid& grid);

    struct Timbre
    {
        double attackMs = unknown, decayMs = unknown, sustainDb = unknown, releaseMs = unknown;
        int envelopeNotes = 0;
        double slopeDbOct = unknown, oddEvenDb = unknown, centroidHarmonic = unknown, centroidHz = unknown, noiseShare = unknown;
        juce::String wave;             // sine-like, saw-like, square-like, triangle-like, soft/filtered, noisy
        int harmonicNotes = 0;
        bool harmonicsFromChords = false;
        double noteSweepOct = unknown; // + = gets darker within the note (filter envelope closes)
        double barSweepOct = unknown;  // centroid first -> last bar (+ = brighter)
        std::vector<double> barCentroidHz;
        double correlation = unknown, sideMinusMidDb = unknown, lowCorrelation = unknown, midCorrelation = unknown, highCorrelation = unknown;
        double lrDelayMs = unknown, widthWobbleDb = unknown;
        double beatingDb = unknown, beatingHz = unknown;   // level fluctuation within the note (tremolo; also measures the decay)
        double detuneCents = unknown;  // width of the partials in held notes (unison detune, chorus; one oscillator ~1)
        double tailSec = unknown;
        // Reverb and delay (rough, on a stem): decay after free-standing
        // note ends; the same pitch again at a fixed distance, quieter each time
        double rt60Sec = unknown;          // decay -5 -> -25 dB below the note end, extrapolated to 60 dB
        double tailDb = unknown;           // level 150 ms after the note end against the note end
        double tailCorrelation = unknown;  // L/R correlation of the tail ...
        double noteCorrelation = unknown;  // ... and of the last 300 ms of the note
        int reverbNotes = 0;
        double echoMs = unknown;           // distance between the repeats
        double echoFeedbackDb = unknown;   // level per repeat (negative)
        double echoShare = unknown;        // share of notes with echo
        int echoPairs = 0;
        // Cutting through (field test 1k: chords without attack, roughness, presence)
        double transientDb = unknown;  // attack: peak in the first 40 ms against the level 80–250 ms after (median per onset)
        double presenceDb = unknown;   // energy 1–5 kHz against the whole energy
        double longTermCentroidHz = unknown;   // centroid of the mean power spectrum (from 60 Hz) — brightness like compareReference
        double roughness = unknown;    // spectral flatness 2–8 kHz (0 tonal/clean .. 1 noisy/distorted)
    };

    Timbre describeTimbre (const Voice&, const std::vector<std::vector<float>>& stereo, double rate);

    // "A4" (MIDI 69), sharps
    juce::String noteName (int midi);

    // Notes without false notes in digital silence (mean level more than
    // 60 dB below the loudest moment) — the same rule as describeVoice,
    // for audioToMidi/addMidiFromAudio; mono at rate from the source start
    std::vector<transcription::Note> soundingNotes (const std::vector<transcription::Note>& notes, const std::vector<float>& mono, double rate);

    // audioToMidi {legato}: fragments of held notes merged (like
    // describeVoice: same pitch, short gap, no new attack in
    // the envelope); merged counts the lost fragments
    std::vector<transcription::Note> mergedFragments (const std::vector<transcription::Note>& notes, const std::vector<float>& mono,
                                                      double rate, int& merged);

    // audioToMidi: a decaying note (string, plucked note) gets its own onset
    // from basic-pitch at the onset of the next note and
    // breaks into two notes. If a note follows one of the same pitch
    // (gap below 40 ms), starts together with a different pitch
    // and its fundamental rises by less than 3 dB in doing so, it is a tail
    // and gets appended. A real re-attack raises the fundamental.
    // Without another onset (split in the middle of the decay) additionally only
    // if the overall level rises by less than 1.5 dB up to 150 ms after
    // and falls by more than 3 dB across the boundary (decay).
    // Returns: appended notes.
    int joinRingSplits (std::vector<transcription::Note>& notes, const std::vector<float>& mono, double rate);

    // audioToMidi: repeated notes that basic-pitch hears as one long note (a
    // low sine with a soft attack) split where the level falls by at least
    // 6 dB and comes back; each ends where it has faded. Only where a single
    // note sounds, and not in a tremolo or a beating (no grid here to tell
    // them apart as in describeVoice: the shape of the level does).
    // Returns: added notes.
    int splitRepeats (std::vector<transcription::Note>& notes, const std::vector<float>& mono, double rate);

    // audioToMidi {legato}: a note sounds until the next onset
    // if the level does not dip in between (less than 9 dB below
    // its peak, gap up to 0.5 s), and overlaps it by overlap
    // seconds — a mono synth then plays tied or glides. The same
    // pitch only touches. Returns: notes extended this way.
    int joinLegato (std::vector<transcription::Note>& notes, const std::vector<float>& mono, double rate, double overlap);

    // Velocity from the level at the onset (RMS, like velDb in describeVoice)
    // instead of the model activation: chord notes share the power,
    // level ~ velocity^2, the strongest onset = 100 (like matchSound)
    std::vector<int> onsetVelocities (const std::vector<transcription::Note>& notes, const std::vector<float>& mono, double rate);

    // audioToMidi {bends}: pitch curve of a note from the contour
    // (time, cents against its semitone), from the start of a glide (from,
    // otherwise the onset) to the end; empty without movement (below 15 cents
    // span, no glide). Reaches +-133 cents (window of the contour).
    std::vector<std::pair<double, double>> pitchBends (const transcription::Note& note, const transcription::Contour& contour, double& from);
}
