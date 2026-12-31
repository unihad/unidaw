#pragma once

#include "Dawd.h"
#include "SwayDsp.h"

// Sway (built-in "Sway"): auto panner. Motion is the path (sweeps, steps,
// random places, or a move per hit of the signal), Rate a note value locked
// to the song or Free with Speed in Hz; Center, Span and Glide shape the
// path, Swing and Shift its timing. A follower on the input (Threshold,
// Rise, Fall, Detector Level|Gate) can change speed, center and span. Level
// is the gain into a clipper at full scale, Blend mixes the dry input back.
// The signal path is in SwayDsp.h; the plugin reports its latency.
namespace dawd
{
    class SwayPlugin : public te::Plugin
    {
    public:
        explicit SwayPlugin (te::PluginCreationInfo);
        ~SwayPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Sway"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getLatencySeconds() override;
        BusLayout getBusses() const override                         { return BusLayout::singlePassThrough(); }

        void initialise (const te::PluginInitialisationInfo&) override;
        void deinitialise() override;
        void reset() override;
        void applyToBuffer (const te::PluginRenderContext&) override;
        void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    private:
        // One knob: value in the state and its parameter
        struct Knob
        {
            juce::CachedValue<float> value;
            te::AutomatableParameter::Ptr param;

            float get() const { return param->getCurrentValue(); }   // follows the automation
        };

        Knob motion, rate, speed, center, span, glide, swing, shift, steps, hits, hitLevel, hitLowCut,
             rateFollow, centerFollow, spanFollow, threshold, rise, fall, detector, level, blend;

        std::vector<Knob*> knobs()
        {
            return { &motion, &rate, &speed, &center, &span, &glide, &swing, &shift, &steps, &hits, &hitLevel, &hitLowCut,
                     &rateFollow, &centerFollow, &spanFollow, &threshold, &rise, &fall, &detector, &level, &blend };
        }

        double sampleRate = 44100.0;
        sway::Processor processor;
        int channels = 0;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;
        double freePulses = 0.0, freeNext = -1.0;   // Rate Free: pulses so far, song time expected next

        sway::Position positionFor (const te::PluginRenderContext&);
    };

    void registerSwayPlugin (te::Engine&);
}
