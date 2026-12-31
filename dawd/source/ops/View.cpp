#include "Ops.h"
#include "../ClipAlias.h"
#include "../DeviceViews.h"
#include "../Link.h"
#include "../EngineHelpers.h"
#include "../ExternalMidi.h"
#include "../AgentCli.h"
#include "../Ara.h"
#include "../ClipChain.h"
#include "../ClipLevel.h"
#include "../Automation.h"
#include "../AutomationCapture.h"
#include "../Undo.h"
#include "../Routing.h"
#include "../PluginWindows.h"
#include "../PluginSandbox.h"
#include "../LiveLoudness.h"
#include "../LiveAnalyzer.h"
#include "../MidiLearn.h"
#include "../Resources.h"

#include <map>

namespace dawd
{
    // Fader of Main for state (Mixer: the Main strip)
    static juce::var mainMixState (te::Edit& edit)
    {
        auto* main = mainBusTrack (edit);
        auto* vol = main != nullptr ? main->getVolumePlugin() : nullptr;

        if (vol == nullptr)
            return {};

        auto o = new juce::DynamicObject();
        o->setProperty ("volumeDb", std::round (faderSetDb (*vol) * 100.0) / 100.0);
        return juce::var (o);
    }

    // The engine mutes the output while the audio load is too high
    // (LiveLoudness.h); null if that did not happen since the last play
    static juce::var overloadState (DawdContext& ctx)
    {
        const double muted = ctx.loudness != nullptr ? ctx.loudness->secondsMuted() : 0.0;

        if (muted <= 0.0)
            return {};

        const auto seconds = juce::jmax (0.01, std::round (muted * 100.0) / 100.0);
        auto o = new juce::DynamicObject();
        o->setProperty ("active", ctx.loudness->isMuting());
        o->setProperty ("mutedSeconds", seconds);
        o->setProperty ("hint", "audio overload: the engine muted the output for " + juce::String (seconds, 2)
                                    + " s since the last play, because the computer cannot compute the song in time. The song itself is fine "
                                      "and render is not affected. Freeze tracks with many or heavy plugins (freezeTrack) or set a larger "
                                      "buffer (audioSettings bufferSize, now "
                                    + juce::String (ctx.engine->getDeviceManager().getBlockSize()) + ")");
        return juce::var (o);
    }

    juce::var opState (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;

        // only: just these parts ("sections" or a list); field test
        // stil-1: the sections came to 30,000 characters
        juce::StringArray want;

        if (auto* a = cmd.getProperty ("only", {}).getArray())
            for (auto& x : *a)
                want.add (x.toString());
        else
            want.addTokens (cmd.getProperty ("only", {}).toString(), ", ", {});

        want.removeEmptyStrings();

        // Cells of the routing matrix (large): matrix as in MatrixCells, none
        // when the routing is not asked for
        const MatrixCells cells (cmd.getProperty ("matrix", {}));
        const bool compactRouting = (bool) cmd.getProperty ("compact", false) || (cmd.hasProperty ("only") && ! want.contains ("routing"));
        const bool reasons = (bool) cmd.getProperty ("reasons", false);

        int clipCount = 0;
        juce::Array<juce::var> trackTypes;
        juce::Array<juce::var> trackList;
        const auto takeRatings = takeRatingState (ctx);   // {track: {stale}} of the rated tracks
        int trackIndex = 0;

        // Favorite material: per target the last select action
        // on the current node decides; the linear view shows the stars from it.
        const juce::Array<NodeAction>* sel = nullptr;

        if (ctx.tree)
            if (auto* cur = ctx.tree->find (ctx.tree->current))
                sel = &cur->actions;

        for (auto t : userTracks (edit))
        {
            clipCount += t->getClips().size();

            bool midiTrack = isMidiTrack (*t);
            trackTypes.add (midiTrack ? "midi" : "audio");

            // Lane track: output runs into a target track (report the index)
            int destIndex = -1;

            if (auto* dest = laneGroupOf (*t))
            {
                int di = 0;

                for (auto* t2 : userTracks (edit))
                {
                    if (t2 == dest) { destIndex = di; break; }
                    ++di;
                }
            }

            // Targets of the track in the routing matrix (lanes: empty, they run
            // into their group); the track header shows "-> Reverb, Main"
            juce::Array<juce::var> routes;

            if (destIndex < 0)
            {
                auto node = findRouteNode (edit, "t" + juce::String (trackIndex));

                for (auto& to : targetsOf (edit, node))
                {
                    juce::String name = "Main";

                    if (auto* m = findModuleTrack (edit, to))
                    {
                        if (auto* p = modulePlugin (*m))
                            name = pluginDisplayName (*p);

                        if (moduleLabel (*m).isNotEmpty())
                            name = moduleLabel (*m);   // the name of the module (renamePlugin)
                    }
                    else if (auto* g = findGroupTrack (edit, to))
                        name = moduleLabel (*g);   // group (submix)
                    else if (auto target = findRouteNode (edit, to); target.kind == "track")
                        name = target.track->getName();   // another track (its input)

                    routes.add (resultObj (true, { { "id", to }, { "name", name } }));
                }
            }

            juce::Array<juce::var> clips;

            for (auto* clip : t->getClips())
            {
                auto pos = clip->getPosition();
                auto co = resultObj (true, {
                    { "name", clip->getName() },
                    { "start", pos.getStart().inSeconds() },
                    { "length", pos.getLength().inSeconds() },
                    { "type", dynamic_cast<te::MidiClip*> (clip) != nullptr ? "midi" : "audio" },
                    { "mute", clip->isMuted() },
                    { "favorite", sel != nullptr && TreeNode::lastSelectOn (*sel, "favoriteClip",
                                                                            clip->getName(), trackIndex) } });

                // Fingerprint of the content for the Flow UI (clipContent in flow.html); not in the short form for agents
                if (! (bool) cmd.getProperty ("compact", false))
                    co.getDynamicObject()->setProperty ("content", clipContentId (*clip));

                // Copies from duplicateClip: name of the original (setMidiNotes copies)
                if (auto pattern = clip->state.getProperty ("dawdPattern").toString(); pattern.isNotEmpty())
                    co.getDynamicObject()->setProperty ("pattern", pattern);

                // Linked copies (duplicateClip alias): clips with the same value share their content
                if (auto alias = aliasIdOf (*clip); alias.isNotEmpty())
                    co.getDynamicObject()->setProperty ("alias", alias);

                // Part of a comp (compLane): from which lane
                if (auto* from = compSourceOf (edit, *clip))
                    co.getDynamicObject()->setProperty ("compFrom", from->getName());

                // Clip gain, fades, reverse, crossfade (setClip)
                if (auto* ac = dynamic_cast<te::AudioClipBase*> (clip))
                {
                    co.getDynamicObject()->setProperty ("gainDb", std::round (ac->getGainDB() * 100.0) / 100.0);
                    co.getDynamicObject()->setProperty ("fadeIn", ac->getFadeIn().inSeconds());
                    co.getDynamicObject()->setProperty ("fadeOut", ac->getFadeOut().inSeconds());
                    co.getDynamicObject()->setProperty ("fadeCurve", fadeCurveName (ac->getFadeInType()));
                    co.getDynamicObject()->setProperty ("fadeCurveAuto", isFadeCurveAuto (*ac));
                    co.getDynamicObject()->setProperty ("reversed", ac->getIsReversed());
                    co.getDynamicObject()->setProperty ("transpose", (double) ac->getPitchChange());
                    co.getDynamicObject()->setProperty ("speed", ac->getSpeedRatio());
                    co.getDynamicObject()->setProperty ("followTempo", ac->getAutoTempo());
                    co.getDynamicObject()->setProperty ("crossfade", ac->getAutoCrossfade());

                    // File missing (deleted, moved): render and analysis
                    // refuse, the flow UI marks the clip
                    if (isClipFileMissing (*ac))
                    {
                        co.getDynamicObject()->setProperty ("missing", true);
                        co.getDynamicObject()->setProperty ("missingFile", ac->getOriginalFile().getFullPathName());
                    }

                    // Loop (loopClip) and warp markers (warpClip), only if set
                    if (auto loop = clipLoopOf (*ac); ! loop.isVoid())
                        co.getDynamicObject()->setProperty ("loop", loop);

                    if (isWarped (*ac))
                    {
                        auto* warp = new juce::DynamicObject();
                        warp->setProperty ("sourceBpm", std::round (ac->getLoopInfo().getBpm (te::AudioFile (edit.engine, ac->getOriginalFile()).getInfo()) * 100.0) / 100.0);
                        // compact (MCP): detect sets one marker per beat;
                        // long lists only as a number, the UI asks without compact
                        auto list = warpMarkersOf (*ac);
                        warp->setProperty ("markerCount", list.size());

                        if (! (bool) cmd.getProperty ("compact", false) || list.size() <= 16)
                            warp->setProperty ("markers", list);
                        co.getDynamicObject()->setProperty ("warp", juce::var (warp));
                    }

                    // Clip FX (processClip): steps and original file
                    if (auto fx = clipFxOf (*ac); ! fx.isVoid())
                        co.getDynamicObject()->setProperty ("fx", fx);

                    // Pitch correction (correctPitch): edits, scale, original file
                    if (auto pc = clipPitchOf (*ac); ! pc.isVoid())
                        co.getDynamicObject()->setProperty ("pitch", pc);

                    // Repairs (repairClip): number of clicks and regions, original file
                    if (auto rp = clipRepairOf (*ac); ! rp.isVoid())
                        co.getDynamicObject()->setProperty ("repair", rp);

                    // ARA editor at the clip (setClipAra)
                    if (auto ara = clipAraOf (*ac); ! ara.isVoid())
                        co.getDynamicObject()->setProperty ("ara", ara);

                    // Live chain at the clip (addClipPlugin)
                    if (auto chain = clipChainOf (*ac); ! chain.isVoid())
                        co.getDynamicObject()->setProperty ("plugins", chain);
                }
                else if (auto* mc = dynamic_cast<te::MidiClip*> (clip))
                {
                    co.getDynamicObject()->setProperty ("gainDb", std::round (midiClipLevelDb (*mc) * 100.0) / 100.0);
                    co.getDynamicObject()->setProperty ("transpose", (int) mc->state.getProperty ("dawdTranspose", 0));
                }

                clips.add (co);
            }

            // MIDI tracks: the fader at the instrument (faderTrackOf)
            auto* faderT = faderTrackOf (edit, *t);
            auto* faderVol = faderT != nullptr ? faderT->getVolumePlugin() : nullptr;

            trackList.add (resultObj (true, {
                { "index", trackIndex },
                { "name", t->getName() },
                { "type", midiTrack ? "midi" : "audio" },
                { "clips", clips },
                { "dest", destIndex },
                { "routes", routes },
                { "mute", t->isMuted (false) },
                { "solo", t->isSolo (false) },
                { "frozen", freezeTrackOf (edit, *t) != nullptr },   // freezeTrack: chain as audio, clips muted
                { "volumeDb", faderVol != nullptr ? std::round (faderSetDb (*faderVol) * 100.0) / 100.0 : 0.0 },
                { "pan", faderVol != nullptr ? std::round (faderSetPan (*faderVol) * 1000.0) / 1000.0 : 0.0 },
                // Place of the fader (mixer: sends before it are pre-fader); MIDI without instrument: none
                { "fader", faderT != nullptr ? juce::var (faderIdOf (edit, *faderT)) : juce::var() } }));

            // Comp lane: which lane plays where (compLane)
            if (isCompLane (*t))
                trackList.getReference (trackList.size() - 1).getDynamicObject()->setProperty ("comp", compRanges (edit, *t));

            // Take rating of the track (rateTakes): the UI loads it with takeRatings
            if (destIndex < 0)
                if (auto* tr = takeRatings.getDynamicObject(); tr != nullptr && tr->hasProperty (t->getName()))
                    trackList.getReference (trackList.size() - 1).getDynamicObject()->setProperty ("takeRating", tr->getProperty (t->getName()));

            // Group (submix) the track runs into; the timeline shows it as a folder
            if (destIndex < 0)
                if (auto g = groupOfTrack (edit, trackIndex); g.isNotEmpty())
                    trackList.getReference (trackList.size() - 1).getDynamicObject()->setProperty ("group", g);

            ++trackIndex;
        }

        // Sections sorted by start: order in the song
        juce::Array<juce::var> sections;
        std::vector<std::pair<double, juce::var>> sectionList;

        // Tempo/time signature per section (own or inherited) and the length in bars
        std::map<te::MarkerClip*, SectionTempo> tempoOf;
        {
            auto secs = sortedSections (edit);
            auto tempos = sectionTempos (edit);

            for (size_t i = 0; i < secs.size(); ++i)
                tempoOf[secs[i]] = tempos[i];
        }

            if (auto* mt = edit.getMarkerTrack())
                for (auto* clip : mt->getClips())
                    if (auto* mc = dynamic_cast<te::MarkerClip*> (clip))
                    {
                        auto pos = mc->getPosition();
                        auto tempo = tempoOf[mc];
                        sectionList.push_back ({ pos.getStart().inSeconds(),
                            resultObj (true, {
                                { "name", mc->getName() },
                                { "start", pos.getStart().inSeconds() },
                                { "end", pos.getEnd().inSeconds() },
                                { "length", pos.getLength().inSeconds() },
                                { "color", "#" + mc->getColour().toDisplayString (false) },
                                { "bpm", tempo.bpm },
                                { "timeSig", tempo.timeSig() },
                                { "bpmSet", tempo.bpmSet },
                                { "timeSigSet", tempo.sigSet },
                                { "bars", std::round (sectionBars (edit, *mc, tempo) * 1000.0) / 1000.0 },
                                { "ramp", tempo.ramp },
                                { "bpmEnd", tempo.bpmEnd },
                                { "favorite", sel != nullptr && TreeNode::lastSelectOn (*sel, "favoriteSection",
                                                                                        mc->getName(), -1) } }) });
                    }

        std::sort (sectionList.begin(), sectionList.end(), [] (auto& a, auto& b)
                   { return a.first < b.first; });

        for (auto& s : sectionList)
            sections.add (s.second);

        // Markers (named points in time), by time
        juce::Array<juce::var> markers;

        for (auto& m : sortedMarkers (edit))
            markers.add (describeMarker (edit, m));

        // Song marks (time range, tracks, note), by start
        juce::Array<juce::var> songMarks;

        for (auto& m : sortedSongMarks (edit))
            songMarks.add (describeSongMark (edit, m));

        // Subsections (named ranges in a section, up to 3 levels), by start
        juce::Array<juce::var> subsections;

        for (auto& s : sortedSubsections (edit))
            subsections.add (describeSubsection (edit, s));

        auto* waveIn = ctx.engine->getDeviceManager().getDefaultWaveInDevice();
        auto& transport = edit.getTransport();
        auto loopRange = transport.getLoopRange();
        auto loop = new juce::DynamicObject();

        if (! loopRange.isEmpty())
        {
            loop->setProperty ("start", loopRange.getStart().inSeconds());
            loop->setProperty ("end", loopRange.getEnd().inSeconds());
        }

        loop->setProperty ("looping", (bool) transport.looping);

        // Input types of the armed lanes; multi-track record can run mixed
        // (audio + midi); recordingType (first type) stays compatible
        juce::StringArray recTypes;

        for (auto& t : ctx.armedTakes)
            recTypes.addIfNotAlreadyThere (t.midi ? "midi" : "audio");

        juce::Array<juce::var> recTypeList;

        for (auto& t : recTypes)
            recTypeList.add (t);

        // Available inputs + assignments per track; the UI shows the
        // assignment in the track dropdown (collect)
        auto inputs = enumerateInputs (ctx);
        juce::Array<juce::var> trackInputs;

        for (int i = 0; i < trackList.size(); ++i)
        {
            juce::Array<juce::var> names;

            for (auto& inp : inputs)
                if (auto tracksVar = inp.getProperty ("tracks", {}); tracksVar.isArray())
                    for (auto& t : *tracksVar.getArray())
                        if ((int) (double) t == i)
                            { names.add (inp.getProperty ("name", {}).toString()); break; }

            if (auto* o = trackList.getReference (i).getDynamicObject())
            {
                o->setProperty ("inputs", names);
                o->setProperty ("armed", ! names.isEmpty());
            }
        }

        // Armed applies to the group: during a take the
        // assignment sits on the new lane, and its group stays armed
        for (auto& tv : trackList)
            if (auto dest = (int) tv.getProperty ("dest", -1); dest >= 0 && dest < trackList.size()
                && (bool) tv.getProperty ("armed", false))
                if (auto* o = trackList.getReference (dest).getDynamicObject())
                    o->setProperty ("armed", true);

        // Automated targets with points: lanes in the timeline, marker
        // in the routing matrix
        // Targets with LFO (modifier): marker on the lane
        juce::Array<juce::var> automation, modifiers;

        for (auto& t : listAutomationTargets (edit, {}, true))
        {
            if (t.bindings.front().param->getCurve().getNumPoints() > 0)
                automation.add (describeAutomationTarget (t, true));

            if (! describeModifier (t).isVoid())
                modifiers.add (describeAutomationTarget (t, false));
        }

        auto result = resultObj (true, { { "length", edit.getLength().inSeconds() },
                                         { "tracks", (int) userTracks (edit).size() },
                                         { "trackTypes", trackTypes },
                                         { "trackList", trackList },
                                         { "routing", routingState (edit, compactRouting, reasons, cells) },
                                         { "groups", groupList (edit) },
                                         { "main", mainMixState (edit) },
                                         { "automation", automation },
                                         { "modifiers", modifiers },
                                         { "automationRecord", ctx.autoRecMode },
                                         { "automationCapture", captureCount (ctx) },
                                         { "midiLearn", midiLearnMappings (ctx) },
                                         { "mixSnapshots", mixSnapshotNames (ctx) },
                                         { "decisions", decisionList (ctx) },
                                         { "undo", ctx.tree ? undoInfo (ctx) : juce::var() },
                                         { "sections", sections },
                                         { "markers", markers },
                                         { "songMarks", songMarks },
                                         { "subsections", subsections },
                                         { "video", videoState (edit) },
                                         { "clips", clipCount },
                                         { "songVersion", songVersion (ctx) },
                                         { "monitor", ctx.monitorOn },
                                         { "recording", transport.isRecording() },
                                         { "recordingType", transport.isRecording()
                                                               ? (recTypes.isEmpty() ? juce::String() : recTypes[0])
                                                               : juce::String() },
                                         { "recordingTypes", recTypeList },
                                         { "position", transport.getPosition().inSeconds() },
                                         { "loop", juce::var (loop) },
                                         { "inputGain", waveIn ? (double) waveIn->getInputGainDb() : 0.0 },
                                         { "inputs", inputs },
                                         { "sampleRate", ctx.engine->getDeviceManager().deviceManager.getAudioDeviceSetup().sampleRate },
                                         { "time", juce::Time::getCurrentTime().toISO8601 (true) },
                                         { "overload", overloadState (ctx) },
                                         { "binaryReplaced", binaryReplaced() } });

        // Inputs as rows of the routing matrix (in:<name> -> track)
        if (auto routing = result.getProperty ("routing", {}); routing.isObject())
            addInputRouting (ctx, routing, compactRouting, reasons, cells);

        // Missing media files (clips, freeze audio, sampler samples), only
        // if there are any
        if (auto missing = missingMedia (edit); ! missing.isEmpty())
            result.getDynamicObject()->setProperty ("missingFiles", missingMediaList (missing));

        // The song cannot be saved, only then
        if (auto why = ctx.tree ? notSaved (*ctx.tree) : juce::String(); why.isNotEmpty())
            result.getDynamicObject()->setProperty ("notSaved", why);

        if (cmd.hasProperty ("only"))
        {
            juce::StringArray known;

            for (auto& nv : result.getDynamicObject()->getProperties())
                if (nv.name.toString() != "ok")
                    known.add (nv.name.toString());

            for (auto& w : want)
                if (! known.contains (w) && w != "missingFiles" && w != "notSaved")
                    return resultObj (false, { { "error", "only: no part " + w + " (" + known.joinIntoString (", ") + ")" } });

            auto part = resultObj (true, {});

            for (auto& w : want)
                if (result.hasProperty (w))
                    part.getDynamicObject()->setProperty (w, result.getProperty (w, {}));

            return part;
        }

        return result;
    }

    // Stops playback when the playhead reaches the end (play through
    // once, no loop). playEnd < 0 switches the timer off.
    void PlayStopTimer::timerCallback()
    {
        if (ctx == nullptr || ctx->edit == nullptr || ctx->playEnd < 0)
            { stopTimer(); return; }

        if (ctx->addressDepth > 0)
            return;   // a parked project is swapped in: next round

        auto& transport = ctx->edit->getTransport();

        if (! transport.isPlaying())
            { ctx->playEnd = -1; stopTimer(); return; }

        if (transport.getPosition().inSeconds() >= ctx->playEnd)
        {
            ctx->playEnd = -1;
            stopTimer();

            auto* c = ctx;

            juce::MessageManager::callAsync ([c]
            {
                if (c->edit != nullptr)
                    c->edit->getTransport().stop (false, false);
            });
        }
    }

    juce::var opPlay (DawdContext& ctx, const juce::var& cmd)
    {
        auto on = (bool) cmd.getProperty ("on", ! ctx.edit->getTransport().isPlaying());

        // Automation recording: a running pass ends before stop or restart
        // (end time = playhead); booking it can branch and load another edit
        juce::var recorded;

        if (ctx.autoRecPass)
            recorded = finishAutomationPass (ctx);

        captureEndPass (ctx);

        auto& transport = ctx.edit->getTransport();

        if (on)
        {
            auto loopRange = transport.getLoopRange();

            // With loop marker: range from start to end (or as a loop).
            // Without: the whole piece from the start.
            auto startSec = ! loopRange.isEmpty() ? loopRange.getStart().inSeconds() : 0.0;

            // Optional "from": play from this point (click in the ruler);
            // the end stays the loop end or song end
            if (cmd.hasProperty ("from"))
                startSec = juce::jmax (0.0, (double) cmd.getProperty ("from", 0.0));

            // The first play after loading builds the audio graph (prepareToPlay
            // of all plugins), visible in the load status
            if (! transport.isPlayContextActive())
                ctx.load.setPhase ("audio graph");

            startAutomationPass (ctx);   // only if armed
            transport.setPosition (te::TimePosition::fromSeconds (startSec));
            transport.play (false);

            restartLiveLoudness (ctx);   // Integrated since play start, main and tracks

            ctx.playEnd = -1;
            ctx.playStop->stopTimer();

            if (! (bool) transport.looping)
            {
                ctx.playEnd = ! loopRange.isEmpty() ? loopRange.getEnd().inSeconds()
                                                    : ctx.edit->getLength().inSeconds();
                ctx.playStop->startTimerHz (10);
            }
        }
        else
        {
            transport.stop (false, false);
            ctx.playEnd = -1;
            ctx.playStop->stopTimer();
        }

        auto res = resultObj (true, { { "playing", transport.isPlaying() } });

        if (recorded.size() > 0)
            res.getDynamicObject()->setProperty ("recorded", recorded);

        return res;
    }

    // Same rule as restPos in flow.html (declared in Dawd.h)
    double restPosition (DawdContext& ctx)
    {
        if (ctx.playCursor >= 0)
            return ctx.playCursor;

        auto& transport = ctx.edit->getTransport();

        if (auto range = transport.getLoopRange(); ! range.isEmpty())
            return range.getStart().inSeconds();

        const double pos = transport.getPosition().inSeconds();
        return pos < ctx.edit->getLength().inSeconds() ? pos : 0.0;
    }

    // playCursor {at?}: the place chosen in the ruler of the Flow UI (seconds,
    // null = none); without at only read. Every window and Play on a
    // controller take it from here. Not part of the song: no version, no undo.
    juce::var opPlayCursor (DawdContext& ctx, const juce::var& cmd)
    {
        if (cmd.hasProperty ("at"))
        {
            const auto at = cmd.getProperty ("at", {});
            const bool number = at.isInt() || at.isInt64() || at.isDouble();

            if (! at.isVoid() && ! (number && (double) at >= 0.0))
                return resultObj (false, { { "error", "at must be a time in seconds >= 0, or null for no play cursor" } });

            ctx.playCursor = number ? (double) at : -1.0;
        }

        return resultObj (true, { { "cursor", ctx.playCursor >= 0 ? juce::var (ctx.playCursor) : juce::var() } });
    }

    // Set loop marker (section or subsection by name) or switch loop mode.
    juce::var opLoop (DawdContext& ctx, const juce::var& cmd)
    {
        // A range in times would be ignored, and without section and on the call would delete the loop
        for (auto* field : { "start", "end", "length", "startBeat", "endBeat", "lengthBeats" })
            if (cmd.hasProperty (field))
                return resultObj (false, { { "error", "loop takes no " + juce::String (field) + ": give section (a section or subsection by name); "
                                                      "for a free range first addSubsection {name, start, end}, then loop {section: name}" } });

        auto& transport = ctx.edit->getTransport();
        auto sectionName = cmd.getProperty ("section", {}).toString();

        if (cmd.hasProperty ("section"))
        {
            double start = 0.0, end = 0.0;   // a section or a subsection

            if (! namedRange (*ctx.edit, sectionName, start, end) || ! (end > start))
                return resultObj (false, { { "error", "no such section: " + sectionName } });

            transport.setLoopRange ({ te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) });
        }
        else if (! cmd.hasProperty ("on"))
        {
            // Without section and without on: delete loop marker
            transport.setLoopRange ({});
            transport.looping = false;
        }

        if (cmd.hasProperty ("on"))
            transport.looping = (bool) cmd.getProperty ("on", false);

        auto loopRange = transport.getLoopRange();
        auto loop = new juce::DynamicObject();

        if (! loopRange.isEmpty())
        {
            loop->setProperty ("start", loopRange.getStart().inSeconds());
            loop->setProperty ("end", loopRange.getEnd().inSeconds());
        }

        loop->setProperty ("looping", (bool) transport.looping);

        return resultObj (true, { { "loop", juce::var (loop) } });
    }

    // Lightweight for the playhead poll (~10 Hz), nothing else in it.
    // speed: 1, or faster/slower while Ableton Link follows a session.
    // sandboxSeq: counts crash/restart/block of a plugin host (the
    // UI then reloads the state). windows: modules with an open plugin window. A window that was closed via its
    // title bar changes no version; the flow UI syncs its
    // window buttons through this (otherwise opening would take two clicks).
    // overload: the engine muted the output (overloadState), the UI shows a bar.
    // externalMidi: which External MIDI modules have their device, externalMidiPortSeq: counts
    // changes of the ports they can play (both only with such a module)
    // notSaved: why the song cannot be saved (only then), the UI shows a bar.
    // automationRecorded: what the last automation pass recorded if it ended by itself (song end),
    // until the next play
    juce::var opPosition (DawdContext& ctx, const juce::var&)
    {
        auto& transport = ctx.edit->getTransport();
        juce::Array<juce::var> windows;

        for (auto& id : openPluginWindowIds (ctx))
            windows.add (id);

        auto r = resultObj (true, { { "position", transport.getPosition().inSeconds() },
                                    { "cursor", ctx.playCursor >= 0 ? juce::var (ctx.playCursor) : juce::var() },
                                    { "playing", transport.isPlaying() },
                                    { "speed", transport.isPlaying() ? linkPlaybackSpeed() : 1.0 },
                                    { "recording", isRecording (ctx) },
                                    { "recordingEnded", ! ctx.armedTakes.empty() && ! isRecording (ctx) },
                                    { "automationCapture", captureCount (ctx) },
                                    { "windows", windows },
                                    { "sandboxSeq", (juce::int64) sandboxStatusSeq() },
                                    { "deviceViewSeq", (juce::int64) deviceViewSeq() },
                                    { "decisionSeq", (juce::int64) decisionSeq() },
                                    { "uiCommentSeq", (juce::int64) uiCommentSeq() },
                                    { "hintSeq", ctx.agent->hintSeq() },
                                    { "overload", overloadState (ctx) } });

        if (auto devices = externalMidiConnections (*ctx.edit); ! devices.isVoid())
        {
            r.getDynamicObject()->setProperty ("externalMidi", devices);
            r.getDynamicObject()->setProperty ("externalMidiPortSeq", externalMidiPortSeq());
        }

        if (auto why = ctx.tree ? notSaved (*ctx.tree) : juce::String(); why.isNotEmpty())
            r.getDynamicObject()->setProperty ("notSaved", why);

        if (! ctx.autoRecEnded.isVoid())
        {
            auto ended = new juce::DynamicObject();
            ended->setProperty ("seq", ctx.autoRecEndSeq);
            ended->setProperty ("recorded", ctx.autoRecEnded);
            r.getDynamicObject()->setProperty ("automationRecorded", juce::var (ended));
        }

        return r;
    }

    // mainMix {volumeDb?}: the fader of Main — the sum of all tracks, in the
    // render as on the device (the engine's master volume stays at 0 dB,
    // unityMasterVolume). Without volumeDb only read. The master fader of a
    // Mackie Control sends it.
    juce::var opMainMix (DawdContext& ctx, const juce::var& cmd)
    {
        auto* main = mainBusTrack (*ctx.edit);
        auto* vol = main != nullptr ? main->getVolumePlugin() : nullptr;

        if (vol == nullptr)
            return resultObj (false, { { "error", "no Main in this edit" } });

        if (cmd.hasProperty ("volumeDb"))
        {
            auto v = cmd.getProperty ("volumeDb", {});
            const double db = v;

            if (! (v.isInt() || v.isInt64() || v.isDouble()) || db < -100.0 || db > 6.0)
                return resultObj (false, { { "error", "volumeDb must be -100..6 (engine fader)" } });

            vol->setVolumeDb ((float) db);
        }

        return resultObj (true, { { "volumeDb", std::round (faderSetDb (*vol) * 100.0) / 100.0 } });
    }

    // Solo/mute per track: solo -> only solo tracks audible, no solo ->
    // all unmuted tracks. The edit updates the audibility
    // itself (value listener on mute/solo).
    juce::var opTrackMix (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) cmd.getProperty ("track", -1);
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track: " + juce::String (trackIndex) } });

        auto* track = tracks[trackIndex];

        // Mute is a listening aid like solo (decision 2026-10-20): the saved
        // value stays in the node file, undo and render
        if (cmd.hasProperty ("mute"))
            listenMute (ctx, *track, (bool) cmd.getProperty ("mute", false));

        if (cmd.hasProperty ("solo"))
            track->setSolo ((bool) cmd.getProperty ("solo", false));

        // Volume (dB) and pan (-1..1) at the fader of the track, before the sends,
        // so it affects all paths into the routing. MIDI tracks carry no audio:
        // there the fader sits at the output of their instrument. If the
        // parameter is automated, the curve applies during playback.
        juce::StringArray shared;
        juce::String instrument;
        auto* faderTrack = faderTrackOf (*ctx.edit, *track, &shared, &instrument);
        auto* vol = faderTrack != nullptr ? faderTrack->getVolumePlugin() : nullptr;

        if (cmd.hasProperty ("volumeDb") || cmd.hasProperty ("pan"))
        {
            if (faderTrack == nullptr)
                return resultObj (false, { { "error", "MIDI track " + juce::String (trackIndex)
                                                      + juce::String::fromUTF8 (" is not routed through an instrument — nothing to set the level of (pickInstrument or connect it)") } });

            if (vol == nullptr)
                return resultObj (false, { { "error", "track has no volume" } });

            auto db = (double) cmd.getProperty ("volumeDb", 0.0);
            auto pan = (double) cmd.getProperty ("pan", 0.0);

            if (cmd.hasProperty ("volumeDb") && (db < -100.0 || db > 6.0))
                return resultObj (false, { { "error", juce::String::fromUTF8 ("volumeDb must be -100..6 (engine fader) — for more, raise the instrument's own volume/output parameter or put a Limiter behind it (Gain up to +24 dB)") } });

            if (cmd.hasProperty ("pan") && (pan < -1.0 || pan > 1.0))
                return resultObj (false, { { "error", "pan must be -1..1" } });

            if (cmd.hasProperty ("volumeDb"))
                vol->setVolumeDb ((float) db);

            if (cmd.hasProperty ("pan"))
                vol->setPan ((float) pan);
        }

        auto res = resultObj (true, { { "track", trackIndex },
                                      { "mute", track->isMuted (false) },
                                      { "solo", track->isSolo (false) },
                                      { "volumeDb", vol != nullptr ? std::round (faderSetDb (*vol) * 100.0) / 100.0 : 0.0 },
                                      { "pan", vol != nullptr ? std::round (faderSetPan (*vol) * 1000.0) / 1000.0 : 0.0 } });

        if (faderTrack != nullptr && faderTrack != track)
        {
            const auto at = faderIdOf (*ctx.edit, *faderTrack);
            res.getDynamicObject()->setProperty ("fader", at);   // module at the end of the chain or instrument
            // Plain text: an agent read fader "p4" as "the fader is the reverb" (field test stil-1)
            res.getDynamicObject()->setProperty ("faderAt", "after " + at + " (" + moduleLabel (*faderTrack) + ")"
                                                 + (findRouteNode (*ctx.edit, at).cls == "instrument" ? ", the track's instrument"
                                                                                                      : ", the last module of the track's chain"));
        }

        // The listening aid says so itself (field test 1m: the agent took the
        // muted mute in the comparison for an error); only when switching on
        // (decision 2026-10-24)
        if ((bool) cmd.getProperty ("mute", false) || (bool) cmd.getProperty ("solo", false))
            res.getDynamicObject()->setProperty ("note", juce::String::fromUTF8 ("mute and solo are listening aids for playback only — render, analyze, compareReference and the other measurements ignore them; "
                                                                                 "to measure a single track use analyze {track} or renderStems, to change the mix use volumeDb or the routing"));

        if (instrument.isNotEmpty() && ! shared.isEmpty())
        {
            juce::Array<juce::var> sw;

            for (auto& s : shared)
                sw.add (s);

            res.getDynamicObject()->setProperty ("sharedWith", sw);
        }

        return res;
    }

    // Lane choice: only one lane per group plays. The active lane
    // unmuted, the siblings muted. The main lane (the target track)
    // stays on as a bus; its track mute would kill the lanes too;
    // its clips stay untouched (seed audio as the song base
    // keeps playing).
    juce::var opLaneActive (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) cmd.getProperty ("track", -1);
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track: " + juce::String (trackIndex) } });

        auto* lane = tracks[trackIndex];
        auto* dest = laneGroupOf (*lane);
        auto* groupHead = dest == nullptr ? lane : dest;

        for (auto* t : tracks)
            if (t != lane && laneGroupOf (*t) == groupHead)
                t->setMute (true);

        groupHead->setMute (false);
        lane->setMute (false);
        forgetLaneListening (ctx, *lane);

        return resultObj (true, { { "track", trackIndex } });
    }

    // Level poll (~10 Hz, not logged): peak level since the last poll
    // per group track (after fader, before the sends; lanes run into their group)
    // and for main (the sum). Without running playback -100 dB. Measured
    // at the place of the fader (faderTrackOf): after its own chain, for MIDI at the
    // instrument; the track itself carries only MIDI there. Plus lufs
    // {momentary, shortTerm, integrated} at the main output (LiveLoudness.h;
    // null without a value: no device, not yet 400 ms or 3 s, silence).
    // Per track and group also volumeDb/pan: the current fader value — during
    // playback the automation curve (state/trackMix: without a modifier).
    // The poll keeps the main measurement awake and names the main pair
    // (channels of the default output on the device)
    static void touchMainLoudness (DawdContext& ctx)
    {
        int l = -1, r = -1;

        if (auto* out = ctx.engine->getDeviceManager().getDefaultWaveOutDevice())
        {
            auto& chans = out->getChannels();

            if (chans.getNumChannels() > 0)
                l = chans[0].indexInDevice;

            if (chans.getNumChannels() > 1)
                r = chans[1].indexInDevice;
        }

        ctx.loudness->touch (l, r);
    }

    // Same scale as analyze: the master is at 0 dB
    // (unityMasterVolume), so the device output is main as in the render
    static void setLufs (juce::DynamicObject& lufs, const te::LoudnessMeter::Readings& lr)
    {
        auto lu = [] (bool valid, float v)
        {
            return valid && v > -99.9f ? juce::var (std::round (v * 10.0) / 10.0) : juce::var();
        };
        lufs.setProperty ("momentary", lu (lr.momentaryValid, lr.momentaryLufs));
        lufs.setProperty ("shortTerm", lu (lr.shortTermValid, lr.shortTermLufs));
        lufs.setProperty ("integrated", lu (lr.integratedValid, lr.integratedLufs));
    }

    juce::var opLevels (DawdContext& ctx, const juce::var&)
    {
        auto& edit = *ctx.edit;

        auto read = [&ctx] (te::AudioTrack& t) -> double
        {
            auto* lm = t.getLevelMeterPlugin();

            if (lm == nullptr)
                return -100.0;

            auto& m = ctx.meters[t.itemID.toString()];

            if (m.measurer != &lm->measurer)
            {
                // A new measurer without a previous op does not occur (clearMeters).
                // If it does: the old client stays until the process ends; the
                // old measurer might still point to it
                if (m.client != nullptr)
                    ctx.retiredMeterClients.push_back (std::move (m.client));

                m.measurer = &lm->measurer;
                m.client = std::make_unique<te::LevelMeasurer::Client>();
                m.measurer->addClient (*m.client);
            }

            float db = -100.0f;

            for (int chan = 0; chan < 2; ++chan)
                db = juce::jmax (db, m.client->getAndClearAudioLevel (chan).dB);

            return std::round (juce::jmax (-100.0f, db) * 10.0f) / 10.0;
        };

        // The value the fader has right now: during playback the automation
        // curve (and a modifier), so the UI moves an automated fader along
        auto addLiveFader = [] (juce::var& o, te::AudioTrack* faderTrack)
        {
            if (auto* vol = faderTrack != nullptr ? faderTrack->getVolumePlugin() : nullptr)
            {
                o.getDynamicObject()->setProperty ("volumeDb", std::round (juce::jmax (-100.0f, vol->getVolumeDb()) * 10.0f) / 10.0);
                o.getDynamicObject()->setProperty ("pan", std::round (vol->getPan() * 100.0f) / 100.0);
            }
        };

        juce::Array<juce::var> tracks;
        auto users = userTracks (edit);
        std::map<te::AudioTrack*, double> peakOf;

        for (int i = 0; i < users.size(); ++i)
            if (laneGroupOf (*users[i]) == nullptr)
            {
                // Read a shared instrument once (reading empties the client)
                auto* at = faderTrackOf (edit, *users[i]);
                auto* m = at != nullptr ? at : users[i];

                if (! peakOf.count (m))
                    peakOf[m] = read (*m);

                auto o = resultObj (true, { { "track", i }, { "peakDb", peakOf[m] } });
                addLiveFader (o, at);
                tracks.add (o);
            }

        for (auto& t : tracks)
            t.getDynamicObject()->removeProperty ("ok");

        // Groups (submix): at the fader of the group
        juce::Array<juce::var> groups;

        for (auto& id : groupIds (edit))
            if (auto* g = findGroupTrack (edit, id))
            {
                auto* gf = groupFaderOf (edit, *g);
                auto o = resultObj (true, { { "group", id }, { "peakDb", read (*gf) } });
                addLiveFader (o, gf);
                o.getDynamicObject()->removeProperty ("ok");
                groups.add (o);
            }

        // Live LUFS: the poll keeps the measurement awake and names the main pair
        // (channels of the default output on the device)
        auto lufs = new juce::DynamicObject();
        te::LoudnessMeter::Readings lr;

        if (ctx.loudness != nullptr)
        {
            touchMainLoudness (ctx);
            lr = ctx.loudness->readings();
        }

        setLufs (*lufs, lr);

        auto* main = mainBusTrack (edit);
        return resultObj (true, { { "tracks", tracks }, { "groups", groups },
                                  { "mainDb", main != nullptr ? read (*main) : -100.0 },
                                  { "lufs", juce::var (lufs) },
                                  { "overload", overloadState (ctx) },
                                  { "playing", edit.getTransport().isPlaying() } });
    }

    // Live analyzer (LiveAnalyzer.h): spectrum, goniometer/correlation and
    // LUFS of main (device output) or of one track (end of its chain, after
    // the fader) while playing. A display poll like levels: read-only, not
    // logged; the poll keeps the measurement of its source awake.
    juce::var opLiveAnalyzer (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        const auto source = cmd.getProperty ("source", "main").toString().trim();
        const bool isMain = source.isEmpty() || source.equalsIgnoreCase ("main") || source.equalsIgnoreCase ("master");
        te::AudioTrack* track = nullptr;

        if (! isMain)
        {
            const int idx = trackIndexFor (edit, source);
            auto users = userTracks (edit);

            if (idx < 0 || idx >= users.size())
                return resultObj (false, { { "error", "unknown source: " + source + " (main or a track name)" } });

            track = users[idx];

            if (auto* g = laneGroupOf (*track))
                track = g;
        }

        auto lufs = new juce::DynamicObject();
        auto result = resultObj (true, { { "source", isMain ? juce::String ("main") : track->getName() },
                                         { "playing", edit.getTransport().isPlaying() } });
        auto* o = result.getDynamicObject();
        const juce::uint32 now = juce::Time::getApproximateMillisecondCounter();

        // Track taps that nobody polled for a while go away
        for (auto it = ctx.liveScopes.begin(); it != ctx.liveScopes.end();)
        {
            auto& s = *it->second;

            if (now - s.lastPoll.load() > LiveScope::idleMs * 2)
            {
                if (s.measurer != nullptr)
                    s.measurer->removeAudioTap (s);

                it = ctx.liveScopes.erase (it);
            }
            else
                ++it;
        }

        // Without a device nothing plays: no data
        if (ctx.loudness == nullptr)
        {
            setLufs (*lufs, {});
            o->setProperty ("live", false);
            o->setProperty ("lufs", juce::var (lufs));
            o->setProperty ("spectrum", juce::var());
            o->setProperty ("stereo", juce::var());
            return result;
        }

        o->setProperty ("live", true);
        const LiveRing* ring = nullptr;
        double rate = 0.0;
        te::LoudnessMeter::Readings lr;

        if (isMain)
        {
            touchMainLoudness (ctx);
            lr = ctx.loudness->readings();
            ring = &ctx.loudness->samples();
            rate = ctx.loudness->ringSampleRate();
        }
        else
        {
            auto* ft = faderTrackOf (edit, *track);
            auto* meterTrack = ft != nullptr ? ft : track;
            auto* lm = meterTrack->getLevelMeterPlugin();

            if (lm == nullptr)
                return resultObj (false, { { "error", "no level meter on " + track->getName() } });

            auto& scope = ctx.liveScopes[track->itemID.toString()];

            if (scope == nullptr)
                scope = std::make_shared<LiveScope>();

            if (scope->measurer != &lm->measurer)
            {
                if (scope->measurer != nullptr)
                    scope->measurer->removeAudioTap (*scope);

                // Prepare only once per rate: a mutating op detaches the
                // tap (clearMeters), integrated LUFS goes on after it
                const double sr = ctx.engine->getDeviceManager().getSampleRate();

                if (scope->sampleRate != (sr > 0 ? sr : 44100.0))
                    scope->prepare (sr > 0 ? sr : 44100.0);
                scope->measurer = &lm->measurer;
                scope->measurer->addAudioTap (*scope);
            }

            scope->touch();
            lr = scope->meter.getReadings();
            ring = &scope->ring;
            rate = scope->sampleRate;
        }

        setLufs (*lufs, lr);
        o->setProperty ("lufs", juce::var (lufs));

        auto a = analyzeRing (*ring, rate > 0 ? rate : 44100.0);

        for (auto& p : a.getDynamicObject()->getProperties())
            o->setProperty (p.name, p.value);

        return result;
    }
}
