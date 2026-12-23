#include "Ops.h"
#include "../EngineHelpers.h"

#include <cmath>

namespace dawd
{
    // Comping (2026-10-24): in the range the lane track plays — in the comp of the
    // group, a lane of its own made of clip parts of the takes
    // (EngineHelpers compRange). Range as start/end in song seconds or
    // section with fromBeat/toBeat (beats from the section start, without = the
    // whole section; the range may run past the section end).
    // fadeMs: fade at the transitions (audio, default 10 ms, centered on
    // the boundary). The comp becomes the playing lane; laneActive still
    // selects a whole lane (also back to the comp).
    // ranges: [{track, start, end}] — several ranges in one step (one node
    // action, one undo step; "Comp the best" of the take ratings). Every
    // range is checked before the first one is put into the comp.
    static juce::var compRangesOp (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto* list = cmd.getProperty ("ranges", {}).getArray();

        if (list == nullptr || list->isEmpty())
            return resultObj (false, { { "error", "ranges needs a list of {track, start, end}" } });

        for (auto key : { "track", "start", "end", "section", "fromBeat", "toBeat" })
            if (cmd.hasProperty (key))
                return resultObj (false, { { "error", "use ranges or track with a range, not both" } });

        const auto fadeMs = (double) cmd.getProperty ("fadeMs", 10.0);

        if (fadeMs < 0.0 || fadeMs > 500.0)
            return resultObj (false, { { "error", "fadeMs must be 0..500" } });

        struct Part { te::AudioTrack* take; double start, end; };
        std::vector<Part> parts;
        auto tracks = userTracks (edit);
        te::AudioTrack* group = nullptr;

        for (int i = 0; i < list->size(); ++i)
        {
            auto& r = list->getReference (i);
            const auto at = "ranges[" + juce::String (i) + "]: ";

            if (! r.hasProperty ("track"))
                return resultObj (false, { { "error", at + "need track (the take lane that plays in the range)" } });

            auto key = r.getProperty ("track", {});
            const int ti = key.isString() ? trackIndexFor (edit, key.toString()) : (int) (double) key;

            if (ti < 0 || ti >= tracks.size())
                return resultObj (false, { { "error", at + "no such track: " + key.toString() } });

            auto* take = tracks[ti];
            auto* g = laneGroupOf (*take);

            if (g == nullptr || isCompLane (*take))
                return resultObj (false, { { "error", at + "track " + take->getName() + " is not a take lane" } });

            if (group != nullptr && g != group)
                return resultObj (false, { { "error", at + "all ranges must be takes of one track" } });

            group = g;

            if (! (r.hasProperty ("start") && r.hasProperty ("end")))
                return resultObj (false, { { "error", at + "need start and end (song seconds)" } });

            const double start = (double) r.getProperty ("start", 0.0), end = (double) r.getProperty ("end", 0.0);

            if (start < 0.0)
                return resultObj (false, { { "error", at + "start must be >= 0" } });

            if (end <= start + 0.001)
                return resultObj (false, { { "error", at + "end must lie after start" } });

            parts.push_back ({ take, start, end });
        }

        const bool midi = isMidiTrack (*group);
        te::AudioTrack* comp = nullptr;
        juce::Array<juce::var> done;

        for (auto& p : parts)
        {
            comp = compRange (edit, *p.take, p.start, p.end, midi ? 0.0 : juce::jmin (fadeMs / 1000.0, p.end - p.start));

            if (comp == nullptr)
                return resultObj (false, { { "error", "comp failed" } });

            auto* o = new juce::DynamicObject();
            o->setProperty ("track", userTracks (edit).indexOf (p.take));
            o->setProperty ("start", p.start);
            o->setProperty ("end", p.end);
            done.add (juce::var (o));
        }

        activateLane (edit, *comp);
        forgetLaneListening (ctx, *comp);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("ranges", done);

        if (! midi)
            params->setProperty ("fadeMs", fadeMs);

        recordNodeAction (ctx, "process", "compLane", juce::var (params));

        auto res = resultObj (true, { { "track", userTracks (edit).indexOf (comp) }, { "ranges", done },
                                      { "comp", compRanges (edit, *comp) } });

        if (! midi)
            res.getDynamicObject()->setProperty ("fadeMs", fadeMs);

        return res;
    }

    juce::var opCompLane (DawdContext& ctx, const juce::var& cmd)
    {
        if (cmd.hasProperty ("ranges"))
            return compRangesOp (ctx, cmd);

        auto& edit = *ctx.edit;
        auto tracks = userTracks (edit);
        const int ti = (int) (double) cmd.getProperty ("track", -1.0);

        if (! cmd.hasProperty ("track"))
            return resultObj (false, { { "error", "need track (the take lane that plays in the range)" } });

        if (ti < 0 || ti >= tracks.size())
            return resultObj (false, { { "error", "no such track: " + juce::String (ti) } });

        auto* take = tracks[ti];
        auto* group = laneGroupOf (*take);

        if (group == nullptr)
            return resultObj (false, { { "error", "track " + juce::String (ti) + juce::String::fromUTF8 (" is not a take lane — comp picks ranges from the lanes of a group "
                                                                                                    "(laneActive picks a whole lane)") } });

        if (isCompLane (*take))
            return resultObj (false, { { "error", "track " + juce::String (ti) + juce::String::fromUTF8 (" is the comp itself — pick the range from a take lane") } });

        const bool secs = cmd.hasProperty ("start") || cmd.hasProperty ("end");
        const bool beats = cmd.hasProperty ("fromBeat") || cmd.hasProperty ("toBeat");
        const bool sec = cmd.hasProperty ("section");

        if (secs && (beats || sec))
            return resultObj (false, { { "error", "use start/end (song seconds) or section with fromBeat/toBeat, not both" } });

        if (beats && ! sec)
            return resultObj (false, { { "error", juce::String::fromUTF8 ("fromBeat/toBeat count from the start of a section — give section") } });

        if (! secs && ! sec)
            return resultObj (false, { { "error", "need a range: start and end (song seconds) or section (fromBeat/toBeat optional)" } });

        if (secs && ! (cmd.hasProperty ("start") && cmd.hasProperty ("end")))
            return resultObj (false, { { "error", "need start and end (song seconds)" } });

        double start, end;

        if (secs)
        {
            start = (double) cmd.getProperty ("start", 0.0);
            end = (double) cmd.getProperty ("end", 0.0);
        }
        else
        {
            auto name = cmd.getProperty ("section", {}).toString();
            auto* section = findSection (edit, name);

            if (section == nullptr)
                return resultObj (false, { { "error", "no such section: " + name } });

            const auto ss = section->getPosition().getStart().inSeconds();
            const auto fb = (double) cmd.getProperty ("fromBeat", 0.0);

            if (fb < 0.0)
                return resultObj (false, { { "error", "fromBeat must be >= 0" } });

            start = ss + beatsToSeconds (edit, ss, fb);
            end = cmd.hasProperty ("toBeat") ? ss + beatsToSeconds (edit, ss, (double) cmd.getProperty ("toBeat", 0.0))
                                             : section->getPosition().getEnd().inSeconds();
        }

        if (start < 0.0)
            return resultObj (false, { { "error", "start must be >= 0" } });

        if (end <= start + 0.001)
            return resultObj (false, { { "error", "end must lie after start" } });

        const auto fadeMs = (double) cmd.getProperty ("fadeMs", 10.0);

        if (fadeMs < 0.0 || fadeMs > 500.0)
            return resultObj (false, { { "error", "fadeMs must be 0..500" } });

        // MIDI cuts hard (the notes belong to the part in which they start)
        const bool midi = isMidiTrack (*group);
        const double fade = midi ? 0.0 : juce::jmin (fadeMs / 1000.0, end - start);
        auto* comp = compRange (edit, *take, start, end, fade);

        if (comp == nullptr)
            return resultObj (false, { { "error", "comp failed" } });

        activateLane (edit, *comp);
        forgetLaneListening (ctx, *comp);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", ti);
        params->setProperty ("start", start);
        params->setProperty ("end", end);

        if (! midi)
            params->setProperty ("fadeMs", fadeMs);

        recordNodeAction (ctx, "process", "compLane", juce::var (params));

        auto res = resultObj (true, { { "track", userTracks (edit).indexOf (comp) }, { "lane", ti },
                                      { "start", start }, { "end", end }, { "comp", compRanges (edit, *comp) } });

        if (! midi)
            res.getDynamicObject()->setProperty ("fadeMs", fadeMs);

        return res;
    }
}
