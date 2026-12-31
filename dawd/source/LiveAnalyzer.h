#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <array>
#include <atomic>

namespace te = tracktion;

// Live analyzer (op liveAnalyzer): spectrum, goniometer/correlation and
// LUFS of the main output or of one track while playing. The audio
// thread only copies samples into a ring (and feeds the loudness meter);
// the message thread computes the display from the ring on every poll.
//
//   main:  LiveLoudness (global output processor) fills its ring
//   track: LiveScope hangs as AudioTap on the LevelMeasurer of the level
//          meter at the end of the track chain (engine patch
//          tracktion-level-measurer-audio-tap) — no plugin in the edit
namespace dawd
{
    struct DawdContext;

    // The last samples of a stereo signal. One writer (audio thread), one
    // reader (message thread); the values are atomics, a read during a write
    // may mix two blocks — harmless for a display.
    class LiveRing
    {
    public:
        static constexpr int size = 8192;

        LiveRing() { clear(); }

        // Audio thread; r == nullptr = mono (copied to both sides)
        void push (const float* l, const float* r, int n) noexcept
        {
            auto p = pos.load (std::memory_order_relaxed);

            for (int i = 0; i < n; ++i, ++p)
            {
                const auto k = (size_t) (p % size);
                left[k].store (l[i], std::memory_order_relaxed);
                right[k].store (r != nullptr ? r[i] : l[i], std::memory_order_relaxed);
            }

            pos.store (p, std::memory_order_release);
        }

        void clear() noexcept
        {
            for (size_t i = 0; i < (size_t) size; ++i)
            {
                left[i].store (0.0f, std::memory_order_relaxed);
                right[i].store (0.0f, std::memory_order_relaxed);
            }
        }

        // Message thread: the last n frames (n <= size), oldest first
        void read (float* l, float* r, int n) const noexcept
        {
            const auto end = pos.load (std::memory_order_acquire);

            for (int i = 0; i < n; ++i)
            {
                const auto k = (size_t) (((end - n + i) % size + size) % size);
                l[i] = left[k].load (std::memory_order_relaxed);
                r[i] = right[k].load (std::memory_order_relaxed);
            }
        }

        juce::int64 written() const noexcept { return pos.load (std::memory_order_acquire); }

    private:
        std::array<std::atomic<float>, size> left, right;
        std::atomic<juce::int64> pos { 0 };
    };

    // Live analysis of one track: tap on its LevelMeasurer
    class LiveScope : public te::LevelMeasurer::AudioTap
    {
    public:
        static constexpr juce::uint32 idleMs = 3000;

        // Message thread, only while detached
        void prepare (double sr)
        {
            sampleRate = sr;
            meter.prepare (sr, 2, 4096);
        }

        // Message thread: note the poll
        void touch() { lastPoll.store (juce::Time::getApproximateMillisecondCounter(), std::memory_order_relaxed); }
        void restart() { meter.requestReset(); }

        void tapAudio (const juce::AudioBuffer<float>& buffer, int start, int numSamples) override
        {
            const auto polled = lastPoll.load (std::memory_order_relaxed);

            if (polled == 0 || juce::Time::getApproximateMillisecondCounter() - polled > idleMs
                || buffer.getNumChannels() == 0 || numSamples <= 0)
            {
                idle = true;
                return;
            }

            if (idle)
            {
                meter.requestReset();
                idle = false;
            }

            const float* l = buffer.getReadPointer (0, start);
            const float* r = buffer.getNumChannels() > 1 ? buffer.getReadPointer (1, start) : nullptr;
            ring.push (l, r, numSamples);
            const float* chans[2] = { l, r };
            meter.process (chans, r != nullptr ? 2 : 1, numSamples);
        }

        te::LevelMeasurer* measurer = nullptr;   // attached to, nullptr = detached
        LiveRing ring;
        te::LoudnessMeter meter;
        double sampleRate = 0.0;
        std::atomic<juce::uint32> lastPoll { 0 };

    private:
        bool idle = true;   // only audio thread
    };

    // Spectrum (1/6 octave, dBFS peak per band), goniometer points [l, r],
    // correlation and peak of the last window of the ring
    juce::var analyzeRing (const LiveRing&, double sampleRate);

    // Detach all track taps (before every mutating op, with clearMeters);
    // the next poll attaches again
    void detachLiveScopes (DawdContext&);

    // Integrated LUFS starts over (play, record): main and all tracks
    void restartLiveLoudness (DawdContext&);
}
