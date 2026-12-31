#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <functional>
#include <vector>

// Notes from audio (audio -> MIDI) with basic-pitch (Spotify, Apache 2.0) via
// ONNX Runtime (MIT). Neither is in the repo: tools/fetch_ml.sh downloads them,
// CMake turns on UNIDAW_WITH_ONNX when ONNX Runtime is present. Without them,
// available() reports the reason.
namespace dawd::transcription
{
    struct Note
    {
        double start = 0.0, end = 0.0;   // seconds from source start
        int pitch = 60;
        double amplitude = 0.0;          // 0..1 (Velocity = 127 * amplitude)
    };

    struct Options
    {
        double onsetThreshold = 0.5;     // basic-pitch defaults
        double frameThreshold = 0.3;
        double minNoteMs = 127.7;
        int minPitch = 21, maxPitch = 108;
        bool melodiaTrick = true;
    };

    // "" if usable, else the reason (library or model missing)
    juce::String available();

    // Bring audio to a fixed rate (low-pass + Lagrange): channels 1 =
    // mono mix, 2 = stereo (mono doubled). One vector per channel.
    std::vector<std::vector<float>> loadResampled (juce::AudioFormatReader& reader, juce::int64 start, juce::int64 length,
                                                   double targetRate, int channels);

    // Mono audio at exactly 22050 Hz (basic-pitch rate)
    std::vector<float> loadMono22k (juce::AudioFormatReader& reader, juce::int64 start, juce::int64 length);

    // Pitch curve (contour) from basic-pitch: per frame 264 bins, three
    // per semitone from MIDI 21 (bin b = MIDI 21 + b / 3), values 0..1. times[i]
    // = seconds from source start. From this you can read glides, bends, vibrato
    // and fine tuning that the notes (whole semitones) do not show.
    struct Contour
    {
        static constexpr int bins = 264, binsPerSemitone = 3, lowestMidi = 21;
        std::vector<std::array<float, bins>> frames;
        std::vector<double> times;
    };

    // progress gets 0..1 per window of audio; false cancels (error "cancelled")
    std::vector<Note> transcribe (const std::vector<float>& audio22k, const Options& options, juce::String& error,
                                  Contour* contour = nullptr, const std::function<bool (double)>& progress = {});
}
