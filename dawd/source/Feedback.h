#pragma once

#include "Dawd.h"

// Feedback edges: the Tracktion graph is acyclic (ReturnNode silently
// drops sends that lead back into themselves). A loop therefore runs
// via its own plugin pair with a ring buffer:
//
//   FeedbackSend   at the end of the source's chain — writes its signal
//   FeedbackReturn in the target module before the plugin — reads it delayed
//                  (at least one audio block), level, soft clip (tanh)
//
// Both share a buffer via (edit, key). The position counts
// in blocks: both run once per block, the delay >= one block
// reads only blocks that are already fully written — regardless of
// which thread goes first. If the send does not run (e.g. track without
// material), the return resyncs and delivers silence.
namespace dawd
{
    struct FeedbackRing;

    class FeedbackSendPlugin : public te::Plugin
    {
    public:
        explicit FeedbackSendPlugin (te::PluginCreationInfo);
        ~FeedbackSendPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Feedback Send"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return numInputs; }
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }
        bool takesMidiInput() override                               { return true; }
        bool canBeAddedToClip() override                             { return false; }
        bool canBeAddedToRack() override                             { return false; }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

        juce::CachedValue<int> key;

    private:
        std::shared_ptr<FeedbackRing> ring;
    };

    class FeedbackReturnPlugin : public te::Plugin
    {
    public:
        explicit FeedbackReturnPlugin (te::PluginCreationInfo);
        ~FeedbackReturnPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Feedback Return"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }
        bool takesMidiInput() override                               { return true; }
        bool producesAudioWhenNoAudioInput() override                { return true; }
        bool canBeAddedToClip() override                             { return false; }
        bool canBeAddedToRack() override                             { return false; }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

        // Smallest delay in ms (one block) — 0 until the first initialise
        double minDelayMs() const;

        juce::CachedValue<int> key;
        juce::CachedValue<float> level, delayMs;

        // Automatable (song time): hang on level/delayMs. Set only via
        // setParameter — a directly set CachedValue does not reach the
        // parameter.
        te::AutomatableParameter::Ptr levelParam, delayParam;

    private:
        std::shared_ptr<FeedbackRing> ring;
        juce::int64 readPos = 0;
        double sampleRate = 44100.0;
        int blockSize = 0;
    };

    // Register at engine start (before the first load of an edit).
    void registerFeedbackPlugins (te::Engine&);

    constexpr double maxFeedbackDelayMs = 2000.0;
}
