#pragma once

#include <juce_core/juce_core.h>

#include <limits>
#include <vector>

// Drums for agents that cannot hear (field test 1d: the old
// detector found 0 snares on the drum stem, half the kicks were
// bass crosstalk — the agent listened for the pattern with twelve analyze
// windows and missed that the reference plays a 2-bar pattern).
//
// Onsets: spectral flux (SuperFlux) from 150 Hz — the lows fluctuate
// from kick/bass beating without a hit. Per onset the added
// power in 16 bands; NMF with templates kick/snare/hat/low (prior knowledge
// only as spectral carrier and start shape) also splits kick + hat on
// the same onset. Hits per instrument relative to itself (no
// absolute level), hats open/closed by length, 16th grid from the
// downbeat, sound per instrument. Pure signal processing on JUCE.
namespace dawd::drums
{
    struct Hit
    {
        double time = 0.0;      // seconds from source start
        int bar = 1, slot = 0;  // bar (1 = first downbeat), 16th in the bar
        double offMs = 0.0;     // distance to the grid slot
        double levelDb = 0.0;   // relative to the loudest hit of the instrument
    };

    struct SlotStat
    {
        int slot = 0, count = 0;
        double levelDb = 0.0, offsetMs = 0.0;   // median; timing relative to the quarters
    };

    struct Instrument
    {
        juce::String name;      // kick, snare, hatClosed, hatOpen
        std::vector<Hit> hits;  // per grid slot the strongest
        std::vector<std::pair<int, juce::String>> bars;   // bar -> pattern ("X" accent, "x", "g" quiet, ".")
        std::vector<SlotStat> slots;
        double fundamentalHz = std::numeric_limits<double>::quiet_NaN();   // Kick
        double bodyHz = std::numeric_limits<double>::quiet_NaN();          // Snare
        double noiseShare = std::numeric_limits<double>::quiet_NaN();      // Snare: energy > 1 kHz
        double brightnessHz = std::numeric_limits<double>::quiet_NaN();    // Hats: centroid > 2 kHz
        double decayMs = std::numeric_limits<double>::quiet_NaN();         // T20
    };

    struct Result
    {
        bool valid = false;
        int onsets = 0, slotsPerBar = 16, patternRepeat = 1;
        std::vector<Instrument> instruments;
        juce::StringArray hints;
    };

    // mono at rate (best 44.1 kHz — hats lie above 11 kHz), grid
    // from bpm and first downbeat (seconds from source start)
    Result describe (const std::vector<float>& mono, double rate, double bpm, double firstDownbeat, int beatsPerBar);

    // All hits as (time, GM note, strength 0..1): 36 kick, 38 snare,
    // 42 hat closed, 46 hat open — for extractGroove and audioToMidi drums
    struct NoteHit { double time; int note; double strength; };
    // minLevelDb: leave out quieter hits (-12: without ghost notes)
    std::vector<NoteHit> noteHits (const Result&, double minLevelDb = -100.0);

    // Only the onsets (SuperFlux from 150 Hz, like describe): time in
    // seconds from source start, strength relative to the 90th percentile of the
    // peaks — for tonal stems (describeVoice: pulses under held
    // notes)
    struct Onset { double time; double strength; };
    std::vector<Onset> onsets (const std::vector<float>& mono, double rate);

    // Grid slot as count: 0 -> "1", 1 -> "1e", 2 -> "1+", 3 -> "1a"
    juce::String slotName (int slot);
}
