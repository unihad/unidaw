#include "Ops.h"
#include "../EngineHelpers.h"

// Song structure: create, adjust, move, copy and
// delete sections. Node actions (collect, deleteSection process): the node
// remembers that something happened to the structure here. The flow UI
// controls section management completely from the linear track view: names, length
// and colour are therefore optional (defaults here), the name is
// "Section N". Sections are time ranges, the material is free (since
// 2026-10-24): every op works through the time-range helpers in
// EngineHelpers (insertTime, removeTime, duplicateTime, reorderTime).
namespace dawd
{
    namespace
    {
        // "#rrggbb" or "rrggbb"; invalid lengths give transparent.
        juce::Colour parseColour (juce::String s)
        {
            s = s.trim().removeCharacters ("#");

            if (s.length() == 6)
                s = "ff" + s;

            if (s.length() != 8)
                return {};

            return juce::Colour::fromString (s);
        }

        juce::String colourParam (juce::Colour c)
        {
            return "#" + c.toDisplayString (false);
        }

        // Effective tempo of a section (inherited or own)
        SectionTempo tempoOf (te::Edit& edit, te::MarkerClip& section)
        {
            auto secs = sortedSections (edit);
            auto tempos = sectionTempos (edit);

            for (size_t i = 0; i < secs.size(); ++i)
                if (secs[i] == &section)
                    return tempos[i];

            return {};
        }

        double barsOf (te::Edit& edit, te::MarkerClip& section, const SectionTempo& t)
        {
            return std::round (sectionBars (edit, section, t) * 1000.0) / 1000.0;
        }

        // Tempo parameter of a section op (void = not set)
        juce::var optional (const juce::var& cmd, const char* key)
        {
            return cmd.hasProperty (key) ? cmd.getProperty (key, {}) : juce::var();
        }
    }

    // Create section: name/length/colour optional (defaults: "Section N",
    // defaultSectionLength, next palette colour). Position first/last/
    // after a named one; without existing sections the choice is dropped:
    // the first section starts at 0.
    juce::var opAddSection (DawdContext& ctx, const juce::var& cmd)
    {
        auto sections = sortedSections (*ctx.edit);
        auto name = cmd.getProperty ("name", {}).toString().trim();

        if (name.isEmpty())
            name = nextSectionName (*ctx.edit);

        auto bpm = optional (cmd, "bpm");
        auto timeSig = optional (cmd, "timeSig");
        bool hasBars = cmd.hasProperty ("bars");
        auto bars = (double) cmd.getProperty ("bars", 0.0);

        if (auto err = validateSectionTempo (bpm, timeSig); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (hasBars && ! (bars > 0.0))
            return resultObj (false, { { "error", "bars must be positive" } });

        double length = cmd.hasProperty ("length") ? (double) cmd.getProperty ("length", 0.0)
                                                   : defaultSectionLength;

        if (! (length > 0.0))
            return resultObj (false, { { "error", "length must be positive" } });

        if (findSection (*ctx.edit, name) != nullptr)
            return resultObj (false, { { "error", "section exists: " + name } });

        // after alone is enough (field test 3: {after: "Refrain"} without
        // position silently landed at the end)
        auto position = cmd.getProperty ("position", cmd.hasProperty ("after") ? "after" : "last").toString();

        if (cmd.hasProperty ("after") && position != "after")
            return resultObj (false, { { "error", "after needs position 'after' (or leave position out) - got position '" + position + "'" } });

        double start = 0.0;
        bool shift = false;

        if (! sections.empty())
        {
            if (position == "after")
            {
                auto after = cmd.getProperty ("after", {}).toString();
                auto* anchor = findSection (*ctx.edit, after);

                if (anchor == nullptr)
                    return resultObj (false, { { "error", "no such section: " + after } });

                start = anchor->getPosition().getEnd().inSeconds();
            }
            else if (position == "first")
            {
                start = 0.0;
            }
            else if (position == "last")
            {
                start = sections.back()->getPosition().getEnd().inSeconds();
            }
            else
            {
                return resultObj (false, { { "error", "position must be first, last or after (with after: <section name>)" } });
            }

            shift = true;
        }

        // Length in bars: at the tempo of the new section (own or inherited from the
        // section before)
        auto tempo = tempoBefore (*ctx.edit, start);

        if (! bpm.isVoid() && (double) bpm > 0.0)
            tempo.bpm = (double) bpm;

        if (! timeSig.isVoid() && timeSig.toString().isNotEmpty())
        {
            tempo.num = timeSig.toString().upToFirstOccurrenceOf ("/", false, false).getIntValue();
            tempo.den = timeSig.toString().fromFirstOccurrenceOf ("/", false, false).getIntValue();
        }

        if (hasBars)
            length = bars * tempo.barSeconds();

        const auto offsets = followTempoOffsets (*ctx.edit);

        // Insert time: later sections, clips and automation move
        // to the right, a clip over the insert point is split there
        if (shift)
            insertTime (*ctx.edit, start, length);

        auto colour = cmd.hasProperty ("color")
                          ? parseColour (cmd.getProperty ("color", {}).toString())
                          : nextSectionColour (*ctx.edit);

        if (colour.isTransparent())
            colour = nextSectionColour (*ctx.edit);

        auto end = start + length;
        auto* section = insertSection (*ctx.edit, name, start, end, colour);

        if (section == nullptr)
            return resultObj (false, { { "error", "cannot insert section" } });

        setSectionTempo (*section, bpm, timeSig);
        applySectionTempos (*ctx.edit);
        keepOffsetBeats (*ctx.edit, offsets);
        saveCurrentEdit (ctx);
        recordNodeAction (ctx, "collect", "addSection");

        auto eff = tempoOf (*ctx.edit, *section);
        return resultObj (true, { { "name", name }, { "start", start },
                                  { "end", end }, { "length", length },
                                  { "color", colourParam (colour) },
                                  { "bpm", eff.bpm }, { "timeSig", eff.timeSig() },
                                  { "bars", barsOf (*ctx.edit, *section, eff) } });
    }

    // Adjust an existing section: rename, change colour, boundary and/or length.
    // Start = boundary between the sections (the predecessor ends
    // there, the length of the section changes; the first section starts
    // fixed at 0; clips stay where they are); length = drag the end:
    // lengthening inserts time at the end (a clip over the end is
    // split, the later part moves along), shortening removes time at the end
    // (clips there are cut off); everything behind moves along. No gaps
    // in the arrangement.
    juce::var opUpdateSection (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString();
        auto* section = findSection (*ctx.edit, name);

        if (section == nullptr)
            return resultObj (false, { { "error", "no such section: " + name } });

        auto newLabel = cmd.getProperty ("label", {}).toString();
        bool hasStart = cmd.hasProperty ("start");
        bool hasLength = cmd.hasProperty ("length");
        double newStart = hasStart ? (double) cmd.getProperty ("start", 0.0) : -1.0;
        double newLength = hasLength ? (double) cmd.getProperty ("length", 0.0) : -1.0;
        auto colourParamStr = cmd.getProperty ("color", {}).toString();
        auto bpm = optional (cmd, "bpm");
        auto timeSig = optional (cmd, "timeSig");
        bool hasBars = cmd.hasProperty ("bars");
        auto bars = (double) cmd.getProperty ("bars", 0.0);

        auto ramp = optional (cmd, "ramp");

        if (newLabel.isEmpty() && ! (newLength > 0.0) && ! hasStart && colourParamStr.isEmpty()
            && bpm.isVoid() && timeSig.isVoid() && ! hasBars && ramp.isVoid())
            return resultObj (false, { { "error", "nothing to update (label, start, length, bars, color, bpm, timeSig or ramp)" } });

        if (auto err = validateSectionTempo (bpm, timeSig); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (! ramp.isVoid() && ! ramp.isBool())
            return resultObj (false, { { "error", "ramp must be true or false" } });

        if (hasBars && ! (bars > 0.0))
            return resultObj (false, { { "error", "bars must be positive" } });

        if (hasBars && hasLength)
            return resultObj (false, { { "error", "give length or bars, not both" } });

        if (newLabel.isNotEmpty() && newLabel != name && findSection (*ctx.edit, newLabel) != nullptr)
            return resultObj (false, { { "error", "section exists: " + newLabel } });

        // Keep the offset of the clips that follow the tempo in beats
        const auto offsets = followTempoOffsets (*ctx.edit);

        // Tempo first: bars calculates at the new tempo of the section (with a ramp
        // over its course)
        setSectionTempo (*section, bpm, timeSig);
        setSectionRamp (*section, ramp);

        if (hasBars)
        {
            hasLength = true;
            newLength = secondsForBars (tempoOf (*ctx.edit, *section), bars);
        }

        if (newLabel.isNotEmpty() && newLabel != name)
            section->setName (newLabel);

        juce::Colour colour;

        if (colourParamStr.isNotEmpty())
        {
            colour = parseColour (colourParamStr);

            if (colour.isTransparent())
                return resultObj (false, { { "error", "invalid color" } });

            section->setColour (colour);
        }

        if (hasStart || hasLength)
        {
            auto pos = section->getPosition();
            double oldStart = pos.getStart().inSeconds();
            double oldEnd = pos.getEnd().inSeconds();

            // Predecessor in the order (sorted by start)
            te::MarkerClip* prev = nullptr;

            for (auto* sec : sortedSections (*ctx.edit))
            {
                if (sec == section)
                    break;

                prev = sec;
            }

            double ns = hasStart ? newStart : oldStart;

            if (hasStart)
            {
                // Drag the start = boundary between the sections, no
                // gap: the predecessor ends at the new start. The first
                // section starts fixed at 0.
                if (prev == nullptr)
                    return resultObj (false, { { "error", "the first section starts at 0" } });

                double prevStart = prev->getPosition().getStart().inSeconds();
                ns = juce::jlimit (prevStart + 0.01, oldEnd - 0.01, ns);
                prev->setEnd (te::TimePosition::fromSeconds (ns), false);
                // Only the start moves; the end stays, the length changes
                section->setStart (te::TimePosition::fromSeconds (ns), false, false);
            }

            if (hasLength)
            {
                // Drag the end: insert or remove time at the end, everything
                // behind moves along (no gaps in the arrangement)
                double base = hasStart ? ns : oldStart;
                double ne = base + newLength;

                if (! (newLength >= 0.01))
                    return resultObj (false, { { "error", "section must be at least 0.01 s" } });

                if (ne > oldEnd)
                    insertTime (*ctx.edit, oldEnd, ne - oldEnd);
                else if (ne < oldEnd)
                    removeTime (*ctx.edit, ne, oldEnd);

                section->setEnd (te::TimePosition::fromSeconds (ne), false);
            }
        }

        // Touched = wanted: an auto-section no longer disappears
        // by itself afterwards (retractAutoSection)
        section->state.removeProperty (autoSectionProp, nullptr);

        applySectionTempos (*ctx.edit);
        keepOffsetBeats (*ctx.edit, offsets);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("name", name);

        if (newLabel.isNotEmpty())
            params->setProperty ("label", newLabel);

        if (! bpm.isVoid())
            params->setProperty ("bpm", bpm);

        if (! timeSig.isVoid())
            params->setProperty ("timeSig", timeSig);

        if (! ramp.isVoid())
            params->setProperty ("ramp", ramp);

        if (hasBars)
            params->setProperty ("bars", bars);

        if (hasStart)
            params->setProperty ("start", newStart);

        if (hasLength && ! hasBars)
            params->setProperty ("length", newLength);

        if (colourParamStr.isNotEmpty())
            params->setProperty ("color", colourParamStr);

        recordNodeAction (ctx, "collect", "updateSection", juce::var (params));

        auto eff = tempoOf (*ctx.edit, *section);
        return resultObj (true, { { "name", newLabel.isNotEmpty() ? newLabel : name },
                                  { "start", section->getPosition().getStart().inSeconds() },
                                  { "end", section->getPosition().getEnd().inSeconds() },
                                  { "color", colourParam (section->getColour()) },
                                  { "bpm", eff.bpm }, { "timeSig", eff.timeSig() },
                                  { "bars", barsOf (*ctx.edit, *section, eff) },
                                  { "ramp", eff.ramp }, { "bpmEnd", eff.bpmEnd } });
    }

    // Move section: it moves between the neighbours (first, last
    // or after a named one), all sections then lie without gaps from
    // 0, their lengths stay. Its time range moves along (reorderTime):
    // clips over a boundary where the shift changes are
    // split, each part moves with its section, automation too.
    juce::var opMoveSection (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString();
        auto* moved = findSection (*ctx.edit, name);

        if (moved == nullptr)
            return resultObj (false, { { "error", "no such section: " + name } });

        auto rest = sortedSections (*ctx.edit);
        rest.erase (std::remove (rest.begin(), rest.end(), moved), rest.end());

        std::vector<te::MarkerClip*> newOrder = rest;
        auto position = cmd.getProperty ("position", cmd.hasProperty ("after") ? "after" : "last").toString();

        if (cmd.hasProperty ("after") && position != "after")
            return resultObj (false, { { "error", "after needs position 'after' (or leave position out) - got position '" + position + "'" } });

        if (position == "after")
        {
            auto after = cmd.getProperty ("after", {}).toString();
            auto* anchor = findSection (*ctx.edit, after);

            if (anchor == nullptr && after.isNotEmpty())
                return resultObj (false, { { "error", "no such section: " + after } });

            newOrder.clear();

            for (auto* sec : rest)
            {
                newOrder.push_back (sec);

                if (sec == anchor)
                    newOrder.push_back (moved);
            }

            // anchor is missing in rest (== moved or empty): the order
            // stays, moved keeps the position (before, the others
            // then lay from 0 and overlapped moved; reorderTime needs
            // gapless coverage)
            if (std::find (newOrder.begin(), newOrder.end(), moved) == newOrder.end())
                newOrder = sortedSections (*ctx.edit);
        }
        else if (position == "first")
        {
            newOrder.insert (newOrder.begin(), moved);
        }
        else if (position == "last")
        {
            // Was missing until 2026-10-29: the section stayed put, the others
            // moved up from 0 and lay over it (field test 3)
            newOrder.push_back (moved);
        }
        else
        {
            return resultObj (false, { { "error", "position must be first, last or after (with after: <section name>)" } });
        }

        // Compact from 0: lengths stay, start new. Measured on the
        // original state; what is behind (material beyond the last section)
        // stays put.
        std::vector<TimeShift> shifts;
        double cum = 0.0, lastEnd = 0.0;

        for (auto* sec : newOrder)
        {
            auto pos = sec->getPosition();
            shifts.push_back ({ pos.getStart().inSeconds(), pos.getEnd().inSeconds(), cum - pos.getStart().inSeconds() });
            cum += pos.getLength().inSeconds();
            lastEnd = juce::jmax (lastEnd, pos.getEnd().inSeconds());
        }

        shifts.push_back ({ lastEnd, HUGE_VAL, 0.0 });
        const auto offsets = followTempoOffsets (*ctx.edit);
        reorderTime (*ctx.edit, shifts);

        for (size_t i = 0; i < newOrder.size(); ++i)
            if (std::abs (shifts[i].delta) >= 0.001)
                newOrder[i]->setStart (te::TimePosition::fromSeconds (shifts[i].from + shifts[i].delta), false, true);

        // Tempo travels with the section; inherited tempo follows the new
        // order (the offset of following clips stays in beats)
        applySectionTempos (*ctx.edit);
        keepOffsetBeats (*ctx.edit, offsets);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("name", name);
        params->setProperty ("position", position);

        if (position == "after")
            params->setProperty ("after", cmd.getProperty ("after", {}).toString());

        recordNodeAction (ctx, "collect", "moveSection", juce::var (params));

        return resultObj (true, { { "name", name },
                                  { "start", moved->getPosition().getStart().inSeconds() },
                                  { "end", moved->getPosition().getEnd().inSeconds() } });
    }

    // Copy section with content (verse 2 from verse 1): the copy
    // lands right after the original (or after `after`), later
    // sections, clips and automation move to the right (a clip over the
    // insert point is split). The time range is copied
    // (duplicateTime): the parts of all clips in it on their tracks/lanes,
    // the automation, the markers (name with suffix), tempo/time signature of the section.
    juce::var opDuplicateSection (DawdContext& ctx, const juce::var& cmd)
    {
        auto srcName = cmd.getProperty ("name", {}).toString();
        auto* src = findSection (*ctx.edit, srcName);

        if (src == nullptr)
            return resultObj (false, { { "error", "no such section: " + srcName } });

        auto newName = cmd.getProperty ("newName", {}).toString().trim();

        if (newName.isEmpty())
            for (int n = 2; newName.isEmpty() || findSection (*ctx.edit, newName) != nullptr; ++n)
                newName = srcName + " " + juce::String (n);

        if (findSection (*ctx.edit, newName) != nullptr)
            return resultObj (false, { { "error", "section exists: " + newName } });

        auto* anchor = src;

        if (cmd.hasProperty ("after"))
        {
            auto after = cmd.getProperty ("after", {}).toString();
            anchor = findSection (*ctx.edit, after);

            if (anchor == nullptr)
                return resultObj (false, { { "error", "no such section: " + after } });
        }

        auto srcStart = src->getPosition().getStart().inSeconds();
        auto len = src->getPosition().getLength().inSeconds();
        auto insertAt = anchor->getPosition().getEnd().inSeconds();

        auto colour = src->getColour();
        auto bpm = src->state.getProperty ("dawdBpm"), timeSig = src->state.getProperty ("dawdTimeSig");
        auto ramp = src->state.getProperty ("dawdRamp");

        juce::StringArray markers;
        const auto offsets = followTempoOffsets (*ctx.edit);
        auto copied = duplicateTime (*ctx.edit, srcStart, srcStart + len, insertAt, &markers);
        auto* section = insertSection (*ctx.edit, newName, insertAt, insertAt + len, colour);

        if (section == nullptr)
            return resultObj (false, { { "error", "cannot insert section" } });

        if (! bpm.isVoid())
            section->state.setProperty ("dawdBpm", bpm, nullptr);

        if (! timeSig.isVoid())
            section->state.setProperty ("dawdTimeSig", timeSig, nullptr);

        if (! ramp.isVoid())
            section->state.setProperty ("dawdRamp", ramp, nullptr);

        applySectionTempos (*ctx.edit);
        keepOffsetBeats (*ctx.edit, offsets);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("name", srcName);
        params->setProperty ("newName", newName);
        recordNodeAction (ctx, "collect", "duplicateSection", juce::var (params));

        auto eff = tempoOf (*ctx.edit, *section);
        return resultObj (true, { { "name", newName }, { "start", insertAt }, { "end", insertAt + len },
                                  { "length", len }, { "bpm", eff.bpm }, { "timeSig", eff.timeSig() },
                                  { "bars", barsOf (*ctx.edit, *section, eff) }, { "clips", copied },
                                  { "markers", markers } });
    }

    // Delete section (decision 2026-10-15, restorable since undo): the
    // time range of the section is removed (removeTime); clips in it entirely,
    // clips over its boundaries are cut off there, automation in it
    // is removed; later sections, clips and automation move to the left
    // (no gap). The last section stays; a song without a section cannot
    // record anything.
    juce::var opDeleteSection (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString();
        auto* section = findSection (*ctx.edit, name);

        if (section == nullptr)
            return resultObj (false, { { "error", "no such section: " + name } });

        if (sortedSections (*ctx.edit).size() < 2)
            return resultObj (false, { { "error", "cannot delete the only section" } });

        auto start = section->getPosition().getStart().inSeconds();
        auto end = section->getPosition().getEnd().inSeconds();
        int cut = 0;

        const auto offsets = followTempoOffsets (*ctx.edit);
        section->removeFromParent();
        auto removed = removeTime (*ctx.edit, start, end, &cut);
        applySectionTempos (*ctx.edit);
        keepOffsetBeats (*ctx.edit, offsets);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("name", name);
        params->setProperty ("clips", removed);
        params->setProperty ("cut", cut);
        recordNodeAction (ctx, "process", "deleteSection", juce::var (params));

        return resultObj (true, { { "name", name }, { "clips", removed }, { "cut", cut }, { "length", end - start } });
    }

    // ---- Markers (2026-10-25): named points in time next to the sections ----

    namespace
    {
        // Time from time (seconds) or bar (+ beat, 1-based from the song start,
        // over the tempo track). Must lie within the song (0 .. end of the last
        // section). Error text or "".
        juce::String markerTime (te::Edit& edit, const juce::var& cmd, double& t)
        {
            if (cmd.hasProperty ("time") && cmd.hasProperty ("bar"))
                return "give time or bar, not both";

            if (cmd.hasProperty ("beat") && ! cmd.hasProperty ("bar"))
                return "beat needs bar";

            if (cmd.hasProperty ("bar"))
            {
                const auto bar = (int) cmd.getProperty ("bar", 0);
                const auto beat = (double) cmd.getProperty ("beat", 1.0);

                if (bar < 1 || beat < 1.0)
                    return "bar and beat count from 1";

                t = edit.tempoSequence.toTime (te::tempo::BarsAndBeats { bar - 1, te::BeatDuration::fromBeats (beat - 1.0) }).inSeconds();
            }
            else
            {
                t = (double) cmd.getProperty ("time", -1.0);
            }

            auto secs = sortedSections (edit);
            const double end = secs.empty() ? 0.0 : secs.back()->getPosition().getEnd().inSeconds();

            if (! (t >= 0.0) || t > end + 1.0e-6)
                return "time must lie in the song (0.." + juce::String (end, 3) + " s)";

            return {};
        }

        juce::var markerResult (te::Edit& edit, const juce::String& name)
        {
            for (auto& m : sortedMarkers (edit))
                if (m.name == name)
                {
                    auto r = describeMarker (edit, m);
                    r.getDynamicObject()->setProperty ("ok", true);
                    return r;
                }

            return resultObj (false, { { "error", "no such marker: " + name } });
        }
    }

    // Create marker: name (free, default "Marker N", unique), time
    // (seconds) or bar/beat. Changes no time; collect like the sections.
    juce::var opAddMarker (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString().trim();

        if (name.isEmpty())
            name = nextMarkerName (*ctx.edit);

        if (findMarker (*ctx.edit, name).isValid())
            return resultObj (false, { { "error", "marker exists: " + name } });

        if (! cmd.hasProperty ("time") && ! cmd.hasProperty ("bar"))
            return resultObj (false, { { "error", "time or bar needed" } });

        double t = 0.0;

        if (auto err = markerTime (*ctx.edit, cmd, t); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        addMarker (*ctx.edit, name, t);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("name", name);
        params->setProperty ("time", t);
        recordNodeAction (ctx, "collect", "addMarker", juce::var (params));

        return markerResult (*ctx.edit, name);
    }

    // Move marker (time or bar/beat) and/or rename (newName).
    // One action per marker (coalesce over name); dragging does not book every step.
    juce::var opUpdateMarker (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString();
        auto marker = findMarker (*ctx.edit, name);

        if (! marker.isValid())
            return resultObj (false, { { "error", "no such marker: " + name } });

        auto newName = cmd.getProperty ("newName", {}).toString().trim();
        const bool move = cmd.hasProperty ("time") || cmd.hasProperty ("bar");

        if (newName.isEmpty() && ! move)
            return resultObj (false, { { "error", "nothing to update (time, bar/beat or newName)" } });

        if (newName.isNotEmpty() && newName != name && findMarker (*ctx.edit, newName).isValid())
            return resultObj (false, { { "error", "marker exists: " + newName } });

        double t = (double) marker.getProperty ("time", 0.0);

        if (move)
            if (auto err = markerTime (*ctx.edit, cmd, t); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

        const auto finalName = newName.isNotEmpty() ? newName : name;
        setMarker (marker, finalName, t);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("name", name);

        if (finalName != name)
            params->setProperty ("newName", finalName);

        params->setProperty ("time", t);
        recordNodeAction (ctx, "collect", "updateMarker", juce::var (params), {}, true);

        return markerResult (*ctx.edit, finalName);
    }

    // Delete marker: process like deleteSection (counts in the collect node as
    // arranging, no child node)
    juce::var opDeleteMarker (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString();

        if (! findMarker (*ctx.edit, name).isValid())
            return resultObj (false, { { "error", "no such marker: " + name } });

        removeMarker (*ctx.edit, name);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("name", name);
        recordNodeAction (ctx, "process", "deleteMarker", juce::var (params));

        return resultObj (true, { { "name", name } });
    }
}
