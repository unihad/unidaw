#pragma once

#include "Dawd.h"
#include "RefrainDsp.h"

// Refrain (built-in "Refrain"): echo in 31 machines (tape, bucket, oil,
// radio, digital ...). Layout is Single (one time), Dual (left and right on
// their own time), Bounce (left, then right) or Rhythm (a pattern of up to
// 16 taps that comes back after a bar). Sync sets a time as a note value of
// the song, Free takes it from Time. Repeats feeds the echoes back, Drive
// pushes the machine, Thin and Dark take low and high end out of the
// echoes, Swing, Lag and Scatter shift them. The signal path is in
// RefrainDsp.h; the plugin has no latency.
namespace dawd
{
    class RefrainPlugin : public te::Plugin
    {
    public:
        explicit RefrainPlugin (te::PluginCreationInfo);
        ~RefrainPlugin() override;

        static const char* xmlTypeName;

        juce::String getName() const override                        { return "Refrain"; }
        juce::String getPluginType() override                        { return xmlTypeName; }
        juce::String getSelectableDescription() override             { return getName(); }
        int getNumOutputChannelsGivenInputs (int numInputs) override { return juce::jmax (2, numInputs); }
        double getTailLength() const override;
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

        Knob machine, layout, sync1, time1, sync2, time2, repeats, drive, thin, dark, swing, lag, scatter,
             steps, fade, push, level, blend;

        std::vector<Knob*> knobs()
        {
            return { &machine, &layout, &sync1, &time1, &sync2, &time2, &repeats, &drive, &thin, &dark, &swing, &lag, &scatter,
                     &steps, &fade, &push, &level, &blend };
        }

        double sampleRate = 44100.0;
        refrain::Processor processor;
        std::unique_ptr<te::tempo::Sequence::Position> songPosition;

        double timeMs (const Knob& sync, const Knob& time, double quarterMs) const;
        refrain::Settings settings (double quarterMs, double quartersPerBar) const;
    };

    void registerRefrainPlugin (te::Engine&);
}
