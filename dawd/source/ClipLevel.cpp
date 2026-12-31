#include "ClipLevel.h"
#include "Routing.h"

#include <map>

namespace dawd
{
    namespace
    {
        const juce::Identifier levelDbProp ("dawdLevelDb");
        const juce::Identifier ownerProp ("dawdLevelOwner");
        constexpr double rampSeconds = 0.005;   // before each clip start
    }

    //==============================================================================
    const char* ClipLevelPlugin::xmlTypeName = "dawdClipLevel";

    ClipLevelPlugin::ClipLevelPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
    }

    ClipLevelPlugin::~ClipLevelPlugin()
    {
        notifyListenersOfDeletion();
    }

    void ClipLevelPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
    }

    void ClipLevelPlugin::setSteps (std::vector<Step> s)
    {
        auto next = std::make_shared<const std::vector<Step>> (std::move (s));
        const juce::SpinLock::ScopedLockType l (lock);
        steps = std::move (next);
    }

    namespace
    {
        float gainOf (const std::vector<ClipLevelPlugin::Step>& steps, double t)
        {
            // Last step whose ramp has begun
            auto it = std::upper_bound (steps.begin(), steps.end(), t,
                                        [] (double x, const ClipLevelPlugin::Step& s) { return x < s.start - rampSeconds; });

            if (it == steps.begin())
                return 1.0f;

            auto& s = *(it - 1);

            if (t >= s.start)
                return s.gain;

            const float before = it - 1 == steps.begin() ? 1.0f : (it - 2)->gain;
            const float frac = (float) juce::jlimit (0.0, 1.0, (t - (s.start - rampSeconds)) / rampSeconds);
            return before + (s.gain - before) * frac;
        }
    }

    float ClipLevelPlugin::gainAt (double seconds) const
    {
        std::shared_ptr<const std::vector<Step>> s;
        {
            const juce::SpinLock::ScopedLockType l (lock);
            s = steps;
        }
        return s != nullptr ? gainOf (*s, seconds) : 1.0f;
    }

    void ClipLevelPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        std::shared_ptr<const std::vector<Step>> s;
        {
            const juce::SpinLock::ScopedLockType l (lock);
            s = steps;
        }

        if (s == nullptr || s->empty())
            return;

        const double start = fc.editTime.getStart().inSeconds();
        const int chans = fc.destBuffer->getNumChannels();
        const float g0 = gainOf (*s, start), g1 = gainOf (*s, start + fc.bufferNumSamples / sampleRate);

        // Steady over the block: one gain; otherwise per sample (ramp, step)
        if (g0 == g1 && gainOf (*s, start + 0.5 * fc.bufferNumSamples / sampleRate) == g0)
        {
            if (g0 != 1.0f)
                for (int c = 0; c < chans; ++c)
                    fc.destBuffer->applyGain (c, fc.bufferStartSample, fc.bufferNumSamples, g0);

            return;
        }

        for (int i = 0; i < fc.bufferNumSamples; ++i)
        {
            const float g = gainOf (*s, start + i / sampleRate);

            for (int c = 0; c < chans; ++c)
                fc.destBuffer->getWritePointer (c, fc.bufferStartSample)[i] *= g;
        }
    }

    void registerClipLevelPlugin (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<ClipLevelPlugin>();
    }

    //==============================================================================
    double midiClipLevelDb (te::MidiClip& clip)
    {
        return clip.state.hasProperty (levelDbProp) ? (double) clip.state.getProperty (levelDbProp) : (double) clip.getVolumeDb();
    }

    void setMidiClipLevelDb (te::MidiClip& clip, double db)
    {
        clip.setVolumeDb (0.0f);   // older projects scaled the velocities

        if (db == 0.0)
            clip.state.removeProperty (levelDbProp, nullptr);
        else
            clip.state.setProperty (levelDbProp, db, nullptr);
    }

    juce::String clipLevelBlocker (te::Edit& edit, te::AudioTrack& track)
    {
        auto* group = laneGroupOf (track) != nullptr ? laneGroupOf (track) : &track;
        juce::StringArray shared;
        juce::String inst;
        faderTrackOf (edit, *group, &shared, &inst);

        if (inst.isNotEmpty() && ! shared.isEmpty())
            return "the instrument " + inst + " also plays " + shared.joinIntoString (", ")
                   + juce::String::fromUTF8 (" — a clip level behind it would change those too; use velocity or the track fader");

        return {};
    }

    void syncClipLevels (te::Edit& edit)
    {
        struct Want { juce::String owner; std::vector<ClipLevelPlugin::Step> steps; bool placed = false; };
        std::map<te::AudioTrack*, Want> wanted;   // instrument module -> its level
        auto tracks = userTracks (edit);

        for (auto* g : tracks)
        {
            if (laneGroupOf (*g) != nullptr || ! isMidiTrack (*g))
                continue;

            Want w;
            bool any = false;

            for (auto* t : tracks)
                if ((t == g || laneGroupOf (*t) == g) && ! t->isMuted (false))
                    for (auto* c : t->getClips())
                        if (auto* mc = dynamic_cast<te::MidiClip*> (c); mc != nullptr && ! mc->isMuted())
                        {
                            const double db = mc->state.getProperty (levelDbProp, 0.0);
                            any = any || db != 0.0;
                            w.steps.push_back ({ mc->getPosition().getStart().inSeconds(), (float) juce::Decibels::decibelsToGain (db, -100.0) });
                        }

            if (! any || clipLevelBlocker (edit, *g).isNotEmpty())
                continue;

            juce::String inst;
            faderTrackOf (edit, *g, nullptr, &inst);

            if (auto stack = layerStackOf (edit, trackNodeId (edit, *g)))
                inst = stack->sum;   // instrument layers: once, behind all of them

            auto* m = inst.isNotEmpty() ? findModuleTrack (edit, inst) : nullptr;

            if (m == nullptr || (moduleRackOf (*m) == nullptr && modulePlugin (*m) == nullptr))
                continue;

            std::sort (w.steps.begin(), w.steps.end(), [] (auto& a, auto& b) { return a.start < b.start; });
            w.owner = g->itemID.toString();
            wanted[m] = std::move (w);
        }

        for (auto* m : te::getAudioTracks (edit))   // scan only, no indexes
            for (auto* p : m->pluginList.getPlugins())
                if (auto* level = dynamic_cast<ClipLevelPlugin*> (p))
                {
                    auto it = wanted.find (m);

                    if (it == wanted.end() || it->second.placed)
                    {
                        level->deleteFromParent();
                        continue;
                    }

                    level->state.setProperty (ownerProp, it->second.owner, nullptr);
                    level->setSteps (it->second.steps);
                    it->second.placed = true;
                }

        for (auto& [m, w] : wanted)
        {
            if (w.placed)
                continue;

            juce::ValueTree st (te::IDs::PLUGIN);
            st.setProperty (te::IDs::type, ClipLevelPlugin::xmlTypeName, nullptr);
            st.setProperty (ownerProp, w.owner, nullptr);

            // Right behind the instrument, before effects, fader and sends
            te::Plugin* inst = moduleRackOf (*m);

            if (inst == nullptr)
                inst = modulePlugin (*m);

            if (auto p = m->pluginList.insertPlugin (st, m->pluginList.indexOf (inst) + 1))
                if (auto* level = dynamic_cast<ClipLevelPlugin*> (p.get()))
                    level->setSteps (w.steps);
        }
    }
}
