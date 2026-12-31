#include "Automation.h"
#include "ClipChain.h"
#include "PluginSettings.h"
#include "Routing.h"
#include "Feedback.h"

namespace dawd
{
    namespace
    {
        constexpr double minDb = -100.0, maxDb = 6.0;

        double round4 (double v)  { return std::round (v * 10000.0) / 10000.0; }

        // Non-ASCII literals explicitly as UTF-8 (else Latin-1)
        const juce::String dot = juce::String::fromUTF8 (" · ");
        const juce::String arrow = juce::String::fromUTF8 (" → ");
        const juce::String loop = juce::String::fromUTF8 (" ↺ ");

        float levelToFader (double level)
        {
            return te::decibelsToVolumeFaderPosition ((float) juce::Decibels::gainToDecibels (level, minDb));
        }

        double faderToLevel (float pos)
        {
            auto db = (double) te::volumeFaderPositionToDB (pos);
            return db <= minDb ? 0.0 : juce::Decibels::decibelsToGain (db, minDb);
        }

        AutomationTarget fail (const juce::String& id, const juce::String& error)
        {
            AutomationTarget t;
            t.id = id;
            t.error = error;
            return t;
        }

        using NodeNames = std::map<juce::String, juce::String>;   // nodeNames (Routing.h)

        juce::String nameOf (const NodeNames& names, const juce::String& node)
        {
            auto n = names.find (node);
            return n == names.end() || n->second.isEmpty() ? node : n->second;
        }

        AutomationTarget::Binding identity (te::AutomatableParameter* p)
        {
            return { p, [] (double v) { return (float) v; } };
        }

        AutomationTarget::Binding normalised (te::AutomatableParameter* p)
        {
            return { p, [p] (double v) { return p->valueRange.convertFrom0to1 ((float) v); } };
        }

        // Volume/pan of a fader (track or group)
        AutomationTarget faderTarget (const juce::String& id, const juce::String& name, te::VolumeAndPanPlugin& vol,
                                      const juce::String& key, const juce::String& what)
        {
            AutomationTarget t;
            t.id = id;

            if (key == "volume")
            {
                t.label = name + dot + "Volume";
                t.unit = "dB";
                t.min = minDb;
                t.max = maxDb;
                t.bindings.push_back ({ vol.volParam.get(), [] (double db) { return te::decibelsToVolumeFaderPosition ((float) db); } });
                t.fromParam = [] (float pos) { return juce::jmax (minDb, (double) te::volumeFaderPositionToDB (pos)); };
                return t;
            }

            if (key == "pan")
            {
                t.label = name + dot + "Pan";
                t.min = -1.0;
                t.max = 1.0;
                t.bindings.push_back (identity (vol.panParam.get()));
                t.fromParam = [] (float v) { return (double) v; };
                return t;
            }

            return fail (id, "unknown " + what + " parameter: " + key + " (volume, pan)");
        }

        AutomationTarget trackTarget (te::Edit& edit, const juce::String& id, const juce::String& node, const juce::String& key)
        {
            auto num = node.substring (1);
            auto tracks = userTracks (edit);

            if (! num.containsOnly ("0123456789") || num.isEmpty() || num.getIntValue() >= tracks.size())
                return fail (id, "no such track: " + node);

            auto* track = tracks[num.getIntValue()];
            // MIDI tracks: volume/pan at the output of their instrument
            auto* faderTrack = faderTrackOf (edit, *track);

            if (faderTrack == nullptr)
                return fail (id, "MIDI track " + node + " is not routed through an instrument");

            auto* vol = faderTrack->getVolumePlugin();

            if (vol == nullptr)
                return fail (id, "track has no volume");

            return faderTarget (id, track->getName(), *vol, key, "track");
        }

        // Group g<N>: the fader after its own chain (groupFaderOf),
        // moves with it as with tracks (syncFaders)
        AutomationTarget groupTarget (te::Edit& edit, const juce::String& id, const juce::String& node, const juce::String& key)
        {
            auto* group = groupIdFor (edit, node) == node ? findGroupTrack (edit, node) : nullptr;

            if (group == nullptr)
                return fail (id, "no such group: " + node);

            auto* fader = groupFaderOf (edit, *group);
            auto* vol = fader != nullptr ? fader->getVolumePlugin() : nullptr;

            if (vol == nullptr)
                return fail (id, "group has no volume");

            return faderTarget (id, moduleLabel (*group), *vol, key, "group");
        }

        // known: the parameter for key, already resolved (listAutomationTargets) —
        // else findParameter searches all names, one pass per target
        AutomationTarget moduleTarget (te::Edit& edit, const juce::String& id, const juce::String& node, const juce::String& key,
                                       const NodeNames& names, te::AutomatableParameter* known = nullptr)
        {
            auto* track = findModuleTrack (edit, node);

            if (track == nullptr)
                return fail (id, "no such plugin: " + node);

            auto* plugin = modulePlugin (*track);

            if (plugin == nullptr)
                return fail (id, "no such plugin: " + node);

            AutomationTarget t;
            t.id = id;

            if (key == "wet")
            {
                if (findRouteNode (edit, node).cls == "midiFx")
                    return fail (id, "midi plugins have no wet/dry");

                auto* rack = moduleRackOf (*track);

                if (rack == nullptr)
                    return fail (id, "plugin has no rack");

                // One knob like setWet: the rest continues dry
                t.label = nameOf (names, node) + dot + "Wet";
                t.bindings.push_back (identity (rack->wetGain.get()));
                t.bindings.push_back ({ rack->dryGain.get(), [] (double v) { return (float) (1.0 - v); } });
                t.fromParam = [] (float v) { return (double) v; };
                return t;
            }

            auto* found = known != nullptr ? known : findParameter (*plugin, key);

            if (found == nullptr)
                return fail (id, "no such parameter: " + key);

            t.label = nameOf (names, node) + dot + key;
            t.bindings.push_back (normalised (found));
            t.fromParam = [found] (float v) { return (double) found->valueRange.convertTo0to1 (v); };
            t.fromReal = [found] (double real, double& value)
            {
                float n = 0.0f;
                auto err = valueForReal (*found, real, n);
                value = n;
                return err;
            };

            // Linked instances follow (same parameter name)
            for (auto* m : linkedModules (edit, node))
                if (auto* lp = modulePlugin (*m))
                    if (auto* q = findParameter (*lp, key))
                        t.bindings.push_back (normalised (q));

            return t;
        }

        // Plugin at a clip (ClipChain.h): parameters like a module, without
        // wet and without linked instances
        AutomationTarget clipPluginTarget (te::Edit& edit, const juce::String& id, const juce::String& node, const juce::String& key,
                                           const NodeNames& names, te::AutomatableParameter* known = nullptr)
        {
            auto* plugin = findClipPlugin (edit, node);

            if (plugin == nullptr)
                return fail (id, "no such plugin: " + node);

            if (key == "wet")
                return fail (id, "clip plugins have no wet/dry");

            auto* found = known != nullptr ? known : findParameter (*plugin, key);

            if (found == nullptr)
                return fail (id, "no such parameter: " + key);

            AutomationTarget t;
            t.id = id;
            t.label = nameOf (names, node) + dot + key;
            t.bindings.push_back (normalised (found));
            t.fromParam = [found] (float v) { return (double) found->valueRange.convertTo0to1 (v); };
            t.fromReal = [found] (double real, double& value)
            {
                float n = 0.0f;
                auto err = valueForReal (*found, real, n);
                value = n;
                return err;
            };

            return t;
        }

        AutomationTarget edgeTarget (te::Edit& edit, const juce::String& id, const juce::String& from, const juce::String& to,
                                     const NodeNames& names)
        {
            auto* send = edgeSend (edit, from, to);

            if (send == nullptr)
                return fail (id, "not connected");

            AutomationTarget t;
            t.id = id;
            t.label = nameOf (names, from) + arrow + nameOf (names, to) + dot + "Level";
            t.bindings.push_back ({ send->gain.get(), [] (double v) { return levelToFader (v); } });
            t.fromParam = [] (float pos) { return faderToLevel (pos); };
            return t;
        }

        AutomationTarget feedbackTarget (te::Edit& edit, const juce::String& id, const juce::String& from,
                                         const juce::String& to, const juce::String& key, const NodeNames& names)
        {
            auto* ret = feedbackReturn (edit, from, to);

            if (ret == nullptr)
                return fail (id, "not connected");

            AutomationTarget t;
            t.id = id;
            t.fromParam = [] (float v) { return (double) v; };

            if (key == "level")
            {
                t.label = nameOf (names, from) + loop + nameOf (names, to) + dot + "Feedback";
                t.bindings.push_back (identity (ret->levelParam.get()));
                return t;
            }

            if (key == "delayMs")
            {
                t.label = nameOf (names, from) + loop + nameOf (names, to) + dot + "Delay";
                t.unit = "ms";
                t.max = maxFeedbackDelayMs;
                t.bindings.push_back (identity (ret->delayParam.get()));
                return t;
            }

            return fail (id, "unknown feedback parameter: " + key + " (level, delayMs)");
        }

        // Raw points of the curve: time (s), parameter value
        struct RawPoint { double time; float value; };

        // ---- Modifier (LFO, Step) --------------------------------------

        const juce::StringArray typeNames { "lfo", "step" };

        const juce::StringArray waveNames { "sine", "triangle", "sawUp", "sawDown", "square", "steps4Up",
                                            "steps4Down", "steps8Up", "steps8Down", "random", "noise" };

        // Note values in the order of te::ModifierCommon::RateType (from fourBars)
        const juce::StringArray rateNames { "4 bars", "2 bars", "1 bar", "1/2T", "1/2", "1/2D", "1/4T", "1/4", "1/4D",
                                            "1/8T", "1/8", "1/8D", "1/16T", "1/16", "1/16D", "1/32T", "1/32", "1/32D",
                                            "1/64T", "1/64", "1/64D" };

        int rateTypeOf (const juce::String& text)   // RateType or -1
        {
            auto key = text.removeCharacters (" ").toLowerCase();

            for (int i = 0; i < rateNames.size(); ++i)
                if (rateNames[i].removeCharacters (" ").toLowerCase() == key)
                    return i + (int) te::ModifierCommon::fourBars;

            return -1;
        }

        bool isNumber (const juce::var& v)   { return v.isDouble() || v.isInt() || v.isInt64(); }

        // Steps of the step modifier: 2..64 values -1..1 (engine limits)
        bool validSteps (const juce::var& v)
        {
            auto* arr = v.getArray();

            if (arr == nullptr || arr->size() < 2 || arr->size() > te::StepModifier::maxNumSteps)
                return false;

            for (auto& x : *arr)
                if (! isNumber (x) || (double) x < -1.0 || (double) x > 1.0)
                    return false;

            return true;
        }

        // LFO or step of the engine (dawd does not touch other types)
        te::Modifier* sourceOf (te::Edit& edit, const juce::ValueTree& assignment)
        {
            auto* m = te::findModifierForID (edit, te::EditItemID::fromProperty (assignment, te::IDs::source)).get();
            return dynamic_cast<te::LFOModifier*> (m) != nullptr || dynamic_cast<te::StepModifier*> (m) != nullptr ? m : nullptr;
        }

        juce::String typeOf (te::Modifier& m)
        {
            return dynamic_cast<te::StepModifier*> (&m) != nullptr ? "step" : "lfo";
        }

        // The assignment is in the plugin state — without creating the engine's
        // source list (it costs per parameter; Surge has 778). An
        // assignment whose modifier is gone (module of a linked instance
        // deleted) does not count.
        juce::ValueTree assignmentState (te::AutomatableParameter& p)
        {
            if (auto* plugin = p.getPlugin())
                for (auto c : plugin->state.getChildWithName (te::IDs::MODIFIERASSIGNMENTS))
                    if ((c.hasType (te::IDs::LFO) || c.hasType (te::IDs::STEP)) && c[te::IDs::paramID].toString() == p.paramID
                        && sourceOf (p.getEdit(), c) != nullptr)
                        return c;

            return {};
        }

        te::Modifier* modifierOf (te::AutomatableParameter& p)
        {
            auto a = assignmentState (p);
            return a.isValid() ? sourceOf (p.getEdit(), a) : nullptr;
        }

        // Track whose ModifierList carries the modifier: that of the plugin, for
        // a plugin in the rack of a module the module track
        te::AudioTrack* modifierTrackFor (te::Edit& edit, te::AutomatableParameter& p)
        {
            auto* plugin = p.getPlugin();

            if (plugin == nullptr)
                return nullptr;

            if (auto* t = dynamic_cast<te::AudioTrack*> (plugin->getOwnerTrack()))
                return t;

            if (auto rack = plugin->getOwnerRackType())
                for (auto* t : te::getAudioTracks (edit))
                    if (auto* ri = moduleRackOf (*t); ri != nullptr && ri->type == rack)
                        return t;

            return nullptr;
        }

        // dry (= 1 - wet) runs against the control: sign of the binding
        float signOf (const AutomationTarget::Binding& b, const AutomationTarget& t)
        {
            auto& r = b.param->valueRange;
            return r.convertTo0to1 (b.toParam (t.max)) >= r.convertTo0to1 (b.toParam (t.min)) ? 1.0f : -1.0f;
        }

        void assign (te::AutomatableParameter& p, te::Modifier& m, float value)
        {
            for (auto a : p.getAssignments())
                if (a->isForModifierSource (m))
                {
                    a->value = value;
                    return;
                }

            p.addModifier (m, value);
        }

        void removeModifier (te::Edit& edit, te::Modifier& m)
        {
            // Assignments of all plugins (also linked instances), then the modifier
            for (auto* plugin : te::getAllPlugins (edit, true))
            {
                auto list = plugin->state.getChildWithName (te::IDs::MODIFIERASSIGNMENTS);

                for (int i = list.getNumChildren(); --i >= 0;)
                    if (te::EditItemID::fromProperty (list.getChild (i), te::IDs::source) == m.itemID)
                        list.removeChild (i, nullptr);
            }

            m.state.getParent().removeChild (m.state, nullptr);
        }

        te::Modifier* createModifier (te::Edit& edit, te::AutomatableParameter& primary, const juce::String& type)
        {
            auto* track = modifierTrackFor (edit, primary);

            if (track == nullptr || track->getModifierList() == nullptr)
                return nullptr;

            auto* m = track->getModifierList()->insertModifier (juce::ValueTree (type == "step" ? te::IDs::STEP : te::IDs::LFO), -1, nullptr).get();

            // At the transport (phase/step from the song time), depth in the assignment
            if (auto* lfo = dynamic_cast<te::LFOModifier*> (m))
            {
                // -1..1
                lfo->syncTypeParam->setParameter ((float) te::ModifierCommon::transport, juce::sendNotification);
                lfo->bipolarParam->setParameter (1.0f, juce::sendNotification);
                lfo->depthParam->setParameter (1.0f, juce::sendNotification);
                lfo->offsetParam->setParameter (0.0f, juce::sendNotification);
                lfo->waveParam->setParameter ((float) te::LFOModifier::waveSine, juce::sendNotification);
                lfo->rateTypeParam->setParameter ((float) te::ModifierCommon::quarter, juce::sendNotification);
                lfo->rateParam->setParameter (1.0f, juce::sendNotification);
                lfo->phaseParam->setParameter (0.0f, juce::sendNotification);
                return lfo;
            }

            if (auto* step = dynamic_cast<te::StepModifier*> (m))
            {
                // Steps -1..1 unchanged, one step per 1/16
                step->syncTypeParam->setParameter ((float) te::ModifierCommon::transport, juce::sendNotification);
                step->depthParam->setParameter (1.0f, juce::sendNotification);
                step->rateTypeParam->setParameter ((float) te::ModifierCommon::sixteenth, juce::sendNotification);
                step->rateParam->setParameter (1.0f, juce::sendNotification);
                return step;
            }

            return nullptr;
        }

        // Rate: note value (at the tempo) or Hz — LFO: one period, step: one step
        void applyRate (te::AutomatableParameter& rateType, te::AutomatableParameter& rateParam, const juce::var& rate)
        {
            if (rate.isString())
            {
                rateType.setParameter ((float) rateTypeOf (rate.toString()), juce::sendNotification);
                rateParam.setParameter (1.0f, juce::sendNotification);
            }
            else
            {
                rateType.setParameter ((float) te::ModifierCommon::hertz, juce::sendNotification);
                rateParam.setParameter ((float) (double) rate, juce::sendNotification);
            }
        }

        juce::var rateOf (te::AutomatableParameter& rateType, te::AutomatableParameter& rateParam)
        {
            auto type = juce::roundToInt (rateType.getCurrentValue());
            return type == te::ModifierCommon::hertz ? juce::var (round4 (rateParam.getCurrentValue()))
                                                     : juce::var (rateNames[type - (int) te::ModifierCommon::fourBars]);
        }

        // Settings onto a modifier (checked with validateModifier)
        void applySettings (te::Modifier& m, const juce::var& s)
        {
            if (auto* lfo = dynamic_cast<te::LFOModifier*> (&m))
            {
                if (s.hasProperty ("wave"))
                    lfo->waveParam->setParameter ((float) waveNames.indexOf (s["wave"].toString(), true), juce::sendNotification);

                if (s.hasProperty ("rate"))
                    applyRate (*lfo->rateTypeParam, *lfo->rateParam, s["rate"]);

                if (s.hasProperty ("phase"))
                    lfo->phaseParam->setParameter ((float) (double) s["phase"], juce::sendNotification);
            }

            if (auto* step = dynamic_cast<te::StepModifier*> (&m))
            {
                if (s.hasProperty ("rate"))
                    applyRate (*step->rateTypeParam, *step->rateParam, s["rate"]);

                if (auto* arr = s["steps"].getArray())
                {
                    step->numStepsParam->setParameter ((float) arr->size(), juce::sendNotification);

                    for (int i = 0; i < arr->size(); ++i)
                        step->setStep (i, (float) (double) arr->getReference (i));
                }
            }
        }

        float depthOf (te::AutomatableParameter& p)
        {
            return std::abs ((float) assignmentState (p).getProperty (te::IDs::value, 0.0f));
        }

        // Settings of a modifier (for moveModifier and describeModifier)
        juce::var settingsOf (te::Modifier& m, float depth)
        {
            juce::var o;

            if (auto* step = dynamic_cast<te::StepModifier*> (&m))
            {
                juce::Array<juce::var> steps;

                for (int i = 0; i < juce::roundToInt (step->numStepsParam->getCurrentValue()); ++i)
                    steps.add (round4 (step->getStep (i)));

                o = resultObj (true, { { "type", "step" },
                                       { "steps", steps },
                                       { "rate", rateOf (*step->rateTypeParam, *step->rateParam) },
                                       { "depth", round4 (depth) } });
            }
            else if (auto* lfo = dynamic_cast<te::LFOModifier*> (&m))
            {
                o = resultObj (true, { { "type", "lfo" },
                                       { "wave", waveNames[juce::roundToInt (lfo->waveParam->getCurrentValue())] },
                                       { "rate", rateOf (*lfo->rateTypeParam, *lfo->rateParam) },
                                       { "depth", round4 (depth) },
                                       { "phase", round4 (lfo->phaseParam->getCurrentValue()) } });
            }

            if (auto* obj = o.getDynamicObject())
                obj->removeProperty ("ok");

            return o;
        }
    }

    void settleModifierBase (te::AutomatableParameter& p)
    {
        // With a curve, the curve applies (setParameter would move its only point)
        if (p.getCurve().getNumPoints() > 0)
            return;

        auto* mod = modifierOf (p);

        if (mod == nullptr)
            return;

        const auto base = p.getCurrentExplicitValue();
        const auto now = p.getEdit().getTransport().getPosition();
        mod->enabledParam->setParameter (0.0f, juce::sendNotification);
        p.updateFromAutomationSources (now);    // Modifier share 0
        p.setParameter (base, juce::sendNotification);
        mod->enabledParam->setParameter (1.0f, juce::sendNotification);
    }

    namespace
    {
        float setValueOf (te::AutomatableParameter& p)
        {
            return p.getCurve().getNumPoints() > 0 ? p.getCurrentBaseValue() : p.getCurrentExplicitValue();
        }
    }

    double faderSetDb (te::VolumeAndPanPlugin& vol)
    {
        return vol.volParam != nullptr ? (double) te::volumeFaderPositionToDB (setValueOf (*vol.volParam)) : (double) vol.getVolumeDb();
    }

    double faderSetPan (te::VolumeAndPanPlugin& vol)
    {
        return vol.panParam != nullptr ? (double) setValueOf (*vol.panParam) : (double) vol.getPan();
    }

    juce::String validateModifier (const AutomationTarget& t, const juce::var& s)
    {
        // Without type the type of the existing modifier applies, new: an LFO
        auto* mod = t.bindings.empty() ? nullptr : modifierOf (*t.bindings.front().param);
        const auto current = mod != nullptr ? typeOf (*mod) : juce::String();
        const auto type = s.getProperty ("type", current.isEmpty() ? juce::String ("lfo") : current).toString();

        if (! typeNames.contains (type))
            return "unknown modifier type: " + type + " (" + typeNames.joinIntoString (", ") + ")";

        if (type == "step")
        {
            for (auto key : { "wave", "phase" })
                if (s.hasProperty (key))
                    return juce::String (key) + " is only for type lfo";

            if (s.hasProperty ("steps") ? ! validSteps (s["steps"]) : current != "step")
                return "steps must be a list of 2..64 values -1..1";
        }
        else if (s.hasProperty ("steps"))
            return "steps is only for type step";

        if (s.hasProperty ("wave") && ! waveNames.contains (s["wave"].toString(), true))
            return "wave must be one of " + waveNames.joinIntoString (", ");

        if (s.hasProperty ("rate"))
        {
            auto rate = s["rate"];
            auto ok = rate.isString() ? rateTypeOf (rate.toString()) >= 0
                                      : isNumber (rate) && (double) rate >= 0.01 && (double) rate <= 50.0;

            if (! ok)
                return "rate must be 0.01..50 (Hz) or a note value: " + rateNames.joinIntoString (", ");
        }

        for (auto key : { "depth", "phase" })
            if (s.hasProperty (key))
            {
                auto v = s[key];

                if (! isNumber (v) || (double) v < 0.0 || (double) v > 1.0)
                    return juce::String (key) + " must be 0..1";
            }

        return {};
    }

    void writeModifier (te::Edit& edit, const AutomationTarget& t, const juce::var& s)
    {
        if (t.bindings.empty())
            return;

        auto& primary = *t.bindings.front().param;
        auto* mod = modifierOf (primary);
        auto depth = mod != nullptr ? depthOf (primary) : 0.25f;
        const auto type = s.getProperty ("type", mod != nullptr ? typeOf (*mod) : juce::String ("lfo")).toString();

        // Other type: new modifier with its defaults, the depth stays
        if (mod != nullptr && typeOf (*mod) != type)
        {
            removeModifier (edit, *mod);
            mod = nullptr;
        }

        if (mod == nullptr)
            mod = createModifier (edit, primary, type);

        if (mod == nullptr)
            return;

        applySettings (*mod, s);

        if (s.hasProperty ("depth"))
            depth = (float) (double) s["depth"];

        for (auto& b : t.bindings)
            assign (*b.param, *mod, signOf (b, t) * depth);
    }

    void clearModifier (te::Edit& edit, const AutomationTarget& t)
    {
        if (! t.bindings.empty())
            if (auto* mod = modifierOf (*t.bindings.front().param))
                removeModifier (edit, *mod);
    }

    juce::var describeModifier (const AutomationTarget& t)
    {
        if (t.bindings.empty())
            return {};

        auto& b = t.bindings.front();
        auto* mod = modifierOf (*b.param);

        if (mod == nullptr)
            return {};

        auto depth = depthOf (*b.param);
        auto o = settingsOf (*mod, depth);
        auto& r = b.param->valueRange;
        // Base: the curve value at the playhead, without curve the set value
        auto base = r.convertTo0to1 (b.param->getCurve().getNumPoints() > 0 ? b.param->getCurrentBaseValue()
                                                                           : b.param->getCurrentExplicitValue());
        auto at = [&] (float n) { return round4 (juce::jlimit (t.min, t.max, t.fromParam (r.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, n))))); };
        o.getDynamicObject()->setProperty ("low", at (base - depth));
        o.getDynamicObject()->setProperty ("high", at (base + depth));
        return o;
    }

    void moveModifier (te::Edit& edit, te::AutomatableParameter& from, te::AutomatableParameter& to)
    {
        auto* mod = modifierOf (from);

        if (mod == nullptr || &from == &to)
            return;

        auto s = settingsOf (*mod, depthOf (from));
        removeModifier (edit, *mod);

        if (auto* moved = createModifier (edit, to, s["type"].toString()))
        {
            applySettings (*moved, s);
            assign (to, *moved, (float) (double) s["depth"]);
        }
    }

    static AutomationTarget resolveTarget (te::Edit& edit, const juce::String& id, const NodeNames& names)
    {
        if (id.startsWith ("edge:"))
        {
            auto rest = id.fromFirstOccurrenceOf ("edge:", false, false);

            if (! rest.contains (">"))
                return fail (id, "edge id must be edge:<from>><to>");

            return edgeTarget (edit, id, rest.upToFirstOccurrenceOf (">", false, false),
                               rest.fromFirstOccurrenceOf (">", false, false), names);
        }

        if (id.startsWith ("feedback:"))
        {
            auto rest = id.fromFirstOccurrenceOf ("feedback:", false, false);
            auto edge = rest.upToLastOccurrenceOf (".", false, false);

            if (! rest.contains (".") || ! edge.contains (">"))
                return fail (id, "feedback id must be feedback:<from>><to>.level|delayMs");

            return feedbackTarget (edit, id, edge.upToFirstOccurrenceOf (">", false, false),
                                   edge.fromFirstOccurrenceOf (">", false, false),
                                   rest.fromLastOccurrenceOf (".", false, false), names);
        }

        auto node = id.upToFirstOccurrenceOf (".", false, false);
        auto key = id.fromFirstOccurrenceOf (".", false, false);

        if (! id.contains (".") || key.isEmpty())
            return fail (id, "unknown automation target: " + id);

        if (findClipPlugin (edit, node) != nullptr)
            return clipPluginTarget (edit, id, node, key, names);

        if (node.startsWithChar ('t'))
            return trackTarget (edit, id, node, key);

        if (node.startsWithChar ('p'))
            return moduleTarget (edit, id, node, key, names);

        if (node.startsWithChar ('g'))
            return groupTarget (edit, id, node, key);

        return fail (id, "unknown automation target: " + id);
    }

    AutomationTarget findAutomationTarget (te::Edit& edit, const juce::String& id)
    {
        return resolveTarget (edit, id, nodeNames (edit));
    }

    std::vector<AutomationTarget> listAutomationTargets (te::Edit& edit, const juce::String& target, bool onlyAutomated)
    {
        const auto names = nodeNames (edit);
        juce::StringArray ids;
        std::map<juce::String, te::AutomatableParameter*> known;   // Module target -> parameter
        auto wants = [&target] (const juce::String& node) { return target.isEmpty() || node == target; };
        auto tracks = userTracks (edit);

        // A MIDI lane has no fader of its own (faderTrackOf returns the one
        // of its track) — else t0.volume also appeared as t2.volume
        // (field test 1h); audio lanes (takes) have their own
        for (int i = 0; i < tracks.size(); ++i)
            if (wants ("t" + juce::String (i)))
                if (auto* g = laneGroupOf (*tracks[i]); g == nullptr || faderTrackOf (edit, *tracks[i]) != faderTrackOf (edit, *g))
                    ids.add ("t" + juce::String (i) + ".volume"), ids.add ("t" + juce::String (i) + ".pan");

        for (auto& g : groupIds (edit))
            if (wants (g))
                ids.add (g + ".volume"), ids.add (g + ".pan");

        for (auto& m : moduleIds (edit))
        {
            if (! wants (m))
                continue;

            auto* track = findModuleTrack (edit, m);
            auto* plugin = track != nullptr ? modulePlugin (*track) : nullptr;

            if (plugin == nullptr)
                continue;

            if (findRouteNode (edit, m).cls != "midiFx")
                ids.add (m + ".wet");

            // onlyAutomated: resolve only parameters with points — name and
            // target cost one pass over all parameters per parameter; with
            // two Surge XT (778 each) and Diva, state took 25 s and
            // blocked play/monitor (field test 1d, flow UI)
            auto params = plugin->getAutomatableParameters();
            auto labels = parameterLabels (*plugin);

            for (int i = 0; i < params.size(); ++i)
                if (! onlyAutomated || params[i]->getCurve().getNumPoints() > 0 || assignmentState (*params[i]).isValid())
                {
                    ids.add (m + "." + labels[i]);
                    known[ids[ids.size() - 1]] = params[i];
                }
        }

        // Plugins at clips
        for (auto& c : clipPluginIds (edit))
            if (wants (c))
                if (auto* plugin = findClipPlugin (edit, c))
                {
                    auto params = plugin->getAutomatableParameters();
                    auto labels = parameterLabels (*plugin);

                    for (int i = 0; i < params.size(); ++i)
                        if (! onlyAutomated || params[i]->getCurve().getNumPoints() > 0)
                        {
                            ids.add (c + "." + labels[i]);
                            known[ids[ids.size() - 1]] = params[i];
                        }
                }

        for (auto& [from, to] : routingEdges (edit))
            if (wants (from) || wants (to))
                ids.add ("edge:" + from + ">" + to);

        for (auto& [from, to] : routingFeedbackEdges (edit))
            if (wants (from) || wants (to))
                ids.add ("feedback:" + from + ">" + to + ".level"), ids.add ("feedback:" + from + ">" + to + ".delayMs");

        std::vector<AutomationTarget> out;

        // Module parameters directly with the parameter — via findAutomationTarget
        // findParameter ran over all names per target: quadratic, Surge XT
        // (778) 0.9-1.7 s alone, over 3 s under load (
        // 2026-11-18)
        for (auto& id : ids)
        {
            auto k = known.find (id);
            auto node = id.upToFirstOccurrenceOf (".", false, false), key = id.fromFirstOccurrenceOf (".", false, false);
            auto t = k == known.end() ? resolveTarget (edit, id, names)
                   : node.startsWithChar ('c') ? clipPluginTarget (edit, id, node, key, names, k->second)
                                               : moduleTarget (edit, id, node, key, names, k->second);

            if (t.error.isEmpty())
                out.push_back (std::move (t));
        }

        return out;
    }

    juce::String resolveAutomationReals (const AutomationTarget& t, const juce::var& points, juce::var& out)
    {
        out = points;

        if (! points.isArray())
            return {};   // reported by validateAutomationPoints

        juce::Array<juce::var> resolved;

        for (auto& p : *points.getArray())
        {
            if (! p.hasProperty ("real"))
            {
                resolved.add (p);
                continue;
            }

            if (p.hasProperty ("value"))
                return "each point needs value or real, not both";

            if (! t.fromReal)
                return juce::String::fromUTF8 ("real only for plugin parameters (p<N>.<name>) — use value");

            if (! isNumber (p.getProperty ("real", {})))
                return "real must be a number";

            double value = 0.0;

            if (auto err = t.fromReal ((double) p.getProperty ("real", {}), value); err.isNotEmpty())
                return err;

            auto* o = new juce::DynamicObject();

            for (auto& nv : p.getDynamicObject()->getProperties())
                if (nv.name.toString() != "real")
                    o->setProperty (nv.name, nv.value);

            o->setProperty ("value", value);
            resolved.add (juce::var (o));
        }

        out = resolved;
        return {};
    }

    // Curve of a point: curve, without it "bezier" if bend is set, else "linear"
    static juce::String pointCurve (const juce::var& p)
    {
        return p.getProperty ("curve", p.hasProperty ("bend") ? "bezier" : "linear").toString();
    }

    juce::String validateAutomationPoints (const AutomationTarget& t, const juce::var& points)
    {
        if (! points.isArray())
            return "points must be an array";

        double last = 0.0;

        for (auto& p : *points.getArray())
        {
            if (! p.hasProperty ("time") || ! p.hasProperty ("value"))
                return "each point needs time and value or real";

            auto time = (double) p.getProperty ("time", 0.0);
            auto value = (double) p.getProperty ("value", 0.0);
            auto curve = pointCurve (p);

            if (time < 0.0)
                return "time must be >= 0";

            if (time < last)
                return "points must be sorted by time";

            if (value < t.min || value > t.max)
                return "value must be " + juce::String (t.min) + ".." + juce::String (t.max) + (t.unit.isNotEmpty() ? " " + t.unit : juce::String());

            if (curve != "linear" && curve != "step" && curve != "bezier")
                return "curve must be linear, step or bezier";

            if (curve == "bezier")
            {
                auto bend = p.getProperty ("bend", {});

                if (! isNumber (bend) || (double) bend < -1.0 || (double) bend > 1.0 || (double) bend == 0.0)
                    return juce::String::fromUTF8 ("bezier needs bend -1..1, not 0 (> 0: the value changes late, < 0: early)");
            }
            else if (p.hasProperty ("bend"))
                return "bend only with curve bezier";

            last = time;
        }

        return {};
    }

    void writeAutomation (te::Edit& edit, const AutomationTarget& t, const juce::var& points)
    {
        auto* arr = points.getArray();
        auto now = edit.getTransport().getPosition();

        for (auto& b : t.bindings)
        {
            auto& curve = b.param->getCurve();
            curve.clear (nullptr);

            if (arr != nullptr)
                for (int i = 0; i < arr->size(); ++i)
                {
                    auto& p = arr->getReference (i);
                    auto value = b.toParam ((double) p.getProperty ("value", 0.0));
                    auto bend = pointCurve (p) == "bezier" ? (float) (double) p.getProperty ("bend", 0.0) : 0.0f;
                    curve.addPoint (te::TimePosition::fromSeconds ((double) p.getProperty ("time", 0.0)), value, bend, nullptr);

                    // Step: hold the value until the next point
                    if (pointCurve (p) == "step" && i + 1 < arr->size())
                        curve.addPoint (te::TimePosition::fromSeconds ((double) arr->getReference (i + 1).getProperty ("time", 0.0)),
                                        value, 0.0f, nullptr);
                }

            // A control held for the write mode (WriteStartScope) follows the new curve
            if (! edit.getTransport().isPlaying())
                b.param->resetRecordingStatus();

            // Without points the base value applies again, with points the curve value
            // at the playhead
            b.param->updateToFollowCurve (now);
        }
    }

    juce::var readAutomation (const AutomationTarget& t)
    {
        juce::Array<juce::var> out;

        if (t.bindings.empty())
            return out;

        auto& curve = t.bindings.front().param->getCurve();
        std::vector<RawPoint> raw;
        std::vector<float> bends;

        for (int i = 0; i < curve.getNumPoints(); ++i)
        {
            raw.push_back ({ curve.getPointTime (i).inSeconds(), curve.getPointValue (i) });
            bends.push_back (curve.getPointCurve (i));
        }

        // A hold point (same time as the following point, value of the previous one)
        // is folded back into a step at the previous point
        for (size_t i = 0; i < raw.size(); ++i)
        {
            if (! out.isEmpty() && i + 1 < raw.size() && raw[i + 1].time == raw[i].time
                && raw[i].value == raw[i - 1].value && bends[i - 1] == 0.0f)
            {
                if (auto* o = out.getReference (out.size() - 1).getDynamicObject())
                    o->setProperty ("curve", "step");

                continue;
            }

            auto o = resultObj (true, { { "time", round4 (raw[i].time) },
                                        { "value", round4 (t.fromParam (raw[i].value)) },
                                        { "curve", bends[i] != 0.0f ? "bezier" : "linear" } });

            if (bends[i] != 0.0f)
            {
                o.getDynamicObject()->setProperty ("bend", round4 (bends[i]));

                // shape: the bent segment in API units at 1/16 .. 15/16 of its
                // length (the engine bends the parameter value, not the API unit)
                if (i + 1 < raw.size() && raw[i + 1].time > raw[i].time)
                {
                    juce::Array<juce::var> shape;

                    for (int k = 1; k < 16; ++k)
                    {
                        auto time = raw[i].time + (raw[i + 1].time - raw[i].time) * k / 16.0;
                        shape.add (round4 (t.fromParam (curve.getValueAt (te::TimePosition::fromSeconds (time), raw[i].value))));
                    }

                    o.getDynamicObject()->setProperty ("shape", shape);
                }
            }

            out.add (o);
        }

        for (auto& v : out)
            if (auto* o = v.getDynamicObject())
                o->removeProperty ("ok");

        return out;
    }

    juce::var automationTexts (const AutomationTarget& t)
    {
        if (! t.isPluginParam() || t.bindings.empty())
            return {};

        auto& p = *t.bindings.front().param;
        auto& range = p.valueRange;
        std::map<double, juce::String> texts;   // API value -> text
        auto add = [&] (float raw) { texts[round4 (t.fromParam (raw))] = p.valueToString (raw).trim(); };

        for (int i = 0; i <= 64; ++i)
            add (range.convertFrom0to1 ((float) i / 64.0f));

        for (int i = 0; i < p.getCurve().getNumPoints(); ++i)
            add (p.getCurve().getPointValue (i));

        if (auto m = describeModifier (t); ! m.isVoid())
            for (auto key : { "low", "high" })
                add (t.bindings.front().toParam ((double) m[key]));

        add (p.getCurrentValue());
        juce::Array<juce::var> out;

        for (auto& [value, text] : texts)
            out.add (juce::Array<juce::var> { value, text });

        return out;
    }

    juce::var describeAutomationTarget (const AutomationTarget& t, bool withPoints, bool askPlugin)
    {
        auto* primary = t.bindings.empty() ? nullptr : t.bindings.front().param;
        auto points = primary != nullptr ? primary->getCurve().getNumPoints() : 0;
        auto o = resultObj (true, { { "param", t.id }, { "label", t.label }, { "unit", t.unit },
                                    { "min", t.min }, { "max", t.max },
                                    { "value", primary != nullptr ? round4 (t.fromParam (primary->getCurrentValue())) : 0.0 },
                                    { "automated", points > 0 } });

        if (primary != nullptr && t.isPluginParam())
        {
            auto* d = o.getDynamicObject();

            if (askPlugin || dynamic_cast<te::ExternalPlugin*> (primary->getPlugin()) == nullptr)
            {
                const auto shown = shownValue (*primary);
                d->setProperty ("text", shown.text.trim());
                d->setProperty ("real", shown.real);
                d->setProperty ("realUnit", shown.unit);
                d->setProperty ("realMin", shown.min);
                d->setProperty ("realMax", shown.max);
            }
            else
                d->setProperty ("realUnit", primary->getLabel());
        }

        if (withPoints)
            o.getDynamicObject()->setProperty ("points", readAutomation (t));

        if (auto m = describeModifier (t); ! m.isVoid())
            o.getDynamicObject()->setProperty ("modifier", m);

        o.getDynamicObject()->removeProperty ("ok");
        return o;
    }
}
