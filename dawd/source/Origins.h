#pragma once

#include "Dawd.h"

// Origin of audio files that dawd makes from others (for the block on
// the analysis ops for material from blocked folders): a
// copy (setSamples), a decoded WAV, clip FX, freeze, bounce, stems.
// The sources are in ".dawd-origins.json" in the folder of the new file
// (file name -> absolute paths of the sources, already resolved: the source
// of a source is listed directly). Checked on every analysis against the
// blocked folders (sampleLibraries noAnalysis), not when recording.
namespace dawd
{
    // The file itself and its recorded sources
    juce::StringArray originsOf (const juce::File& f);

    // derived is made from inputs: records their origin (originsOf per
    // input). Without inputs nothing happens.
    void recordOrigins (const juce::File& derived, const juce::StringArray& inputs);

    // Material that sounds in the range [start, end): audio clips and the
    // samples of the samplers that MIDI clips in the range play. track >= 0:
    // only this track with its lanes and frozen audio (like renderMixRange),
    // else all tracks. Per file the track that plays it.
    struct SoundingFile
    {
        juce::String track;   // track name
        juce::File file;      // as in the edit (clip source, sample)
    };

    std::vector<SoundingFile> soundingFiles (te::Edit&, double start, double end, int track);

    // All sources (originsOf) of the material in the range
    juce::StringArray soundingOrigins (te::Edit&, double start, double end, int track);
}
