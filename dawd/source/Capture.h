#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

#include <vector>

// Capture of the system audio (capture, captureStatus): pw-record as a
// subprocess on the monitor of the default output — what players, browsers and
// streaming are playing right now, independent of the device dawd itself
// plays on. No edit, not in the song tree; the WAVs are under
// <config>/captures/. UNIDAW_CAPTURE_CMD replaces the program (tests): the
// words of the command, followed by the target path; stop via SIGINT.
//
// Song boundaries (detectSongBoundaries): level per 50 ms window, streamed —
// an hours-long capture does not have to fit in memory.
namespace dawd
{
    class SystemCapture : private juce::Timer
    {
    public:
        ~SystemCapture() override;

        // Starts the capture to file. target = name of a sink ("" =
        // default output). Error text or "".
        juce::String start (const juce::File& file, const juce::String& target, int rate);

        // Ends it (SIGINT, pw-record finishes the WAV header;
        // after 3 s SIGKILL, the header is then repaired from the file size)
        // and joins the segments. Error text or "".
        juce::String stop();

        bool running();                       // Capture is running (also between two segments)
        bool starting();                      // Program neither ended nor created its file yet (pw-record creates it once PipeWire is there)
        bool reconnecting();                  // Program is gone right now, the restart is pending
        int reconnects() const { return restarts; }
        juce::File file() const { return current; }
        double seconds() const;               // since the start (clock)
        juce::String failure();               // first program ended without writing anything (false start): last line of its log
        double levelDb();                     // Level of the last ~0.1 s (peak, dBFS, only s24 stereo), -100 = silent

    private:
        // If pw-record ends in the middle of the capture (PipeWire restart),
        // the timer starts a new one in <name>.partN.wav; stop joins everything into
        // <name>.wav, the gap as silence
        struct Segment
        {
            juce::File file;
            juce::Time started;
        };

        std::vector<Segment> segments;
        std::vector<std::string> args;        // Command without target path
        juce::String prog, lastError;
        int pid = -1, restarts = 0;
        bool exited = false, active = false;
        juce::File current, log;
        juce::Time started;

        juce::String spawn (const juce::File& dest);
        juce::String joinSegments();
        void reap (bool block);
        void timerCallback() override;
    };

    // Update RIFF and data size from the file size (aborted
    // writer). true if the file is readable afterwards.
    bool repairWavHeader (const juce::File& file);

    struct SongSpan
    {
        double start = 0.0, end = 0.0;
        double levelDb = -100.0;   // loudest window (RMS, dBFS)
    };

    struct BoundaryParams
    {
        double silenceDb = -50.0;   // below this a window counts as silent
        double minGapSec = 0.8;     // this much silence separates two songs
        double minSongSec = 30.0;   // shorter pieces attach to the neighbour ...
        double joinGapSec = 8.0;    // ... if the pause in between is not longer
    };

    struct BoundaryResult
    {
        double duration = 0.0;
        std::vector<SongSpan> songs;
        std::vector<std::pair<double, double>> gaps;   // Silence between the songs
    };

    // Window level (RMS over all channels, dBFS) with hop seconds
    std::vector<float> windowLevels (juce::AudioFormatReader& reader, double hop);

    BoundaryResult findSongs (const std::vector<float>& levelsDb, double hop, double duration, const BoundaryParams& p);
}
