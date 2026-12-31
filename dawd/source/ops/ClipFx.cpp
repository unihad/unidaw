#include "Ops.h"
#include "../EngineHelpers.h"
#include "../Origins.h"
#include "../Ara.h"
#include "../ClipChain.h"
#include "../ClipAlias.h"

// Clip FX (2026-10-26, family processing): render an audio clip offline through
// a chain of modules. processClip {track, name, plugins, tail?}
// renders the clip as it plays (offset, length, gain, tempo, loop,
// reverse, without its fades), through the modules in order, with
// tail seconds of tail, into media/<Clip>-fx.wav. The clip then plays
// this file 1:1 (tempo 1, no loop, gain 0 dB), is longer by tail and
// keeps its fades; they act after the effects.
//
// Render: the existing path (renderWithParams, only this clip via
// allowedClips like clip render and freeze). The modules stay where they are;
// for the duration of the render the clip runs over taps as in freeze:
// a send at the start of its track into the first module, behind the rack of each
// module a send into the next one, behind the last one to main; the own
// outputs of the track and the modules (sends, fader) are off meanwhile. The
// modules sound with their current settings (dry/wet), VST3/LV2 in
// the sandbox as in the mix.
//
// Way back: child DAWDFX on the clip: ORIGINAL (copy of the clip before the first
// processClip), source (its file), file (the rendered file), per
// step STEP {plugins, names, tail}. clear: true brings the clip back as before;
// second x of the rendered file is second x of the
// original from its start, so a moved or shortened clip comes back
// at the same place with the same section.
namespace dawd
{
    const juce::Identifier fxTreeId ("DAWDFX");

    namespace
    {
        const juce::Identifier originalId ("ORIGINAL"), stepId ("STEP");

        bool isNumber (const juce::var& v)  { return v.isDouble() || v.isInt() || v.isInt64(); }

        // Bus a module listens on (its AuxReturn)
        int busOfModule (te::AudioTrack& m)
        {
            for (auto* p : m.pluginList.getPlugins())
                if (auto* r = dynamic_cast<te::AuxReturnPlugin*> (p))
                    return r->busNumber.get();

            return -1;
        }

        juce::ValueTree sendState (int bus)
        {
            juce::ValueTree send (te::IDs::PLUGIN);
            send.setProperty (te::IDs::type, te::AuxSendPlugin::xmlTypeName, nullptr);
            send.setProperty (te::IDs::busNum, bus, nullptr);
            return send;
        }

        // Taps for the duration of the render; the destructor cleans up
        struct ScopedTaps
        {
            ~ScopedTaps()
            {
                for (auto& t : taps)
                    if (t != nullptr)
                        t->deleteFromParent();

                for (auto* p : off)
                    p->setEnabled (true);

                for (auto& t : unmuted)
                    t->setMute (true);

                for (auto* c : unmutedClips)
                    c->setMuted (true);
            }

            // Send at position index of the list, everything else off from from
            bool tap (te::AudioTrack& track, int index, int bus, int disableFrom)
            {
                auto plugins = track.pluginList.getPlugins();

                for (int i = disableFrom; i < plugins.size(); ++i)
                    if (plugins[i]->isEnabled())
                    {
                        plugins[i]->setEnabled (false);
                        off.add (plugins[i]);
                    }

                auto p = track.pluginList.insertPlugin (sendState (bus), index);

                if (auto* s = dynamic_cast<te::AuxSendPlugin*> (p.get()))
                    s->setGainDb (0.0f);

                taps.add (p);
                return p != nullptr;
            }

            juce::Array<te::Plugin::Ptr> taps;
            juce::Array<te::Plugin*> off;
            juce::Array<te::Track::Ptr> unmuted;
            juce::Array<te::Clip*> unmutedClips;
        };

        // Render the clip through the modules to dest (32-bit float, rate of the
        // device), range = clip + tail. Error text or ""
        juce::String renderThrough (DawdContext& ctx, te::AudioTrack& track, te::AudioClipBase& ac,
                                    const juce::Array<te::AudioTrack*>& chain, double tail, const juce::File& dest)
        {
            auto& edit = *ctx.edit;
            te::Renderer::Parameters r (edit);
            r.destFile = dest;
            r.audioFormat = ctx.engine->getAudioFileFormatManager().getWavFormat();
            r.bitDepth = 32;
            r.sampleRateForAudio = freezeSampleRate (ctx);
            r.blockSizeForAudio = 512;
            r.canRenderInMono = false;
            r.checkNodesForAudio = false;
            r.ditheringEnabled = false;
            r.tracksToDo.setRange (0, (int) te::getAllTracks (edit).size(), true);
            r.allowedClips.add (&ac);
            const auto pos = ac.getPosition();
            r.time = { pos.getStart(), pos.getEnd() + te::TimeDuration::fromSeconds (tail) };

            ScopedTaps taps;

            // The fades act after the effects (they stay on the clip):
            // off for the render, as is the automatic crossfade
            const auto fadeIn = ac.getFadeIn(), fadeOut = ac.getFadeOut();
            const bool autoFade = ac.getAutoCrossfade();
            ac.setAutoCrossfade (false);
            ac.setFadeIn ({});
            ac.setFadeOut ({});

            const juce::ScopeGuard fades { [&]
            {
                ac.setFadeIn (fadeIn);
                ac.setFadeOut (fadeOut);
                ac.setAutoCrossfade (autoFade);
            } };

            // Muted clip, muted lane (other take): sound for the render
            auto* group = laneGroupOf (track) != nullptr ? laneGroupOf (track) : &track;

            for (auto* t : { &track, group })
                if (t->isMuted (false) && ! taps.unmuted.contains (t))
                {
                    t->setMute (false);
                    taps.unmuted.add (t);
                }

            if (ac.isMuted())
            {
                ac.setMuted (false);
                taps.unmutedClips.add (&ac);
            }

            // Input: start of the group track (a lane runs into it)
            // into the first module, the outputs of the track off
            if (! taps.tap (*group, 0, busOfModule (*chain[0]), 0))
                return "cannot tap the track";

            for (int i = 0; i < chain.size(); ++i)
            {
                auto& m = *chain[i];
                const int at = m.pluginList.indexOf (moduleRackOf (m)) + 1;
                const int bus = i + 1 < chain.size() ? busOfModule (*chain[i + 1]) : 0;   // 0 = Main

                if (at <= 0 || ! taps.tap (m, at, bus, at))
                    return "cannot tap module " + m.getName();
            }

            return renderWithParams (ctx, r);
        }

        juce::File fxFileFor (DawdContext& ctx, const juce::String& clipName)
        {
            auto editFile = ctx.edit->editFileRetriever ? ctx.edit->editFileRetriever() : juce::File();
            auto dir = editFile != juce::File() ? editFile.getSiblingFile ("media")
                                                : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("dawd-media");
            dir.createDirectory();
            return dir.getNonexistentChildFile (juce::File::createLegalFileName (clipName) + "-fx", ".wav", false);
        }

        void setClipFile (DawdContext& ctx, te::AudioClipBase& ac, const juce::File& f)
        {
            ac.getSourceFileReference().setToFile (f, te::SourceFileReference::PathStyle::chooseBest, true);
            ctx.engine->getAudioFileManager().validateFile (te::AudioFile (*ctx.engine, f), true);
        }

        // What stays on the clip when clear brings back the original: name,
        // mute and the fades (they also applied to the rendered clip)
        bool keptOnClear (const juce::Identifier& prop)
        {
            static const juce::Array<juce::Identifier> kept { te::IDs::name, te::IDs::mute, te::IDs::fadeIn, te::IDs::fadeOut,
                                                              te::IDs::fadeInType, te::IDs::fadeOutType, te::IDs::autoCrossfade,
                                                              te::IDs::colour, juce::Identifier ("dawdAutoCurve"), juce::Identifier ("dawdAlias") };
            return kept.contains (prop);
        }

        // Rendered clip back to the original: properties and children from
        // ORIGINAL (children like LOOPINFO on the existing child, the
        // engine holds references to it), then position: second x of the file =
        // second x of the original from its start
        void restoreOriginal (DawdContext& ctx, te::AudioClipBase& ac)
        {
            auto fx = ac.state.getChildWithName (fxTreeId);
            auto orig = fx.getChildWithName (originalId);
            const auto pos = ac.getPosition();
            const bool plain = std::abs (ac.getSpeedRatio() - 1.0) < 1.0e-9 && ! ac.getAutoTempo() && ! ac.isLooping() && ! ac.getIsReversed();
            const double s0 = juce::jmax (0.0, pos.getStart().inSeconds() - (plain ? pos.getOffset().inSeconds() : 0.0));
            const double origLen = (double) orig.getProperty (te::IDs::length, 0.0);

            ac.state.removeChild (fx, nullptr);

            // When some properties are set the engine converts others
            // (reverse mirrors the loop points, followTempo converts the
            // loop): file first, at the end position and loop once more
            ac.state.setProperty (te::IDs::source, orig.getProperty (te::IDs::source), nullptr);

            for (int i = ac.state.getNumProperties(); --i >= 0;)
                if (auto p = ac.state.getPropertyName (i); ! keptOnClear (p) && p != te::IDs::id && ! orig.hasProperty (p))
                    ac.state.removeProperty (p, nullptr);

            for (int i = 0; i < orig.getNumProperties(); ++i)
                if (auto p = orig.getPropertyName (i); ! keptOnClear (p) && p != te::IDs::id)
                    ac.state.setProperty (p, orig.getProperty (p), nullptr);

            for (auto child : orig)
            {
                if (auto now = ac.state.getChildWithName (child.getType()); now.isValid())
                    now.copyPropertiesAndChildrenFrom (child, nullptr);
                else
                    ac.state.appendChild (child.createCopy(), nullptr);
            }

            for (auto p : { te::IDs::start, te::IDs::length, te::IDs::offset, te::IDs::loopStart, te::IDs::loopLength,
                            te::IDs::loopStartBeats, te::IDs::loopLengthBeats })
                if (orig.hasProperty (p))
                    ac.state.setProperty (p, orig.getProperty (p), nullptr);

            // Without a child in the original (DAWDWARP, if it was not warped) remove
            if (! orig.getChildWithName (warpTreeId).isValid())
                ac.state.removeChild (ac.state.getChildWithName (warpTreeId), nullptr);

            // Like warpClip clear: make the file known to the engine, otherwise
            // the clip plays from an old read state
            setClipFile (ctx, ac, ac.getOriginalFile());

            // To the place of the material, then to the section that the
            // rendered clip showed (not beyond the original)
            ac.setStart (te::TimePosition::fromSeconds (s0), false, true);

            if (! plain)
                return;

            const double from = pos.getStart().inSeconds(), to = juce::jmin (pos.getEnd().inSeconds(), s0 + origLen);

            if (from > s0 + 1.0e-6 && from < to)
                ac.setStart (pos.getStart(), true, false);

            if (to > ac.getPosition().getStart().inSeconds() + 1.0e-6)
                ac.setLength (te::TimeDuration::fromSeconds (to - ac.getPosition().getStart().inSeconds()), true);
        }
    }

    bool isClipProcessed (const te::AudioClipBase& ac)
    {
        return ac.state.getChildWithName (fxTreeId).isValid();
    }

    juce::var clipFxOf (const te::AudioClipBase& ac)
    {
        auto fx = ac.state.getChildWithName (fxTreeId);

        if (! fx.isValid())
            return {};

        auto list = [] (const juce::String& text, const char* sep)
        {
            juce::Array<juce::var> out;

            for (auto& x : juce::StringArray::fromTokens (text, sep, ""))
                out.add (x);

            return out;
        };

        juce::Array<juce::var> steps;

        for (auto s : fx)
            if (s.hasType (stepId))
            {
                auto* o = new juce::DynamicObject();
                o->setProperty ("plugins", list (s.getProperty ("plugins").toString(), ","));
                o->setProperty ("names", list (s.getProperty ("names").toString(), "\n"));
                o->setProperty ("tail", (double) s.getProperty ("tail", 0.0));
                steps.add (juce::var (o));
            }

        auto* o = new juce::DynamicObject();
        o->setProperty ("steps", steps);
        o->setProperty ("original", fx.getProperty ("source").toString());
        o->setProperty ("file", fx.getProperty ("file").toString());
        return juce::var (o);
    }

    // processClip {track, name, plugins: [module id or name ...], tail?} |
    // {track, name, clear: true}
    juce::var opProcessClip (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* track = tracks[trackIndex];
        auto* clip = findClipByName (*track, name);
        auto* ac = dynamic_cast<te::AudioClipBase*> (clip);

        if (clip != nullptr && ac == nullptr)
            return resultObj (false, { { "error", "not an audio clip: " + name + " - processClip works on audio (render a MIDI clip with render {track, name} first)" } });

        if (ac == nullptr)
            return resultObj (false, { { "error", "no such audio clip: " + name } });

        const bool clear = (bool) cmd.getProperty ("clear", false);

        // The render contains the live chain of the clip: it would act twice
        if (auto chain = clipChainOf (*ac); ! clear && chain.isArray())
        {
            juce::StringArray ids;

            for (auto& c : *chain.getArray())
                ids.add (c.getProperty ("id", {}).toString());

            return resultObj (false, { { "error", "clip has live plugins (" + ids.joinIntoString (", ")
                                                  + ") - processClip would apply them twice; removeClipPlugin first" } });
        }

        if ((int) clear + (int) cmd.hasProperty ("plugins") != 1)
            return resultObj (false, { { "error", "need plugins: [module ids or names] or clear: true" } });

        auto* group = laneGroupOf (*track) != nullptr ? laneGroupOf (*track) : track;

        if (auto err = frozenTrackError (ctx, tracks.indexOf (group)); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (auto e = araClipError (*ac); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);

        if (clear)
        {
            if (! isClipProcessed (*ac))
                return resultObj (false, { { "error", "clip has no processing to clear" } });

            restoreOriginal (ctx, *ac);
            juce::StringArray linked;

            // Linked clips play the same rendered file: each goes back at its place
            for (auto* c : linkedClips (*ac))
                if (auto* other = dynamic_cast<te::AudioClipBase*> (c); other != nullptr && isClipProcessed (*other))
                {
                    restoreOriginal (ctx, *other);
                    linked.add (other->getName());
                }

            auto newSection = autoSection (edit);
            saveCurrentEdit (ctx);
            params->setProperty ("clear", true);
            recordNodeAction (ctx, "process", "processClip", juce::var (params));
            recordAutoSection (ctx, newSection);

            auto res = resultObj (true, { { "track", trackIndex }, { "name", name }, { "processed", false },
                                          { "file", ac->getOriginalFile().getFullPathName() },
                                          { "start", ac->getPosition().getStart().inSeconds() },
                                          { "length", ac->getPosition().getLength().inSeconds() } });
            addLinked (res, linked);

            if (! newSection.isVoid())
                res.getDynamicObject()->setProperty ("autoSection", newSection);

            return res;
        }

        // Chain: modules (id or name), audio effects, each once
        auto* list = cmd.getProperty ("plugins", {}).getArray();

        if (list == nullptr || list->isEmpty())
            return resultObj (false, { { "error", "plugins must be a list of module ids or names (addPlugin {name} makes a module that is not wired)" } });

        juce::StringArray ids, names;
        juce::Array<te::AudioTrack*> chain;

        for (auto& v : *list)
        {
            auto ref = v.toString();
            auto id = v.isString() ? moduleIdFor (edit, ref) : juce::String();
            auto* m = id.isNotEmpty() ? findModuleTrack (edit, id) : nullptr;

            if (m == nullptr)
                return resultObj (false, { { "error", "no such plugin: " + ref } });

            auto* p = modulePlugin (*m);
            auto pname = moduleLabel (*m).isNotEmpty() ? moduleLabel (*m) : p != nullptr ? pluginDisplayName (*p) : m->getName();
            auto cls = findRouteNode (edit, id).cls;

            if (cls != "audioFx")
                return resultObj (false, { { "error", id + " (" + pname + ") is " + (cls == "instrument" ? "an instrument" : "a MIDI effect")
                                                      + " - processClip needs audio effects" } });

            if (ids.contains (id))
                return resultObj (false, { { "error", id + " (" + pname + ") is twice in plugins - add a second module (addPlugin or linkPlugin)" } });

            if (moduleRackOf (*m) == nullptr)
                return resultObj (false, { { "error", "module " + id + " has no rack" } });

            ids.add (id);
            names.add (pname);
            chain.add (m);
        }

        // The rendered file holds only the part this clip shows
        AliasEdit alias (*ac);

        if (auto other = alias.differentWindow(); other.isNotEmpty())
            return resultObj (false, { { "error", "linked clip '" + other + "' shows another part or length of the audio - unlink it (setClip alias: false) or this clip before processClip" } });

        const auto tailVar = cmd.getProperty ("tail", 0.0);
        const double tail = isNumber (tailVar) ? (double) tailVar : -1.0;

        if (tail < 0.0 || tail > 30.0)
            return resultObj (false, { { "error", "tail must be 0..30 (seconds of decay after the clip end)" } });

        auto dest = fxFileFor (ctx, name);
        const auto input = ac->getSourceFileReference().getFile();
        const auto started = juce::Time::getMillisecondCounterHiRes();

        if (auto err = renderThrough (ctx, *track, *ac, chain, tail, dest); err.isNotEmpty())
        {
            dest.deleteFile();
            return resultObj (false, { { "error", err } });
        }

        const double renderSec = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
        recordOrigins (dest, { input.getFullPathName(), unwarpedFile (*ac).getFullPathName() });   // licence block

        // Way back: save the original only at the first step
        const auto pos = ac->getPosition();
        auto fx = ac->state.getChildWithName (fxTreeId);

        if (! fx.isValid())
        {
            juce::ValueTree orig (originalId);
            orig.copyPropertiesAndChildrenFrom (ac->state, nullptr);
            fx = juce::ValueTree (fxTreeId);
            fx.setProperty ("source", unwarpedFile (*ac).getFullPathName(), nullptr);
            fx.appendChild (orig, nullptr);

            // Pitch correction and repairs: in the original (clear brings them
            // back), the rendered clip plays its file without them
            ac->state.removeChild (ac->state.getChildWithName (pitchTreeId), nullptr);
            ac->state.removeChild (ac->state.getChildWithName (repairTreeId), nullptr);
        }
        else
        {
            ac->state.removeChild (fx, nullptr);
        }

        fx.setProperty ("file", dest.getFullPathName(), nullptr);
        juce::ValueTree step (stepId);
        step.setProperty ("plugins", ids.joinIntoString (","), nullptr);
        step.setProperty ("names", names.joinIntoString ("\n"), nullptr);
        step.setProperty ("tail", tail, nullptr);
        fx.appendChild (step, nullptr);

        // The clip plays the file 1:1: everything the render already
        // contains, back to neutral (fades stay)
        ac->state.removeChild (ac->state.getChildWithName (warpTreeId), nullptr);

        if (ac->isLooping())
            ac->disableLooping();

        if (ac->getIsReversed())
            ac->setIsReversed (false);

        ac->setAutoTempo (false);
        ac->setAutoPitch (false);
        ac->setSpeedRatio (1.0);
        ac->setPitchChange (0.0f);
        ac->setGainDB (0.0f);
        ac->setPan (0.0f);
        setClipFile (ctx, *ac, dest);
        ac->setPosition ({ { pos.getStart(), pos.getEnd() + te::TimeDuration::fromSeconds (tail) }, te::TimeDuration() });
        ac->state.appendChild (fx, nullptr);
        const auto linked = alias.apply();

        auto newSection = autoSection (edit);
        saveCurrentEdit (ctx);

        juce::Array<juce::var> idList;

        for (auto& id : ids)
            idList.add (id);

        params->setProperty ("plugins", idList);
        params->setProperty ("tail", tail);
        recordNodeAction (ctx, "process", "processClip", juce::var (params));
        recordAutoSection (ctx, newSection);

        auto newPos = ac->getPosition();
        auto res = resultObj (true, { { "track", trackIndex }, { "name", name }, { "processed", true },
                                      { "plugins", idList }, { "tail", tail }, { "file", dest.getFullPathName() },
                                      { "original", fx.getProperty ("source").toString() },
                                      { "steps", fx.getNumChildren() - 1 },
                                      { "start", newPos.getStart().inSeconds() }, { "length", newPos.getLength().inSeconds() },
                                      { "renderSec", std::round (renderSec * 1000.0) / 1000.0 } });
        addLinked (res, linked);

        if (! newSection.isVoid())
            res.getDynamicObject()->setProperty ("autoSection", newSection);

        return res;
    }

    namespace
    {
        juce::var chainResult (te::AudioClipBase& ac)
        {
            auto chain = clipChainOf (ac);
            return chain.isVoid() ? juce::var (juce::Array<juce::var>()) : chain;
        }
    }

    // addClipPlugin {track, name, plugin, format?, uid?, label?, index?}:
    // audio effect into the live chain of an audio clip (ClipChain.h)
    juce::var opAddClipPlugin (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* clip = findClipByName (*tracks[trackIndex], name);
        auto* ac = dynamic_cast<te::AudioClipBase*> (clip);

        if (clip != nullptr && ac == nullptr)
            return resultObj (false, { { "error", "not an audio clip: " + name + " - clip plugins work on audio clips (MIDI runs through the instrument of its track)" } });

        if (ac == nullptr)
            return resultObj (false, { { "error", "no such audio clip: " + name } });

        auto pluginName = cmd.getProperty ("plugin", {}).toString();

        if (pluginName.isEmpty())
            return resultObj (false, { { "error", "need plugin: name of an audio effect (listPlugins)" } });

        auto label = cmd.getProperty ("label", {}).toString().trim();

        if (auto err = checkClipPluginLabel (edit, label); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        const auto indexVar = cmd.getProperty ("index", -1);

        if (! isNumber (indexVar))
            return resultObj (false, { { "error", "index must be a number (0 = first, default: end of the chain)" } });

        juce::String err;
        auto state = newPluginState (ctx, pluginName, cmd.getProperty ("format", {}).toString(),
                                     cmd.getProperty ("uid", {}).toString(), err);

        if (err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        juce::String id;

        if (auto e = insertClipPlugin (edit, *ac, state, (int) indexVar, label, id); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        auto* plugin = findClipPlugin (edit, id);

        // Audio in, audio out: no instrument, no MIDI effect
        if (plugin == nullptr || plugin->isSynth() || ! plugin->takesAudioInput())
        {
            auto pname = plugin != nullptr ? pluginDisplayName (*plugin) : pluginName;

            if (plugin != nullptr)
                plugin->deleteFromParent();

            return resultObj (false, { { "error", pname + " is not an audio effect - clip plugins take audio effects" } });
        }

        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);
        params->setProperty ("plugin", pluginDisplayName (*plugin));
        params->setProperty ("id", id);
        recordNodeAction (ctx, "process", "addClipPlugin", juce::var (params));

        return resultObj (true, { { "id", id }, { "plugin", pluginDisplayName (*plugin) }, { "track", trackIndex },
                                  { "name", name }, { "plugins", chainResult (*ac) } });
    }

    // removeClipPlugin {plugin}: id ("c3") or name of a clip plugin
    juce::var opRemoveClipPlugin (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto ref = cmd.getProperty ("plugin", {}).toString();
        te::AudioClipBase* ac = nullptr;
        auto* plugin = findClipPlugin (edit, ref, &ac);

        if (plugin == nullptr)
            return resultObj (false, { { "error", "no such clip plugin: " + ref } });

        auto id = clipPluginId (*plugin);
        auto pname = pluginDisplayName (*plugin);
        auto* track = dynamic_cast<te::AudioTrack*> (ac->getTrack());
        auto trackIndex = track != nullptr ? userTracks (edit).indexOf (track) : -1;
        plugin->deleteFromParent();
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("plugin", id);
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", ac->getName());
        recordNodeAction (ctx, "process", "removeClipPlugin", juce::var (params));

        return resultObj (true, { { "removed", id }, { "plugin", pname }, { "track", trackIndex },
                                  { "name", ac->getName() }, { "plugins", chainResult (*ac) } });
    }
}
