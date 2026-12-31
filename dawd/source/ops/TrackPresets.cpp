#include "ChainCapture.h"
#include "../Ara.h"
#include "../OpRegistry.h"
#include "../Origins.h"
#include "../Routing.h"
#include "../Undo.h"

#include <set>

// Track presets (ARCHITECTURE.md, track presets): a whole track under a name —
// its modules with their state and wiring, fader, automation, modifiers, and
// its clips with their lanes (takes, comp) — loadable in every project as a
// new track.
//
// The chain is stored like a recipe (captureChain: op steps with
// placeholders), the clips as their engine state (clips.xml). Storage: one
// folder per preset, <config>/track-presets/<id>/ with preset.json, state/,
// clips.xml and media/. Audio inside the project folder is copied into media/
// and on load into the media/ of the target project, so neither project nor
// preset depends on the other; files outside the project keep their path.
//
// Places are beats from the start of the section the first clip (or the first
// automation point) lies in; loadTrackPreset puts them at the start of the
// target section, like applyRecipe.
namespace dawd
{
    namespace
    {
        const int maxName = 40;   // like a track name
        const juce::String mediaMark ("$media/"), mediaAbsMark ("$media-abs/"), laneMark ("$lane");
        const juce::Identifier clipsTag ("TRACKCLIPS"), laneTag ("LANE"), entryTag ("ENTRY");

        juce::var err (const juce::String& e)
        {
            return resultObj (false, { { "error", e } });
        }

        juce::File presetsDir (DawdContext& ctx)
        {
            return ctx.configDir.getChildFile ("track-presets");
        }

        struct Found
        {
            juce::File dir;
            juce::var preset;
        };

        std::vector<Found> allPresets (DawdContext& ctx)
        {
            std::vector<Found> out;

            for (auto& d : presetsDir (ctx).findChildFiles (juce::File::findDirectories, false))
                if (auto v = juce::JSON::parse (d.getChildFile ("preset.json")); v.getProperty ("name", {}).toString().isNotEmpty())
                    out.push_back ({ d, v });

            std::sort (out.begin(), out.end(), [] (auto& a, auto& b)
            {
                return a.preset.getProperty ("name", {}).toString().compareNatural (b.preset.getProperty ("name", {}).toString()) < 0;
            });
            return out;
        }

        std::optional<Found> findPreset (DawdContext& ctx, const juce::String& name)
        {
            for (auto& f : allPresets (ctx))
                if (f.preset.getProperty ("name", {}).toString().equalsIgnoreCase (name.trim()))
                    return f;

            return std::nullopt;
        }

        // What the UI and an agent choose by: no steps, no states
        juce::var summary (const Found& f)
        {
            auto* o = new juce::DynamicObject();

            for (auto key : { "name", "type", "plugins", "clips", "lanes", "beats", "bpm", "created" })
                o->setProperty (key, f.preset.getProperty (key, {}));

            return juce::var (o);
        }

        // Copy into dir under a free name; the same content is taken once
        juce::File copyInto (const juce::File& file, const juce::File& dir)
        {
            auto dest = dir.getChildFile (file.getFileName());

            for (int n = 2; dest.existsAsFile() && ! dest.hasIdenticalContentTo (file); ++n)
                dest = dir.getChildFile (file.getFileNameWithoutExtension() + "-" + juce::String (n) + file.getFileExtension());

            if (! dest.existsAsFile() && ! (dir.createDirectory().wasOk() && file.copyFileTo (dest)))
                return {};

            recordOrigins (dest, { file.getFullPathName() });   // licence block: source of the copy
            return dest;
        }

        // Files named by a tree (clip source, original of clip FX, pitch
        // correction and warp, samples of a sampler): fn gives the new text
        void mapFiles (juce::ValueTree v, const std::function<juce::String (const juce::String&)>& fn)
        {
            for (auto key : { "source", "file" })
                if (v.hasProperty (key))
                    if (auto old = v.getProperty (key).toString(); old.isNotEmpty())
                        if (auto now = fn (old); now != old)
                            v.setProperty (key, now, nullptr);

            for (auto c : v)
                mapFiles (c, fn);
        }

        // Project file -> media/ of the preset ("$media/x.wav"), anything else
        // -> its full path (a path relative to this project fits no other one)
        juce::String toPreset (te::Edit& edit, const juce::File& project, const juce::File& media, const juce::String& text, juce::String& error)
        {
            if (text.containsOnly ("0123456789.-+eE"))   // warp marker: seconds
                return text;

            auto file = te::SourceFileReference::findFileFromString (edit, text);

            if (! file.existsAsFile())
                return text;

            if (! file.isAChildOf (project))
                return file.getFullPathName();

            auto copy = copyInto (file, media);

            if (copy == juce::File())
            {
                error = "cannot copy " + file.getFileName();
                return text;
            }

            return (juce::File::isAbsolutePath (text) ? mediaAbsMark : mediaMark) + copy.getFileName();
        }

        juce::String fromPreset (te::Edit& edit, const juce::File& project, const juce::File& media, const juce::String& text, juce::String& error)
        {
            const bool absolute = text.startsWith (mediaAbsMark);

            if (! absolute && ! text.startsWith (mediaMark))
                return text;

            auto file = media.getChildFile (text.fromFirstOccurrenceOf ("/", false, false));
            auto copy = file.existsAsFile() ? copyInto (file, project.getChildFile ("media")) : juce::File();

            if (copy == juce::File())
            {
                error = "cannot copy " + file.getFileName() + " into the project";
                return text;
            }

            return absolute ? copy.getFullPathName() : te::SourceFileReference::findPathFromFile (edit, copy, true);
        }

        // The same over a .dawdpreset (built-in plugins carry their state as XML)
        juce::String mapStateFile (const juce::File& file, const juce::File& target, const std::function<juce::String (const juce::String&)>& fn)
        {
            auto xml = juce::parseXML (file);

            if (xml == nullptr)
                return "cannot read " + file.getFileName();

            for (auto* child : xml->getChildIterator())
                if (! child->isTextElement())
                {
                    auto tree = juce::ValueTree::fromXml (*child);
                    mapFiles (tree, fn);
                    xml->replaceChildElement (child, tree.createXml().release());
                    break;   // one plugin state per file
                }

            return target.getParentDirectory().createDirectory() && xml->writeTo (target) ? juce::String() : "cannot write " + target.getFileName();
        }

        double beatOf (te::Edit& edit, double seconds)
        {
            return edit.tempoSequence.toBeats (te::TimePosition::fromSeconds (seconds)).inBeats();
        }

        double secondOf (te::Edit& edit, double beat)
        {
            return edit.tempoSequence.toTime (te::BeatPosition::fromBeats (beat)).inSeconds();
        }

        // Material in beats: length and offset follow the tempo of the song
        bool followsTempo (te::Clip& c)
        {
            auto* ac = dynamic_cast<te::AudioClipBase*> (&c);
            return ac == nullptr || ac->getAutoTempo();
        }

        juce::String nodeName (te::Edit& edit, const juce::String& id)
        {
            if (id.startsWithChar ('t'))
            {
                auto tracks = userTracks (edit);
                auto i = id.substring (1).getIntValue();
                return i < tracks.size() ? tracks[i]->getName() : id;
            }

            if (auto* m = findModuleTrack (edit, id))
            {
                auto label = moduleLabel (*m);
                auto* p = modulePlugin (*m);
                return label.isNotEmpty() ? label : p != nullptr ? pluginDisplayName (*p) : id;
            }

            return id;
        }

        juce::var toVar (const juce::StringArray& a)
        {
            juce::Array<juce::var> out;

            for (auto& s : a)
                out.add (s);

            return out;
        }

        juce::var params (std::initializer_list<std::pair<juce::Identifier, juce::var>> props)
        {
            auto* o = new juce::DynamicObject();

            for (auto& [k, v] : props)
                o->setProperty (k, v);

            return juce::var (o);
        }
    }

    // {track, name? (default: the track name), clips? (default true)}: the same name replaces
    juce::var opSaveTrackPreset (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto users = userTracks (edit);
        auto index = (int) (double) cmd.getProperty ("track", -1.0);

        if (index < 0 || index >= users.size())
            return err ("no such track");

        auto* track = laneGroupOf (*users[index]) != nullptr ? laneGroupOf (*users[index]) : users[index];
        index = users.indexOf (track);

        if (auto e = frozenTrackError (ctx, index); e.isNotEmpty())
            return err (e);

        const auto name = cmd.getProperty ("name", track->getName()).toString().trim();

        if (name.isEmpty())
            return err ("name must not be empty");

        if (name.length() > maxName)
            return err ("name too long (max " + juce::String (maxName) + " characters)");

        const bool withClips = cmd.getProperty ("clips", true);
        const auto tid = "t" + juce::String (index);
        const auto project = ctx.tree->projectDir;
        edit.flushState();

        // Its chain, also an instrument it shares, and what only it feeds
        CaptureSpec spec;
        spec.routing = routingState (edit, true);
        spec.onlyTrack = tid;
        spec.title = name;

        std::map<juce::String, juce::StringArray> reach;

        if (auto* srcs = spec.routing.getProperty ("sources", {}).getArray())
            for (auto& s : *srcs)
                reach[s.getProperty ("id", {}).toString()] = reachableModules (edit, spec.routing, s.getProperty ("id", {}).toString());

        if (auto* chains = spec.routing.getProperty ("chains", {}).getArray())
            for (auto& c : *chains)
                if (c.getProperty ("id", {}).toString() == tid)
                    if (auto* list = c.getProperty ("plugins", {}).getArray())
                        for (auto& p : *list)
                            if (! isMasterModule (edit, p.toString()))
                                spec.modules.addIfNotAlreadyThere (p.toString());

        // Tracks that play the same module directly (two MIDI tracks into one
        // instrument) share its whole chain; what any other track reaches
        // too is a bus of the song
        juce::StringArray direct, partners { tid };

        if (auto* edges = spec.routing.getProperty ("edges", {}).getArray())
            for (int pass = 0; pass < 2; ++pass)
                for (auto& e : *edges)
                {
                    const auto from = e.getProperty ("from", {}).toString(), to = e.getProperty ("to", {}).toString();
                    auto* mt = isMidiTrack (*track) ? findModuleTrack (edit, to) : nullptr;

                    if (mt == nullptr || isMasterModule (edit, to))
                        continue;

                    if (pass == 0 && from == tid)
                        direct.addIfNotAlreadyThere (to);
                    else if (pass == 1 && from.startsWithChar ('t') && direct.contains (to))
                        partners.addIfNotAlreadyThere (from);
                }

        for (auto& m : reach[tid])
        {
            bool shared = false;

            for (auto& [sid, r] : reach)
                shared = shared || (! partners.contains (sid) && r.contains (m));

            if (! shared)
                spec.modules.addIfNotAlreadyThere (m);
        }

        spec.ownedBy = [&] (const juce::String&, const juce::String& m) { return spec.modules.contains (m); };

        // Clips per lane; the first one decides from where places count
        struct Lane { te::AudioTrack* track; juce::Array<te::Clip*> clips; };
        std::vector<Lane> lanes;
        int clipCount = 0;

        if (withClips)
            for (auto* t : users)
                if ((t == track && ! t->getClips().isEmpty()) || laneGroupOf (*t) == track)
                {
                    lanes.push_back ({ t, {} });

                    for (auto* c : t->getClips())
                    {
                        lanes.back().clips.add (c);
                        spec.materialStart = juce::jmin (spec.materialStart, c->getPosition().getStart().inSeconds());
                        ++clipCount;
                    }
                }

        // Written next to the presets first: a failure keeps the old one
        auto previous = findPreset (ctx, name);
        auto work = ctx.configDir.getChildFile ("track-presets-update");
        work.deleteRecursively();
        const juce::ScopeGuard cleanUp { [&] { work.deleteRecursively(); } };
        const auto media = work.getChildFile ("media");
        spec.stateDir = work.getChildFile ("state");

        if (! work.createDirectory())
            return err ("cannot create " + work.getFullPathName());

        ChainCapture chain;

        if (auto e = captureChain (edit, spec, chain); e.isNotEmpty())
            return err (e);

        const double origin = chain.section != nullptr ? chain.section->getPosition().getStart().inSeconds() : 0.0;
        const double originBeat = beatOf (edit, origin);
        juce::String fileError;
        auto store = [&] (const juce::String& text) { return toPreset (edit, project, media, text, fileError); };

        for (auto& f : spec.stateDir.findChildFiles (juce::File::findFiles, false, "*.dawdpreset"))
            if (auto e = mapStateFile (f, f, store); e.isNotEmpty())
                return err (e);

        // Names the modules carry in this song ("Echo"), not part of their state
        juce::StringArray plugins;

        for (auto& m : chain.modules)
        {
            plugins.add (m.getProperty ("plugin", {}).toString());

            if (auto* mt = findModuleTrack (edit, m.getProperty ("source", {}).toString()))
                if (auto label = moduleLabel (*mt); label.isNotEmpty())
                    m.getDynamicObject()->setProperty ("label", label);
        }

        // Connections to what stays in the song: shared reverbs, groups, other tracks
        juce::StringArray leftOut;
        auto inside = [&] (const juce::String& id) { return id == tid || spec.modules.contains (id); };
        auto note = [&] (const char* list, const juce::String& what)
        {
            if (auto* edges = spec.routing.getProperty (list, {}).getArray())
                for (auto& e : *edges)
                {
                    const auto from = e.getProperty ("from", {}).toString(), to = e.getProperty ("to", {}).toString();

                    if (to == "main" || isMasterModule (edit, to) || inside (from) == inside (to))
                        continue;

                    // Another track that plays the shared instrument is no loss
                    if (what.isEmpty() && inside (to))
                        continue;

                    leftOut.addIfNotAlreadyThere ((what.isEmpty() ? juce::String ("connection") : what) + " " + nodeName (edit, from) + " > " + nodeName (edit, to));
                }
        };
        note ("edges", {});
        note ("sidechains", "sidechain");
        note ("feedback", "feedback");

        // Clips
        juce::ValueTree clips (clipsTag);
        double endBeat = originBeat;

        for (auto& lane : lanes)
        {
            juce::ValueTree l (laneTag);
            auto& mutes = listeningMutes (ctx, edit);
            auto heard = mutes.find (lane.track->itemID.toString());
            l.setProperty ("muted", heard != mutes.end() ? heard->second : lane.track->isMuted (false), nullptr);
            l.setProperty ("comp", isCompLane (*lane.track), nullptr);
            l.setProperty ("own", lane.track == track, nullptr);

            for (auto* c : lane.clips)
            {
                keepAraEditsForCopy (*c);
                c->flushStateToValueTree();
                auto pos = c->getPosition();
                const double from = beatOf (edit, pos.getStart().inSeconds()), to = beatOf (edit, pos.getEnd().inSeconds());
                endBeat = juce::jmax (endBeat, to);

                auto state = c->state.createCopy();
                mapFiles (state, store);

                // Comp part: its take as the number of the lane
                if (auto* take = compSourceOf (edit, *c))
                    for (size_t i = 0; i < lanes.size(); ++i)
                        if (lanes[i].track == take)
                            state.setProperty ("dawdCompFrom", laneMark + juce::String ((int) i), nullptr);

                juce::ValueTree e (entryTag);
                e.setProperty ("beat", from - originBeat, nullptr);
                e.setProperty ("seconds", pos.getStart().inSeconds() - origin, nullptr);

                if (followsTempo (*c))
                {
                    e.setProperty ("beats", to - from, nullptr);
                    e.setProperty ("offsetBeats", pos.getOffset().inSeconds() * edit.tempoSequence.getBeatsPerSecondAt (pos.getStart()), nullptr);
                }

                e.appendChild (state, nullptr);
                l.appendChild (e, nullptr);
            }

            clips.appendChild (l, nullptr);
        }

        if (fileError.isNotEmpty())
            return err (fileError);

        if (auto xml = clips.createXml(); withClips && (xml == nullptr || ! xml->writeTo (work.getChildFile ("clips.xml"))))
            return err ("cannot write clips.xml");

        const auto bpm = edit.tempoSequence.getBpmAt (te::TimePosition::fromSeconds (origin));
        auto preset = params ({ { "format", "unidaw-track-preset" }, { "version", 1 }, { "name", name },
                                { "type", isMidiTrack (*track) ? "midi" : "audio" }, { "track", track->getName() },
                                { "plugins", toVar (plugins) }, { "clips", clipCount }, { "lanes", (int) lanes.size() },
                                { "beats", std::round ((endBeat - originBeat) * 1000.0) / 1000.0 }, { "bpm", std::round (bpm * 1000.0) / 1000.0 },
                                { "modules", chain.modules }, { "steps", chain.steps }, { "leftOut", toVar (leftOut) },
                                { "created", juce::Time::getCurrentTime().toISO8601 (true) } });

        if (! work.getChildFile ("preset.json").replaceWithText (juce::JSON::toString (preset) + "\n"))
            return err ("cannot write preset.json");

        auto dir = previous ? previous->dir : presetsDir (ctx).getChildFile (juce::Uuid().toString().substring (0, 12));

        if (previous && ! previous->dir.deleteRecursively())
            return err ("cannot replace " + previous->dir.getFullPathName());

        dir.getParentDirectory().createDirectory();

        if (! work.moveFileTo (dir))
            return err ("cannot write " + dir.getFullPathName());

        auto res = summary ({ dir, preset });
        auto* o = res.getDynamicObject();
        o->setProperty ("ok", true);
        o->setProperty ("replaced", previous.has_value());
        o->setProperty ("dir", dir.getFullPathName());

        if (! leftOut.isEmpty())
            o->setProperty ("leftOut", toVar (leftOut));

        return res;
    }

    juce::var opListTrackPresets (DawdContext& ctx, const juce::var&)
    {
        juce::Array<juce::var> list;

        for (auto& f : allPresets (ctx))
            list.add (summary (f));

        return resultObj (true, { { "presets", list } });
    }

    juce::var opDeleteTrackPreset (DawdContext& ctx, const juce::var& cmd)
    {
        const auto name = cmd.getProperty ("name", {}).toString();
        auto found = findPreset (ctx, name);

        if (! found)
            return err ("no such track preset: " + name + " (see listTrackPresets)");

        if (! found->dir.deleteRecursively())
            return err ("cannot delete " + found->dir.getFullPathName());

        return resultObj (true, { { "name", found->preset.getProperty ("name", {}) } });
    }

    // {name, section? (default: under the playhead), clips? (default true)}: a
    // new track at the end; clips: false leaves out clips and automation.
    // One collect action, one undo step; a failure leaves nothing behind
    juce::var opLoadTrackPreset (DawdContext& ctx, const juce::var& cmd)
    {
        const auto name = cmd.getProperty ("name", {}).toString();
        auto found = findPreset (ctx, name);

        if (! found)
            return err ("no such track preset: " + name + " (see listTrackPresets)");

        const auto& preset = found->preset;

        if ((int) preset.getProperty ("version", 0) != 1)
            return err ("track preset was saved by a newer unidaw: " + name);

        const bool withClips = cmd.getProperty ("clips", true);
        const auto project = ctx.tree->projectDir;
        const auto media = found->dir.getChildFile ("media");
        auto* section = cmd.hasProperty ("section") ? findSection (*ctx.edit, cmd.getProperty ("section", {}).toString())
                                                    : sectionUnder (*ctx.edit, ctx.edit->getTransport().getPosition().inSeconds());

        if (cmd.hasProperty ("section") && section == nullptr)
            return err ("no such section: " + cmd.getProperty ("section", {}).toString());

        const double target = section != nullptr ? section->getPosition().getStart().inSeconds() : 0.0;
        const auto sectionName = section != nullptr ? section->getName() : juce::String();

        if (! canSnapshot (ctx))
            return err ("no tree / no edit");

        // The steps run as ops of their own, but belong to this one: no
        // auto-branch, no undo steps and no node actions between them
        const auto before = takeSnapshot (ctx);
        auto& tree = *ctx.tree;
        const bool autoBranch = tree.autoBranch;
        const auto focus = tree.find (tree.current)->focus;
        const auto states = juce::File::createTempFile ({});   // module states with the paths of this project
        const juce::ScopeGuard restore { [&] { tree.autoBranch = autoBranch; ctx.oneUndoStep = false; states.deleteRecursively(); } };
        tree.autoBranch = false;
        ctx.oneUndoStep = true;

        auto fail = [&] (const juce::String& e)
        {
            restoreSnapshot (ctx, before);
            tree.find (tree.current)->focus = focus;
            return err ("cannot load the track preset " + name + ": " + e);
        };

        juce::String fileError;
        auto place = [&] (const juce::String& text) { return fromPreset (*ctx.edit, project, media, text, fileError); };

        for (auto& f : found->dir.getChildFile ("state").findChildFiles (juce::File::findFiles, false, "*.dawdpreset"))
            if (auto e = mapStateFile (f, states.getChildFile ("state").getChildFile (f.getFileName()), place); e.isNotEmpty())
                return fail (e);

        // The track, under a free name
        const auto type = preset.getProperty ("type", "audio").toString();
        const auto wanted = preset.getProperty ("track", {}).toString();
        const int index = userTracks (*ctx.edit).size();
        auto trackName = wanted;

        for (int n = 2; checkTrackName (*ctx.edit, index, trackName).isNotEmpty() && n < 1000; ++n)
            trackName = wanted.substring (0, 36) + " " + juce::String (n);

        if (auto r = executeOp (ctx, "createTrack", params ({ { "type", type }, { "name", trackName } })); ! (bool) r.getProperty ("ok", false))
            return fail (r.getProperty ("error", {}).toString());

        Bindings bound;
        bindValue (bound, "$recipe", states.getFullPathName());
        bindValue (bound, "$track", index);

        if (auto* steps = preset.getProperty ("steps", {}).getArray())
            for (auto& s : *steps)
            {
                const auto op = s.getProperty ("op", {}).toString();

                if (op == "setAutomation" && ! withClips)
                    continue;

                if (auto r = playStep (ctx, s, bound, target); ! (bool) r.getProperty ("ok", false))
                    return fail (op + " " + s.getProperty ("params", {}).getProperty ("name", {}).toString() + ": " + r.getProperty ("error", {}).toString());
            }

        auto& edit = *ctx.edit;
        relinkKitSamples (edit);

        // Labels are unique in a song: "Echo" becomes "Echo 2"
        if (auto* mods = preset.getProperty ("modules", {}).getArray())
            for (auto& m : *mods)
                if (auto label = m.getProperty ("label", {}).toString(); label.isNotEmpty())
                    for (auto& [ref, id] : bound)
                        if (ref == m.getProperty ("ref", {}).toString())
                            if (auto* mt = findModuleTrack (edit, id.toString()))
                                for (int n = 1; n < 1000; ++n)
                                {
                                    const auto free = n == 1 ? label : label + " " + juce::String (n);

                                    if (checkModuleLabel (edit, id.toString(), free).isEmpty())
                                    {
                                        setModuleLabel (*mt, free);
                                        break;
                                    }
                                }

        // Clips on their lanes
        auto* track = userTracks (edit)[index];
        const double targetBeat = beatOf (edit, target);
        int clipCount = 0, keepSpeed = 0;
        auto clips = withClips && found->dir.getChildFile ("clips.xml").existsAsFile()
                         ? juce::ValueTree::fromXml (found->dir.getChildFile ("clips.xml").loadFileAsString()) : juce::ValueTree();

        if (withClips && (int) preset.getProperty ("clips", 0) > 0 && ! clips.isValid())
            return fail ("cannot read clips.xml");

        juce::Array<te::AudioTrack*> lanes;
        bool comped = false;

        for (auto l : clips)
        {
            auto* lane = track;
            comped = comped || (bool) l.getProperty ("comp", false);

            if (! (bool) l.getProperty ("own", false))
            {
                lane = makeLaneTrack (edit, *track);

                if (lane == nullptr)
                    return fail ("cannot create a lane");

                if ((bool) l.getProperty ("comp", false))
                {
                    lane->state.setProperty ("dawdComp", true, nullptr);
                    lane->setName (track->getName() + ".comp");
                }
            }

            lane->setMute ((bool) l.getProperty ("muted", false));
            lanes.add (lane);
        }

        std::map<juce::String, juce::String> links;   // link id of the preset -> of this song

        for (int i = 0; i < lanes.size(); ++i)
            for (auto entry : clips.getChild (i))
            {
                auto state = entry.getChild (0).createCopy();
                te::EditItemID::remapIDs (state, nullptr, edit);
                mapFiles (state, place);

                if (fileError.isNotEmpty())
                    return fail (fileError);

                // The parts of a comp must meet at another tempo too: audio that
                // keeps its speed keeps its distance in seconds there
                const double from = comped && ! entry.hasProperty ("beats") ? target + (double) entry.getProperty ("seconds")
                                                                            : secondOf (edit, targetBeat + (double) entry.getProperty ("beat"));
                state.setProperty (te::IDs::start, from, nullptr);

                if (entry.hasProperty ("beats"))
                {
                    const auto beatsPerSecond = edit.tempoSequence.getBeatsPerSecondAt (te::TimePosition::fromSeconds (from));
                    state.setProperty (te::IDs::length, secondOf (edit, targetBeat + (double) entry.getProperty ("beat") + (double) entry.getProperty ("beats")) - from, nullptr);
                    state.setProperty (te::IDs::offset, (double) entry.getProperty ("offsetBeats") / beatsPerSecond, nullptr);
                }
                else
                    ++keepSpeed;

                if (auto link = state.getProperty ("dawdAlias").toString(); link.isNotEmpty())
                {
                    if (links.count (link) == 0)
                        links[link] = juce::Uuid().toString().substring (0, 8);

                    state.setProperty ("dawdAlias", links[link], nullptr);
                }

                if (auto take = state.getProperty ("dawdCompFrom").toString(); take.startsWith (laneMark))
                    if (auto* source = lanes[take.substring (laneMark.length()).getIntValue()])
                        state.setProperty ("dawdCompFrom", source->itemID.toString(), nullptr);

                if (te::insertClipWithState (*lanes[i], state) == nullptr)
                    return fail ("cannot insert the clip " + state.getProperty (te::IDs::name).toString());

                ++clipCount;
            }

        auto newSection = autoSection (edit);
        saveCurrentEdit (ctx);

        auto* node = tree.find (tree.current);
        node->actions = before.actions;
        node->focus = focus;   // executeOp sets it (and the label) for the whole op
        recordNodeAction (ctx, "collect", "loadTrackPreset", params ({ { "name", preset.getProperty ("name", {}) }, { "track", index },
                                                                       { "type", type }, { "section", sectionName }, { "clips", clipCount } }));
        recordAutoSection (ctx, newSection);

        juce::Array<juce::var> modules;

        for (auto& [ref, id] : bound)
            if (ref.startsWith ("$p") )
                modules.add (id);

        auto res = resultObj (true, { { "name", preset.getProperty ("name", {}) }, { "index", index }, { "track", track->getName() },
                                      { "modules", modules }, { "clips", clipCount }, { "section", sectionName } });
        auto* o = res.getDynamicObject();

        if (auto* left = preset.getProperty ("leftOut", {}).getArray(); left != nullptr && ! left->isEmpty())
            o->setProperty ("leftOut", preset.getProperty ("leftOut", {}));

        if (! newSection.isVoid())
            o->setProperty ("autoSection", newSection);

        const double bpm = preset.getProperty ("bpm", 0.0), here = edit.tempoSequence.getBpmAt (te::TimePosition::fromSeconds (target));

        if (keepSpeed > 0 && std::abs (bpm - here) > 0.01)
            o->setProperty ("warning", juce::String (keepSpeed) + " audio clip(s) keep the speed of " + juce::String (bpm, 1) + " BPM, the song has "
                                         + juce::String (here, 1) + " BPM (stretchClip {followTempo: true} fits them)");

        return res;
    }
}
