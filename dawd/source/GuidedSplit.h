#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <vector>

// Guided separation: a separation model merges instruments in the full mix
// that are separate at a free spot of the song (field test
// 1i/1j: pad and struck chords in the chorus in one layer, separate in the
// intro). At the free spot, KL-NMF learns sound templates per instrument
// (spectra); in the section the fixed templates plus a few free
// components (rest: what no template explains) decompose the mix, Wiener masks per
// channel deliver the instruments. STFT 4096/1024, NMF up to 8 kHz (above that
// the mask of the top band continues), 150 iterations.
namespace dawd::guided
{
    using Stereo = std::array<std::vector<float>, 2>;

    // sources: per instrument the audio of the free spot; target: the
    // mix. out: one part per source in the same order, plus the
    // rest as the last — all as long as target. Error text or "".
    juce::String split (const std::vector<Stereo>& sources, const Stereo& target, double rate, std::vector<Stereo>& out);
}
