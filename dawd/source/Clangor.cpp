#include "Clangor.h"

namespace dawd
{
    const char* ClangorPlugin::xmlTypeName = "dawdClangor";

    namespace
    {
        // Order of clangor::Source
        const juce::StringArray sources { "Tone", "Radio", "Follow", "Key" };
        const juce::StringArray receivers { "Envelope", "Sync" };
        const juce::StringArray offOn { "Off", "On" };

        // Range on a log scale (normalised 0..1 <-> lo..hi)
        juce::NormalisableRange<float> logRange (float lo, float hi)
        {
            return { lo, hi,
                     [] (float a, float b, float v) { return a * std::pow (b / a, v); },
                     [] (float a, float b, float v) { return std::log (v / a) / std::log (b / a); },
                     [] (float a, float b, float v) { return juce::jlimit (a, b, v); } };
        }

        // Both ways from 0 Hz in the middle, fine around it: a quarter turn is 5 Hz
        juce::NormalisableRange<float> shiftRange()
        {
            return { -5000.0f, 5000.0f,
                     [] (float, float b, float v) { const float x = 2.0f * v - 1.0f; return b * x * x * x * x * x; },
                     [] (float, float b, float v) { return 0.5f + 0.5f * std::copysign (std::pow (std::abs (v / b), 0.2f), v); },
                     [] (float a, float b, float v) { return juce::jlimit (a, b, v); } };
        }

        juce::String percent (float v) { return juce::String (juce::roundToInt (v)) + " %"; }

        juce::String hertz (float v)
        {
            const float size = std::abs (v);
            return (size < 100.0f ? juce::String (v, size < 10.0f ? 2 : 1) : juce::String (juce::roundToInt (v))) + " Hz";
        }

        std::function<juce::String (float)> number (int decimals, juce::String unit)
        {
            return [decimals, unit] (float v) { return juce::String (v, decimals) + unit; };
        }

        // Choice parameter: index <-> name
        std::function<juce::String (float)> choiceText (juce::StringArray names)
        {
            return [names] (float v) { return names[juce::jlimit (0, names.size() - 1, juce::roundToInt (v))]; };
        }

        std::function<float (const juce::String&)> choiceValue (juce::StringArray names)
        {
            return [names] (const juce::String& t) {
                const int i = names.indexOf (t.trim(), true);
                return (float) juce::jmax (0, i >= 0 ? i : t.getIntValue());
            };
        }
    }

    ClangorPlugin::ClangorPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        auto add = [this] (Knob& k, const char* id, const char* name, float start, juce::NormalisableRange<float> range,
                           std::function<juce::String (float)> text, std::function<float (const juce::String&)> value = nullptr) {
            k.value.referTo (state, id, getUndoManager(), start);
            k.param = addParam (id, name, range, text, value);
            k.param->attachToCurrentValue (k.value);
        };
        auto choice = [&add] (Knob& k, const char* id, const char* name, int start, const juce::StringArray& names) {
            add (k, id, name, (float) start, { 0.0f, (float) names.size() - 1.0f, 1.0f }, choiceText (names), choiceValue (names));
        };

        choice (source, "carrier", "Source", 0, sources);
        add (morph, "morph", "Morph", 50.0f, { 0.0f, 100.0f }, percent);
        add (edge, "edge", "Edge", 0.0f, { 0.0f, 100.0f }, percent);
        add (regen, "regen", "Regen", 0.0f, { 0.0f, 100.0f }, percent);
        add (blend, "blend", "Blend", 100.0f, { 0.0f, 100.0f }, percent);
        add (shift, "shift", "Shift", 100.0f, shiftRange(), hertz);
        add (guard, "guard", "Guard", 0.0f, { 0.0f, 100.0f }, percent);
        add (turn, "turn", "Turn", 0.0f, { -90.0f, 90.0f }, [] (float v) { return juce::String (juce::roundToInt (v)) + " deg"; });
        add (station, "station", "Station", 26600.0f, logRange (2640.0f, 26600.0f), hertz);
        add (dial, "dial", "Dial", 0.0f, { -2.0f, 2.0f }, number (2, " oct"));
        add (band, "band", "Band", 1.05f, { 0.1f, 2.0f }, number (2, " oct"));
        choice (receiver, "receiver", "Receiver", 0, receivers);
        choice (squelch, "squelch", "Squelch", 0, offOn);
        choice (focus, "focus", "Focus", 0, offOn);
        add (focusFreq, "focusFreq", "Focus Freq", 800.0f, logRange (58.0f, 11200.0f), hertz);
        add (body, "body", "Body", 50.0f, { 0.0f, 100.0f }, percent);
        add (hold, "hold", "Hold", 50.0f, { 0.0f, 100.0f }, percent);
    }

    ClangorPlugin::~ClangorPlugin()
    {
        notifyListenersOfDeletion();

        for (auto* k : knobs())
            k->param->detachFromCurrentValue();
    }

    void ClangorPlugin::getChannelNames (juce::StringArray* ins, juce::StringArray* outs)
    {
        te::Plugin::getChannelNames (ins, outs);

        // the pins after the outputs are the sidechain (Sidechain.h)
        if (ins != nullptr)
            ins->addArray ({ "Key Left", "Key Right" });
    }

    double ClangorPlugin::getLatencySeconds()
    {
        return clangor::Processor::latencySamples / sampleRate;
    }

    void ClangorPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        processor.prepare (sampleRate);
    }

    void ClangorPlugin::deinitialise() {}

    void ClangorPlugin::reset()
    {
        processor.reset();
    }

    void ClangorPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        clangor::Settings s;
        s.source = (clangor::Source) source.index();
        s.morph = morph.get() / 100.0;
        s.edge = edge.get() / 100.0;
        s.regen = regen.get() / 100.0;
        s.blend = blend.get() / 100.0;
        s.shiftHz = shift.get();
        s.guard = guard.get() / 100.0;
        s.turn = turn.get();
        s.stationHz = station.get();
        s.dial = dial.get();
        s.band = band.get();
        s.sync = receiver.index() == 1;
        s.squelch = squelch.index() == 1;
        s.focusOn = focus.index() == 1;
        s.focusHz = focusFreq.get();
        s.body = body.get() / 100.0;
        s.hold = hold.get() / 100.0;
        processor.setSettings (s);

        const int chans = fc.destBuffer->getNumChannels();
        std::array<float*, 2> data {};
        std::array<const float*, 2> key {};

        for (int c = 0; c < 2; ++c)
        {
            data[(size_t) c] = c < chans ? fc.destBuffer->getWritePointer (c, fc.bufferStartSample) : nullptr;
            key[(size_t) c] = c + 2 < chans ? fc.destBuffer->getReadPointer (c + 2, fc.bufferStartSample) : nullptr;
        }

        if (key[1] == nullptr)
            key[1] = key[0];

        processor.process (data.data(), juce::jmin (chans, 2), fc.bufferNumSamples, key[0] != nullptr ? key.data() : nullptr);
    }

    void ClangorPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto* k : knobs())
        {
            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }
    }

    void registerClangorPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<ClangorPlugin>();
    }
}
