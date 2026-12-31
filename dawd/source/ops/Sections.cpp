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

        // Reply of a section op that made sections longer so that a slower
        // tempo cuts off no notes (settleTempos): their names
        juce::var withLengthened (juce::var reply, const juce::StringArray& names)
        {
            if (! names.isEmpty())
                reply.getDynamicObject()->setProperty ("lengthened", names);

            return reply;
        }
    }

    // Create section: name/length/colour optional (defaults: "Section N",
    // defaultSectionLength, next palette colour). Position first/last/
    // after a named one or index (0-based place in the section list);
    // without existing sections the choice is dropped:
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

        if (findSubsection (*ctx.edit, name).isValid())
            return resultObj (false, { { "error", "a subsection has that name: " + name } });

        // after alone is enough (field test 3: {after: "Refrain"} without
        // position silently landed at the end)
        auto position = cmd.getProperty ("position", cmd.hasProperty ("after") ? "after" : "last").toString();

        if (cmd.hasProperty ("after") && position != "after")
            return resultObj (false, { { "error", "after needs position 'after' (or leave position out) - got position '" + position + "'" } });

        // index: place in the section list (0 = first, number of sections =
        // last); the new section starts where section <index> starts now
        // (field test 3: only first, last or after a name)
        bool hasIndex = cmd.hasProperty ("index");
        int index = 0;

        if (hasIndex)
        {
            if (cmd.hasProperty ("position") || cmd.hasProperty ("after"))
                return resultObj (false, { { "error", "index replaces position/after - give only one of them" } });

            auto v = cmd.getProperty ("index", {});
            auto d = (double) v;
            const int count = (int) sections.size();

            if (! (v.isInt() || v.isInt64() || v.isDouble()) || d != std::floor (d) || d < 0.0 || d > count)
                return resultObj (false, { { "error", "index must be a whole number from 0 to "
                                                      + juce::String (count) + " (number of sections) - got "
                                                      + v.toString() } });

            index = (int) d;
        }

        double start = 0.0;
        bool shift = false;

        if (! sections.empty())
        {
            if (hasIndex)
            {
                start = index < (int) sections.size() ? sections[(size_t) index]->getPosition().getStart().inSeconds()
                                                      : sections.back()->getPosition().getEnd().inSeconds();
            }
            else if (position == "after")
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
                return resultObj (false, { { "error", "position must be first, last or after (with after: <section name>)"
                                                      " - for a place in the list use index (0 = first)" } });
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
        const auto beats = sectionBeats (*ctx.edit);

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
        const auto lengthened = settleTempos (*ctx.edit, beats);   // later sections may inherit the new tempo
        keepOffsetBeats (*ctx.edit, offsets);
        saveCurrentEdit (ctx);
        recordNodeAction (ctx, "collect", "addSection");

        auto eff = tempoOf (*ctx.edit, *section);
        const auto pos = section->getPosition();
        return withLengthened (resultObj (true, { { "name", name }, { "start", pos.getStart().inSeconds() },
                                                  { "end", pos.getEnd().inSeconds() }, { "length", length },
                                                  { "color", colourParam (colour) },
                                                  { "bpm", eff.bpm }, { "timeSig", eff.timeSig() },
                                                  { "bars", barsOf (*ctx.edit, *section, eff) } }), lengthened);
    }

    // Adjust an existing section: rename, change colour, boundary and/or length.
    // Start = boundary between the sections (the predecessor ends
    // there, the length of the section changes; the first section starts
    // fixed at 0; clips stay where they are, unless the part that changes hands
    // gets slower and would lose notes: settleTempos); length = drag the end:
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

        if (newLabel.isNotEmpty() && newLabel != name && findSubsection (*ctx.edit, newLabel).isValid())
            return resultObj (false, { { "error", "a subsection has that name: " + newLabel } });

        if (hasStart && sortedSections (*ctx.edit).front() == section)
            return resultObj (false, { { "error", "the first section starts at 0" } });

        if (hasLength && ! (newLength >= 0.01))
            return resultObj (false, { { "error", "section must be at least 0.01 s" } });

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

        // Keep the offset of the clips that follow the tempo in beats
        const auto offsets = followTempoOffsets (*ctx.edit);

        // Tempo first: bars calculates at the new tempo of the section (with a ramp
        // over its course), and length/bars change the section after a slower tempo
        // has made it longer for its notes
        juce::StringArray lengthened;

        if (! bpm.isVoid() || ! timeSig.isVoid() || ! ramp.isVoid())
        {
            const auto beats = sectionBeats (*ctx.edit);
            setSectionTempo (*section, bpm, timeSig);
            setSectionRamp (*section, ramp);
            lengthened = settleTempos (*ctx.edit, beats);
        }

        if (hasBars)
        {
            hasLength = true;
            newLength = secondsForBars (tempoOf (*ctx.edit, *section), bars);
        }

        if (hasStart || hasLength)
        {
            // Predecessor in the order (sorted by start)
            te::MarkerClip* prev = nullptr;

            for (auto* sec : sortedSections (*ctx.edit))
            {
                if (sec == section)
                    break;

                prev = sec;
            }

            if (hasStart)
            {
                // Drag the start = boundary between the sections, no
                // gap: the predecessor ends at the new start. The first
                // section starts fixed at 0 (checked above).
                // Only the start moves; the end stays, the length changes -
                // if the part that changes hands gets slower and would lose
                // notes, the section that takes it gets longer
                const double lo = prev->getPosition().getStart().inSeconds() + 0.01;
                const double hi = section->getPosition().getEnd().inSeconds() - 0.01;
                auto beats = sectionBeats (*ctx.edit);
                moveSectionBorder (*prev, *section, juce::jlimit (lo, hi, newStart), beats);
                lengthened.mergeArray (settleTempos (*ctx.edit, beats));
            }

            if (hasLength)
            {
                // Drag the end: insert or remove time at the end, everything
                // behind moves along (no gaps in the arrangement)
                const double oldEnd = section->getPosition().getEnd().inSeconds();
                double ne = section->getPosition().getStart().inSeconds() + newLength;

                if (! (newLength >= 0.01))
                    return resultObj (false, { { "error", "section must be at least 0.01 s" } });

                if (ne > oldEnd)
                {
                    // A ramp rises more slowly over more time: the clips stay
                    // on their beats (split first, so that both halves count)
                    splitClipsAt (*ctx.edit, oldEnd);
                    const auto beats = sectionBeats (*ctx.edit);
                    insertTime (*ctx.edit, oldEnd, ne - oldEnd);
                    section->setEnd (te::TimePosition::fromSeconds (ne), false);
                    settleTempos (*ctx.edit, beats);
                }
                else if (ne < oldEnd)
                {
                    shortenSection (*ctx.edit, *section, ne);
                }

                lengthened.removeString (section->getName());   // the length was given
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
        return withLengthened (resultObj (true, { { "name", newLabel.isNotEmpty() ? newLabel : name },
                                                  { "start", section->getPosition().getStart().inSeconds() },
                                                  { "end", section->getPosition().getEnd().inSeconds() },
                                                  { "color", colourParam (section->getColour()) },
                                                  { "bpm", eff.bpm }, { "timeSig", eff.timeSig() },
                                                  { "bars", barsOf (*ctx.edit, *section, eff) },
                                                  { "ramp", eff.ramp }, { "bpmEnd", eff.bpmEnd } }), lengthened);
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
        const auto beats = sectionBeats (*ctx.edit);
        reorderTime (*ctx.edit, shifts);

        for (size_t i = 0; i < newOrder.size(); ++i)
            if (std::abs (shifts[i].delta) >= 0.001)
                newOrder[i]->setStart (te::TimePosition::fromSeconds (shifts[i].from + shifts[i].delta), false, true);

        // Tempo travels with the section; inherited tempo follows the new
        // order (the offset of following clips stays in beats) — a section that
        // gets slower through that keeps its notes
        const auto lengthened = settleTempos (*ctx.edit, beats);
        keepOffsetBeats (*ctx.edit, offsets);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("name", name);
        params->setProperty ("position", position);

        if (position == "after")
            params->setProperty ("after", cmd.getProperty ("after", {}).toString());

        recordNodeAction (ctx, "collect", "moveSection", juce::var (params));

        auto eff = tempoOf (*ctx.edit, *moved);
        return withLengthened (resultObj (true, { { "name", name },
                                                  { "start", moved->getPosition().getStart().inSeconds() },
                                                  { "end", moved->getPosition().getEnd().inSeconds() },
                                                  { "bpm", eff.bpm }, { "timeSig", eff.timeSig() },
                                                  { "bars", barsOf (*ctx.edit, *moved, eff) } }), lengthened);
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
            for (int n = 2; newName.isEmpty() || findSection (*ctx.edit, newName) != nullptr || findSubsection (*ctx.edit, newName).isValid(); ++n)
                newName = srcName + " " + juce::String (n);

        if (findSection (*ctx.edit, newName) != nullptr)
            return resultObj (false, { { "error", "section exists: " + newName } });

        if (findSubsection (*ctx.edit, newName).isValid())
            return resultObj (false, { { "error", "a subsection has that name: " + newName } });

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
        const auto srcTempo = tempoOf (*ctx.edit, *src);
        auto beats = sectionBeats (*ctx.edit);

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

        // The copy plays at the tempo of the original, also one that this only
        // inherits, and the section behind the copy at the one it had
        auto keepTempo = [&edit = *ctx.edit] (te::MarkerClip& s, const SectionTempo& had)
        {
            const auto now = tempoOf (edit, s);
            setSectionTempo (s, now.bpm != had.bpm ? juce::var (had.bpm) : juce::var(),
                             now.num != had.num || now.den != had.den ? juce::var (had.timeSig()) : juce::var());
        };

        keepTempo (*section, srcTempo);

        for (auto* next : sortedSections (*ctx.edit))
            if (next != section && next->getPosition().getStart() > section->getPosition().getStart())
            {
                for (auto& b : beats.sections)
                    if (b.id == next->itemID)
                        keepTempo (*next, b.slices.front().tempo);

                break;
            }

        // The notes of the copy were in the beats of the original (a ramp may
        // now lead to another tempo)
        for (size_t i = beats.sections.size(); i-- > 0;)
            if (beats.sections[i].id == src->itemID)
                beats.sections.push_back ({ section->itemID, beats.sections[i].slices });

        const auto lengthened = settleTempos (*ctx.edit, beats);
        keepOffsetBeats (*ctx.edit, offsets);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("name", srcName);
        params->setProperty ("newName", newName);
        recordNodeAction (ctx, "collect", "duplicateSection", juce::var (params));

        auto eff = tempoOf (*ctx.edit, *section);
        const auto pos = section->getPosition();
        return withLengthened (resultObj (true, { { "name", newName }, { "start", pos.getStart().inSeconds() },
                                                  { "end", pos.getEnd().inSeconds() },
                                                  { "length", pos.getLength().inSeconds() }, { "bpm", eff.bpm }, { "timeSig", eff.timeSig() },
                                                  { "bars", barsOf (*ctx.edit, *section, eff) }, { "clips", copied },
                                                  { "markers", markers } }), lengthened);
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
        const auto beats = sectionBeats (*ctx.edit);
        section->removeFromParent();
        auto removed = removeTime (*ctx.edit, start, end, &cut);
        const auto lengthened = settleTempos (*ctx.edit, beats);   // later sections may inherit another tempo now
        keepOffsetBeats (*ctx.edit, offsets);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("name", name);
        params->setProperty ("clips", removed);
        params->setProperty ("cut", cut);
        recordNodeAction (ctx, "process", "deleteSection", juce::var (params));

        return withLengthened (resultObj (true, { { "name", name }, { "clips", removed }, { "cut", cut }, { "length", end - start } }), lengthened);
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

    // ---- Song marks (2026-12-11): a time range of the own song with tracks
    // and a note, given to the agent as the subject of the next step. In the
    // edit next to the markers, so they follow the time helpers and come back
    // with undo; a note changes no sound: no node action (the auto-branch
    // makes no node for it), but an undo step each (producer agent concept 4.3).

    namespace
    {
        constexpr int maxSongMarkNote = 2000;

        // Range from start/end (seconds) or section (its range); must lie in
        // the song. Error text or "".
        juce::String songMarkRange (te::Edit& edit, const juce::var& cmd, double& start, double& end, bool needed)
        {
            const bool bySection = cmd.hasProperty ("section");
            const bool byTime = cmd.hasProperty ("start") || cmd.hasProperty ("end");

            if (bySection && byTime)
                return "give start/end or section, not both";

            if (bySection)
            {
                auto name = cmd.getProperty ("section", {}).toString();

                if (! namedRange (edit, name, start, end))   // a section or a subsection
                    return "no such section: " + name;

                return {};
            }

            if (! byTime)
                return needed ? "start and end (seconds) or section needed" : juce::String();

            if (cmd.hasProperty ("start"))
                start = (double) cmd.getProperty ("start", -1.0);

            if (cmd.hasProperty ("end"))
                end = (double) cmd.getProperty ("end", -1.0);

            if (needed && ! (cmd.hasProperty ("start") && cmd.hasProperty ("end")))
                return "start and end (seconds) or section needed";

            auto secs = sortedSections (edit);
            const double songEnd = secs.empty() ? 0.0 : secs.back()->getPosition().getEnd().inSeconds();

            if (! (start >= 0.0) || ! (end <= songEnd + 1.0e-6))
                return "the range must lie in the song (0.." + juce::String (songEnd, 3) + " s)";

            if (! (end - start >= 0.01))
                return "end must lie after start";

            return {};
        }

        // tracks: list of track names (or indexes); stored as the name of the
        // track (group), so a lane counts as its track. Error text or "".
        juce::String songMarkTracks (te::Edit& edit, const juce::var& v, juce::StringArray& out)
        {
            auto* a = v.getArray();

            if (a == nullptr)
                return "tracks must be a list of track names";

            auto tracks = userTracks (edit);
            out.clear();

            for (auto& t : *a)
            {
                const int i = trackIndexFor (edit, t.toString());

                if (i < 0 || i >= tracks.size())
                    return "no such track: " + t.toString();

                auto* g = laneGroupOf (*tracks[i]) != nullptr ? laneGroupOf (*tracks[i]) : tracks[i];
                out.addIfNotAlreadyThere (g->getName());
            }

            return {};
        }

        // note and kind into s. Error text or "".
        juce::String songMarkText (const juce::var& cmd, SongMark& s)
        {
            if (cmd.hasProperty ("note"))
            {
                s.note = cmd.getProperty ("note", {}).toString().trim();

                if (s.note.length() > maxSongMarkNote)
                    return "note too long: at most " + juce::String (maxSongMarkNote) + " characters";
            }

            if (cmd.hasProperty ("kind"))
            {
                s.kind = cmd.getProperty ("kind", {}).toString();

                if (s.kind != "note" && s.kind != "redo")
                    return "kind must be note or redo";
            }

            return {};
        }

        juce::var songMarkResult (te::Edit& edit, const juce::String& id)
        {
            for (auto& m : sortedSongMarks (edit))
                if (m.id == id)
                {
                    auto r = describeSongMark (edit, m);
                    r.getDynamicObject()->setProperty ("ok", true);
                    return r;
                }

            return resultObj (false, { { "error", "no such song mark: " + id } });
        }
    }

    // New song mark: start/end or section, tracks?, note?, kind? (note |
    // redo). The reply is the mark with its id ("sm<N>").
    juce::var opAddSongMark (DawdContext& ctx, const juce::var& cmd)
    {
        SongMark s;

        if (auto err = songMarkRange (*ctx.edit, cmd, s.start, s.end, true); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (cmd.hasProperty ("tracks"))
            if (auto err = songMarkTracks (*ctx.edit, cmd.getProperty ("tracks", {}), s.tracks); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

        if (auto err = songMarkText (cmd, s); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        s.created = juce::Time::getCurrentTime().toISO8601 (true);
        const auto id = addSongMark (*ctx.edit, s);
        saveCurrentEdit (ctx);
        return songMarkResult (*ctx.edit, id);
    }

    // Change a song mark: id + start?/end? or section?, tracks?, note?, kind?
    juce::var opUpdateSongMark (DawdContext& ctx, const juce::var& cmd)
    {
        const auto id = cmd.getProperty ("id", {}).toString();
        auto m = findSongMark (*ctx.edit, id);

        if (! m.isValid())
            return resultObj (false, { { "error", "no such song mark: " + id } });

        bool any = false;

        for (auto key : { "start", "end", "section", "tracks", "note", "kind" })
            any = any || cmd.hasProperty (key);

        if (! any)
            return resultObj (false, { { "error", "nothing to update (start, end, section, tracks, note or kind)" } });

        auto s = songMarkOf (m);

        if (auto err = songMarkRange (*ctx.edit, cmd, s.start, s.end, false); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (cmd.hasProperty ("tracks"))
            if (auto err = songMarkTracks (*ctx.edit, cmd.getProperty ("tracks", {}), s.tracks); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

        if (auto err = songMarkText (cmd, s); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        setSongMark (m, s);
        saveCurrentEdit (ctx);
        return songMarkResult (*ctx.edit, id);
    }

    juce::var opDeleteSongMark (DawdContext& ctx, const juce::var& cmd)
    {
        const auto id = cmd.getProperty ("id", {}).toString();

        if (! findSongMark (*ctx.edit, id).isValid())
            return resultObj (false, { { "error", "no such song mark: " + id } });

        removeSongMark (*ctx.edit, id);
        saveCurrentEdit (ctx);
        return resultObj (true, { { "id", id } });
    }

    // ---- Subsections (2026-12-20): named ranges inside a section, nested up
    // to 3 levels, so user and agent can name a finer part of the song. In the
    // edit next to the markers (time helpers take them along, undo via the
    // snapshots); node actions like the markers: add/update collect, delete
    // process.

    namespace
    {
        // Range from start/end (seconds) or in (a section or subsection) +
        // bar (from 1, default 1) + bars (whole bars, default: to its end).
        // Partial start/end keep the other value. Error text or "".
        juce::String subsectionRange (te::Edit& edit, const juce::var& cmd, double& start, double& end, bool needed)
        {
            const bool byParent = cmd.hasProperty ("in") || cmd.hasProperty ("bar") || cmd.hasProperty ("bars");
            const bool byTime = cmd.hasProperty ("start") || cmd.hasProperty ("end");

            if (byParent && byTime)
                return "give start/end or in/bar/bars, not both";

            if (byParent)
            {
                const auto in = cmd.getProperty ("in", {}).toString();

                if (in.isEmpty())
                    return "bar/bars need in (the section or subsection they count in)";

                double ps = 0.0, pe = 0.0;

                if (! namedRange (edit, in, ps, pe))
                    return "no such section: " + in;

                const auto barVar = cmd.getProperty ("bar", 1), barsVar = cmd.getProperty ("bars", 0);
                const double barD = (double) barVar, barsD = (double) barsVar;

                if (barD < 1.0 || barD != std::floor (barD) || barsD < 0.0 || barsD != std::floor (barsD)
                    || (cmd.hasProperty ("bars") && barsD < 1.0))
                    return "bar and bars count whole bars (bar from 1)";

                auto& ts = edit.tempoSequence;
                const auto pb = ts.toBarsAndBeats (te::TimePosition::fromSeconds (ps + 1.0e-4));
                auto at = [&] (int bars) { return ts.toTime (te::tempo::BarsAndBeats { pb.bars + bars, te::BeatDuration() }).inSeconds(); };
                start = barD > 1.0 ? at ((int) barD - 1) : ps;
                end = cmd.hasProperty ("bars") ? at ((int) barD - 1 + (int) barsD) : pe;

                if (start >= pe - 1.0e-3 || end > pe + 1.0e-3)
                    return "bar " + juce::String ((int) barD) + (cmd.hasProperty ("bars") ? " + " + juce::String ((int) barsD) + " bars" : juce::String())
                           + " does not fit in " + in;

                return {};
            }

            if (! byTime)
                return needed ? "start and end (seconds) or in/bar/bars needed" : juce::String();

            if (needed && ! (cmd.hasProperty ("start") && cmd.hasProperty ("end")))
                return "start and end (seconds) or in/bar/bars needed";

            if (cmd.hasProperty ("start"))
                start = (double) cmd.getProperty ("start", -1.0);

            if (cmd.hasProperty ("end"))
                end = (double) cmd.getProperty ("end", -1.0);

            return {};
        }

        // Inside one section, no partial overlap with another subsection
        // (self: its own name, skipped). Error text or "".
        juce::String subsectionFits (te::Edit& edit, const juce::String& self, double start, double end)
        {
            if (! (end - start >= 0.01))
                return "end must lie after start";

            te::MarkerClip* home = nullptr;

            for (auto* sec : sortedSections (edit))
                if (sec->getPosition().getStart().inSeconds() <= start + 1.0e-3 && sec->getPosition().getEnd().inSeconds() > start + 1.0e-3)
                    home = sec;

            if (home == nullptr || end > home->getPosition().getEnd().inSeconds() + 1.0e-3)
                return "a subsection must lie inside one section";

            for (auto& o : sortedSubsections (edit))
            {
                if (o.name == self || end <= o.start + 1.0e-3 || start >= o.end - 1.0e-3)
                    continue;

                const bool inside = start >= o.start - 1.0e-3 && end <= o.end + 1.0e-3;
                const bool around = o.start >= start - 1.0e-3 && o.end <= end + 1.0e-3;

                if (! inside && ! around)
                    return "subsections must not overlap: " + o.name + " (one must lie inside the other or beside it)";
            }

            return {};
        }

        juce::String subsectionNameError (te::Edit& edit, const juce::String& name)
        {
            if (findSection (edit, name) != nullptr)
                return "a section has that name: " + name;

            if (findSubsection (edit, name).isValid())
                return "subsection exists: " + name;

            return {};
        }

        bool tooDeep (te::Edit& edit)
        {
            for (auto& s : sortedSubsections (edit))
                if (s.level > maxSubsectionLevel)
                    return true;

            return false;
        }

        juce::String tooDeepError() { return "subsections nest at most " + juce::String (maxSubsectionLevel) + " levels deep"; }

        juce::var subsectionResult (te::Edit& edit, const juce::String& name)
        {
            for (auto& s : sortedSubsections (edit))
                if (s.name == name)
                {
                    auto r = describeSubsection (edit, s);
                    r.getDynamicObject()->setProperty ("ok", true);
                    return r;
                }

            return resultObj (false, { { "error", "no such subsection: " + name } });
        }

        juce::var subsectionParams (const juce::String& name, double start, double end)
        {
            auto params = new juce::DynamicObject();
            params->setProperty ("name", name);
            params->setProperty ("start", start);
            params->setProperty ("end", end);
            return juce::var (params);
        }
    }

    // New subsection: name? (default "Part N"), start/end or in + bar? +
    // bars?. The level follows from where it lies (in another subsection =
    // one deeper), at most 3.
    juce::var opAddSubsection (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        auto name = cmd.getProperty ("name", {}).toString().trim();

        if (name.isEmpty())
            for (int n = 1; name.isEmpty() || findSubsection (edit, name).isValid() || findSection (edit, name) != nullptr; ++n)
                name = "Part " + juce::String (n);

        if (auto err = subsectionNameError (edit, name); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        double start = 0.0, end = 0.0;

        if (auto err = subsectionRange (edit, cmd, start, end, true); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (auto err = subsectionFits (edit, {}, start, end); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        addSubsection (edit, name, start, end);

        if (tooDeep (edit))
        {
            removeSubsection (edit, name);
            return resultObj (false, { { "error", tooDeepError() } });
        }

        saveCurrentEdit (ctx);
        recordNodeAction (ctx, "collect", "addSubsection", subsectionParams (name, start, end));
        return subsectionResult (edit, name);
    }

    // Change a subsection: name + newName?, start?/end? or in/bar?/bars?.
    // One action per subsection (coalesce), like dragging a marker.
    juce::var opUpdateSubsection (DawdContext& ctx, const juce::var& cmd)
    {
        auto& edit = *ctx.edit;
        const auto name = cmd.getProperty ("name", {}).toString();
        auto m = findSubsection (edit, name);

        if (! m.isValid())
            return resultObj (false, { { "error", "no such subsection: " + name } });

        bool any = false;

        for (auto key : { "newName", "start", "end", "in", "bar", "bars" })
            any = any || cmd.hasProperty (key);

        if (! any)
            return resultObj (false, { { "error", "nothing to update (newName, start, end or in/bar/bars)" } });

        auto newName = cmd.getProperty ("newName", {}).toString().trim();

        if (cmd.hasProperty ("newName") && newName.isEmpty())
            return resultObj (false, { { "error", "newName must not be empty" } });

        if (newName.isEmpty())
            newName = name;

        if (newName != name)
            if (auto err = subsectionNameError (edit, newName); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

        const double oldStart = (double) m.getProperty ("start", 0.0), oldEnd = (double) m.getProperty ("end", 0.0);
        double start = oldStart, end = oldEnd;

        if (auto err = subsectionRange (edit, cmd, start, end, false); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (auto err = subsectionFits (edit, name, start, end); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        setSubsection (m, newName, start, end);

        if (tooDeep (edit))
        {
            setSubsection (m, name, oldStart, oldEnd);
            return resultObj (false, { { "error", tooDeepError() } });
        }

        saveCurrentEdit (ctx);
        auto params = subsectionParams (name, start, end);

        if (newName != name)
            params.getDynamicObject()->setProperty ("newName", newName);

        recordNodeAction (ctx, "collect", "updateSubsection", params, {}, true);
        return subsectionResult (edit, newName);
    }

    // Delete a subsection: the ones inside it stay and move up a level
    juce::var opDeleteSubsection (DawdContext& ctx, const juce::var& cmd)
    {
        const auto name = cmd.getProperty ("name", {}).toString();

        if (! findSubsection (*ctx.edit, name).isValid())
            return resultObj (false, { { "error", "no such subsection: " + name } });

        removeSubsection (*ctx.edit, name);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("name", name);
        recordNodeAction (ctx, "process", "deleteSubsection", juce::var (params));
        return resultObj (true, { { "name", name } });
    }
}
