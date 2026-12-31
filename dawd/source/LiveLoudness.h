#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include "LiveAnalyzer.h"

namespace te = tracktion;

namespace dawd
{
    // Live LUFS at the main output (levels, 2026-10-26): global
    // output processor of the DeviceManager — sees the finished
    // device output (master chain, all playing edits, monitoring), only in the
    // audio callback, never in the render. Measures the channel pair of the
    // default output (the master goes there) with the engine's LoudnessMeter
    // (EBU R128 like analyze; process is free of locks and
    // allocations). Computes only while someone polls levels (last poll
    // less than idleMs ago); after a pause the measurement starts over.
    // Integrated runs since the last restart (play, record).
    // It also counts the blocks the engine muted on overload (always, not only
    // while polled): the engine gives such a block to this processor too.
    class LiveLoudness : public juce::AudioProcessor
    {
    public:
        static constexpr juce::uint32 idleMs = 3000;
        // Above this share of the block time the engine mutes the next block
        // (its default, set explicitly because it has no getter)
        static constexpr double cpuLimit = 0.98;

        LiveLoudness (te::DeviceManager& dm, double limit) : devices (dm), muteLimit (limit)
        {
            devices.setCpuLimitBeforeMuting (muteLimit);
        }

        // Message thread (levels): note the poll, channels of the main pair
        // (index in the device, -1 = none)
        void touch (int leftChannel, int rightChannel)
        {
            left.store (leftChannel, std::memory_order_relaxed);
            right.store (rightChannel, std::memory_order_relaxed);
            lastPoll.store (juce::Time::getApproximateMillisecondCounter(), std::memory_order_relaxed);
        }

        void restart()
        {
            meter.requestReset();
            mutedSeconds.store (0.0, std::memory_order_relaxed);
        }

        // Overload since the last restart: seconds without sound, and whether
        // the last muted block is less than a second ago
        double secondsMuted() const { return mutedSeconds.load (std::memory_order_relaxed); }
        bool isMuting() const
        {
            return secondsMuted() > 0.0
                && juce::Time::getMillisecondCounter() - lastMuted.load (std::memory_order_relaxed) < 1000;
        }

        te::LoudnessMeter::Readings readings() const { return meter.getReadings(); }

        // Live analyzer (spectrum, goniometer) of the main pair; filled like
        // the meter only while someone polls
        const LiveRing& samples() const { return ring; }
        double ringSampleRate() const { return rate.load (std::memory_order_relaxed); }

        // AudioProcessor
        const juce::String getName() const override { return "dawd live loudness"; }

        // Never in parallel with processBlock (DeviceManager: before inserting or
        // in audioDeviceAboutToStart under the callback lock)
        void prepareToPlay (double sampleRate, int blockSize) override
        {
            prepared = sampleRate > 0.0 && blockSize > 0;
            muteNext = false;   // the engine starts at load 0 again
            rate.store (sampleRate, std::memory_order_relaxed);

            if (prepared)
                meter.prepare (sampleRate, 2, blockSize);
        }

        void releaseResources() override {}

        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            if (! prepared)
                return;

            countMuted (buffer.getNumSamples());

            // Nobody polls: compute nothing; start over on the next poll
            const auto polled = lastPoll.load (std::memory_order_relaxed);

            if (polled == 0 || juce::Time::getApproximateMillisecondCounter() - polled > idleMs)
            {
                idle = true;
                return;
            }

            if (idle)
            {
                meter.requestReset();
                idle = false;
            }

            const int n = buffer.getNumChannels();
            const int l = left.load (std::memory_order_relaxed), r = right.load (std::memory_order_relaxed);

            if (l < 0 || l >= n || buffer.getReadPointer (l) == nullptr)
                return;

            const bool stereo = r >= 0 && r < n && r != l && buffer.getReadPointer (r) != nullptr;
            const float* chans[2] = { buffer.getReadPointer (l), stereo ? buffer.getReadPointer (r) : nullptr };
            meter.process (chans, stereo ? 2 : 1, buffer.getNumSamples());
            ring.push (chans[0], chans[1], buffer.getNumSamples());
        }

        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }
        juce::AudioProcessorEditor* createEditor() override { return nullptr; }
        bool hasEditor() const override { return false; }
        int getNumPrograms() override { return 1; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram (int) override {}
        const juce::String getProgramName (int) override { return {}; }
        void changeProgramName (int, const juce::String&) override {}
        void getStateInformation (juce::MemoryBlock&) override {}
        void setStateInformation (const void*, int) override {}

    private:
        // The engine checks its load value before a block and sets it again
        // before it calls this processor, so the value seen here decides about
        // the next block
        void countMuted (int numSamples)
        {
            if (muteNext)
            {
                mutedSeconds.store (mutedSeconds.load (std::memory_order_relaxed) + numSamples / rate.load (std::memory_order_relaxed),
                                    std::memory_order_relaxed);
                lastMuted.store (juce::Time::getMillisecondCounter(), std::memory_order_relaxed);
            }

            muteNext = devices.getCpuUsage() > muteLimit;
        }

        te::DeviceManager& devices;
        const double muteLimit;
        bool muteNext = false;   // only audio thread or prepareToPlay
        std::atomic<double> mutedSeconds { 0.0 };
        std::atomic<juce::uint32> lastMuted { 0 };
        te::LoudnessMeter meter;
        LiveRing ring;
        std::atomic<double> rate { 0.0 };
        bool prepared = false, idle = true;   // only audio thread or prepareToPlay
        std::atomic<int> left { 0 }, right { 1 };
        std::atomic<juce::uint32> lastPoll { 0 };
    };
}
