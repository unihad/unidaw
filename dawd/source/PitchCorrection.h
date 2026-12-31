#pragma once

#include <functional>
#include <juce_audio_formats/juce_audio_formats.h>

#include <vector>

// Pitch correction of a monophonic audio clip (decision 2026-12-11, pitch
// correction approach): a frame-wise pitch tracker of the YIN family
// (de Cheveigne and Kawahara 2002, own code) gives the curve at a few
// milliseconds, basic-pitch the notes and their octave (Transcription.h).
// The edits per note (shift, snap to the scale, flatten the drift) become
// a curve of semitones over the time of the file; Rubber Band R3 with
// preserved formants renders the file with it (real-time mode, the pitch
// scale changes block by block).
namespace dawd::pitchcorr
{
    // Pitch curve of a file: one value per hop seconds from the file start,
    // MIDI as a float (69 = A4), 0 = no pitch (silence, noise)
    struct Curve
    {
        double hop = 0.005;
        std::vector<float> midi;

        // Value at a second of the file (nearest frame), 0 outside
        float at (double t) const;
    };

    // YIN on mono audio at any rate (resampled to 16 kHz by the caller is
    // enough), range 65..1000 Hz
    Curve track (const std::vector<float>& mono, double sampleRate, const std::function<bool()>& stop = {});

    // A note of the file: seconds of the file, measured centre (median of
    // the curve, MIDI float) and the note of basic-pitch (whole semitone)
    struct Note
    {
        double start = 0.0, end = 0.0;
        double center = 0.0;
        int pitch = 60;
        double drift = 0.0;   // spread of the curve in the note (semitones, 10..90 %)
    };

    // Notes from basic-pitch plus curve: overtones heard over a note on the
    // curve dropped, overlaps trimmed (monophonic),
    // shorter than 50 ms dropped; the curve folded into the octave of the
    // note (YIN octave errors), centre per note
    std::vector<Note> fitNotes (Curve& curve, std::vector<Note> notes);

    // Pitch classes of a scale: "chromatic" or "<root> major|minor"
    // (root C, C#, Db … B). Empty = unknown text
    std::vector<int> scaleClasses (const juce::String& scale);

    // Nearest MIDI value in the scale
    double nearestInScale (double midi, const std::vector<int>& classes);

    // Edit of one note (seconds of the file, centre as measured)
    struct Edit
    {
        double start = 0.0, end = 0.0, center = 0.0;
        double shift = 0.0;     // semitones
        double snap = 0.0;      // 0..1 pull to the nearest tone of the scale
        double flatten = 0.0;   // 0..1 drift towards the centre
    };

    // Target centre of a note: centre + shift, pulled by snap to the scale
    double targetOf (const Edit&, const std::vector<int>& classes);

    // Semitones to shift per frame of the curve (0 outside the edits),
    // smoothed over 25 ms against clicks at the note borders
    std::vector<float> shiftCurve (const Curve&, const std::vector<Edit>&, const std::vector<int>& classes);

    // Render the whole file with the shift curve to dest (WAV, 32-bit float,
    // rate and channels of the source). Error text or ""
    juce::String render (juce::AudioFormatReader& source, const Curve&, const std::vector<float>& shift,
                         const juce::File& dest);
}
