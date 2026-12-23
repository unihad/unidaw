#pragma once

#include "Dawd.h"
#include "RippleDsp.h"

// Ripple (built-in "Ripple"): tremolo locked to the song. Rate is a note
// value (one pulse each) or Free with Speed in Hz; Shape is the gain over
// one pulse; Depth, Swing, Accent
// (groups of four pulses), Spread (right side ahead of the left) and Shift
// form the pattern. A detector on the input (Threshold, Rise, Fall,
// Detector Level|Gate) can change the rate (Rate Follow) and the depth
// (Depth Follow). Level is the gain into a clipper at full scale. The
// signal path is in RippleDsp.h; the plugin reports its latency.
namespace dawd
{
    class RipplePlugin : public te::Plugin
    {
    public:
        explicit RipplePlugin (te::PluginCreationInfo);
        ~RipplePlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Ripple"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return numInputs; }
        double getLatencySeconds() override;
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override;
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

        juce::CachedValue<float> rate, speed, shape, depth, swing, accent, spread, shift, rateFollow, depthFollow, threshold, rise, fall, detector, level;
        te::AutomatableParameter::Ptr rateParam, speedParam, shapeParam, depthParam, swingParam, accentParam, spreadParam, shiftParam,
                                      rateFollowParam, depthFollowParam, thresholdParam, riseParam, fallParam, detectorParam, levelParam;

    private:
        double sampleRate = 44100.0;
        ripple::Processor processor;
        int channels = 0;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;
        double freeSteps = 0.0, freeNext = -1.0;   // Rate Free: pulses so far, song time expected next

        ripple::Position positionFor (const te::PluginRenderContext&);
        std::vector<te::AutomatableParameter::Ptr> allParams() const;
    };

    void registerRipplePlugin (te::Engine&);
}
