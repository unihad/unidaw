#include "ClipAlias.h"
#include "EngineHelpers.h"
#include "Routing.h"

#include <cmath>
#include <set>

namespace dawd
{
    namespace
    {
        const juce::Identifier aliasProp ("dawdAlias");

        double bpsAt (te::Edit& edit, double seconds)
        {
            return edit.tempoSequence.getBeatsPerSecondAt (te::TimePosition::fromSeconds (seconds));
        }

        double fileBpm (te::AudioClipBase& ac)
        {
            return ac.getLoopInfo().getBpm (te::AudioFile (ac.edit.engine, ac.getOriginalFile()).getInfo());
        }

        // Second of the file -> position in the clip's material: seconds, or
        // beats when it follows the tempo
        double toMaterial (te::AudioClipBase& ac, double source)
        {
            return ac.getAutoTempo() ? sourceToWarp (ac, source) * fileBpm (ac) / 60.0 : source / ac.getSpeedRatio();
        }

        // What decides which second of the file plays when
        juce::String mappingOf (te::AudioClipBase& ac)
        {
            juce::StringArray s { juce::String (ac.getSpeedRatio(), 9), juce::String ((int) ac.getAutoTempo()), juce::String ((int) ac.getIsReversed()),
                                  juce::String ((int) ac.isLooping()) };

            if (ac.getAutoTempo())
                s.add (juce::String (fileBpm (ac), 9));

            if (ac.isLooping())
                for (auto v : { ac.getLoopStart().inSeconds(), ac.getLoopLength().inSeconds(), ac.getLoopStartBeats().inBeats(), ac.getLoopLengthBeats().inBeats() })
                    s.add (juce::String (v, 9));

            if (auto warp = ac.state.getChildWithName (warpTreeId); warp.isValid())
                s.add (warp.toXmlString());

            return s.joinIntoString ("|");
        }

        // Belongs to the single clip, not to the shared content
        bool isOwnProperty (const juce::Identifier& p)
        {
            static const juce::Array<juce::Identifier> own { te::IDs::id, te::IDs::name, te::IDs::start, te::IDs::length, te::IDs::offset,
                                                             te::IDs::mute, te::IDs::colour, te::IDs::autoCrossfade, te::IDs::groupID,
                                                             aliasProp, "dawdPattern", "dawdFxAnchor", "dawdCompFrom" };
            return own.contains (p);
        }

        // A new clip in place of "to", with its id and its own properties and
        // the content of "from" — the way a clip is loaded, so the engine
        // converts nothing (setting loop, tempo and reverse one by one would)
        te::Clip* replaceContent (te::Clip& from, te::Clip& to)
        {
            if (auto* ac = dynamic_cast<te::AudioClipBase*> (&to))
                if (auto* list = ac->getPluginList())
                    for (auto* p : *list)
                        p->flushPluginStateToValueTree();

            const auto old = to.state;
            const auto id = to.itemID;
            auto* track = to.getClipTrack();
            auto parent = old.getParent();
            const int index = parent.indexOf (old);
            auto now = from.state.createCopy();

            for (int i = now.getNumProperties(); --i >= 0;)
                if (auto p = now.getPropertyName (i); isOwnProperty (p) && ! old.hasProperty (p))
                    now.removeProperty (p, nullptr);

            for (int i = 0; i < old.getNumProperties(); ++i)
                if (auto p = old.getPropertyName (i); isOwnProperty (p))
                    now.setProperty (p, old.getProperty (p), nullptr);

            // The live chain stays with its clip
            for (int i = now.getNumChildren(); --i >= 0;)
                if (now.getChild (i).hasType (te::IDs::PLUGIN))
                    now.removeChild (i, nullptr);

            for (auto child : old)
                if (child.hasType (te::IDs::PLUGIN))
                    now.appendChild (child.createCopy(), nullptr);

            parent.removeChild (old, nullptr);
            parent.addChild (now, index, nullptr);

            if (track != nullptr)
                for (auto* c : track->getClips())
                    if (c->itemID == id)
                        return c;

            return nullptr;
        }

        // End of a clip that grows: at most up to the next clip of its lane
        double endWithRoom (te::Clip& clip, double start, double oldEnd, double end)
        {
            if (end > oldEnd + 1.0e-6)
                if (auto* track = clip.getClipTrack())
                    for (auto* c : track->getClips())
                        if (auto s = c->getPosition().getStart().inSeconds(); c != &clip && s > start + 1.0e-6 && s < end)
                            end = juce::jmax (oldEnd, s);

            return end;
        }
    }

    juce::Array<te::Clip*> linkedClips (te::Clip& clip)
    {
        juce::Array<te::Clip*> out;
        const auto id = clip.state.getProperty (aliasProp).toString();

        if (id.isNotEmpty())
            for (auto* t : userTracks (clip.edit))
                for (auto* c : t->getClips())
                    if (c != &clip && c->state.getType() == clip.state.getType() && c->state.getProperty (aliasProp).toString() == id)
                        out.add (c);

        return out;
    }

    juce::String aliasIdOf (te::Clip& clip)
    {
        return linkedClips (clip).isEmpty() ? juce::String() : clip.state.getProperty (aliasProp).toString();
    }

    void linkCopiesOf (te::Clip& clip)
    {
        if (aliasIdOf (clip).isEmpty())
            clip.state.setProperty (aliasProp, juce::Uuid().toString().substring (0, 8), nullptr);
    }

    void unlinkClip (te::Clip& clip)
    {
        clip.state.removeProperty (aliasProp, nullptr);
    }

    void dropLinkedTargets (juce::Array<te::MidiClip*>& targets)
    {
        std::set<juce::String> seen;

        for (int i = 0; i < targets.size();)
            if (auto id = aliasIdOf (*targets[i]); id.isNotEmpty() && ! seen.insert (id).second)
                targets.remove (i);
            else
                ++i;
    }

    AliasEdit::AliasEdit (te::Clip& c) : edited (c), before (windowOf (c))
    {
        for (auto* o : linkedClips (c))
            others.push_back (windowOf (*o));
    }

    AliasEdit::Window AliasEdit::windowOf (te::Clip& c)
    {
        const auto pos = c.getPosition();
        Window w;
        w.clip = &c;
        w.name = c.getName();
        w.start = pos.getStart().inSeconds();
        w.length = pos.getLength().inSeconds();
        w.offset = pos.getOffset().inSeconds();
        w.lengthBeats = secondsToBeats (c.edit, w.start, w.length);
        w.offsetBeats = w.offset * bpsAt (c.edit, w.start);

        if (auto* ac = dynamic_cast<te::AudioClipBase*> (&c))
        {
            w.mapping = mappingOf (*ac);
            w.looping = ac->isLooping();
            w.reversed = ac->getIsReversed();
            w.from = clipSourceTime (*ac, 0.0);
            w.to = clipSourceTime (*ac, w.length);
        }

        return w;
    }

    bool AliasEdit::sameWindow (const Window& w) const
    {
        auto* ac = dynamic_cast<te::AudioClipBase*> (&edited);
        const bool beats = ac == nullptr || w.mapping.fromFirstOccurrenceOf ("|", false, false).startsWithChar ('1');

        return w.mapping == before.mapping
            && (beats ? std::abs (w.lengthBeats - before.lengthBeats) < 1.0e-3 && std::abs (w.offsetBeats - before.offsetBeats) < 1.0e-3
                      : std::abs (w.length - before.length) < 1.0e-3 && std::abs (w.offset - before.offset) < 1.0e-3);
    }

    juce::String AliasEdit::differentWindow() const
    {
        // In seconds as well: a render of the clip has the tempo of its place
        for (auto& w : others)
            if (! sameWindow (w) || std::abs (w.length - before.length) > 1.0e-3)
                return w.name;

        return {};
    }

    juce::StringArray AliasEdit::apply()                 { return write (false, 0.0); }
    void AliasEdit::applyTrim (double midiShift)         { write (true, midiShift); }

    juce::StringArray AliasEdit::write (bool trim, double shift)
    {
        juce::StringArray names;

        if (others.empty())
            return names;

        auto& edit = edited.edit;
        const auto now = windowOf (edited);
        auto* source = dynamic_cast<te::AudioClipBase*> (&edited);

        // Trim: the file got silence in front, all seconds of it moved
        if (trim && source != nullptr)
            shift = clipSourceTime (*source, before.start - now.start) - before.from;

        for (auto& w : others)
        {
            const bool same = sameWindow (w);
            auto* clip = replaceContent (edited, *w.clip);

            if (clip == nullptr)
                continue;

            w.clip = clip;
            names.add (w.name);

            double offset = w.offset, length = w.length;
            const double bps = bpsAt (edit, w.start);
            const bool beats = source == nullptr || source->getAutoTempo();
            auto setWindow = [&] (double off, double len)   // beats or seconds
            {
                offset = beats ? off / bps : off;
                length = beats ? beatsToSeconds (edit, w.start, len) : len;
            };

            if (same && ! trim)
            {
                // Untouched values stay exactly as they were
                if (now.mapping != before.mapping || std::abs (now.length - before.length) > 1.0e-6 || std::abs (now.offset - before.offset) > 1.0e-6)
                    setWindow (beats ? now.offsetBeats : now.offset, beats ? now.lengthBeats : now.length);
            }
            else if (source == nullptr)
            {
                if (trim)
                    offset = (w.offsetBeats + shift) / bps;
            }
            else if (now.mapping != w.mapping || trim)
            {
                if (now.looping)
                {
                    // Same distance to the edited clip inside the pass, own length
                    const double pass = beats ? source->getLoopLengthBeats().inBeats() : source->getLoopLength().inSeconds();
                    auto off = (beats ? now.offsetBeats : now.offset) + toMaterial (*source, w.from) - toMaterial (*source, before.from);
                    off = pass > 0.0 ? std::fmod (off, pass) : 0.0;
                    offset = (off < 0.0 ? off + pass : off) / (beats ? bps : 1.0);
                }
                else if (w.looping)
                {
                    setWindow (beats ? now.offsetBeats : now.offset, beats ? now.lengthBeats : now.length);
                }
                else
                {
                    auto from = w.from + shift, to = w.to + shift;

                    if (w.reversed != now.reversed)
                    {
                        const double len = te::AudioFile (edit.engine, source->getOriginalFile()).getLength();
                        from = len - w.to;
                        to = len - w.from;
                    }

                    const double a = juce::jmax (0.0, toMaterial (*source, from));
                    setWindow (a, toMaterial (*source, to) - a);
                }
            }

            const double end = endWithRoom (*clip, w.start, w.start + w.length, w.start + juce::jmax (0.001, length));
            clip->setPosition ({ { te::TimePosition::fromSeconds (w.start), te::TimePosition::fromSeconds (end) },
                                 te::TimeDuration::fromSeconds (juce::jmax (0.0, offset)) });

            // The reversed copy of the file is there from the edited clip; the
            // new clip still has to pick it up
            if (auto* ac = dynamic_cast<te::AudioClipBase*> (clip); ac != nullptr && ac->getIsReversed() && ! ac->canUseProxy())
                ac->updateSourceFile();
        }

        if (now.reversed)
            waitForClipRenders (edit);

        return names;
    }

    void addLinked (juce::var& result, const juce::StringArray& names)
    {
        if (auto* o = result.getDynamicObject(); o != nullptr && ! names.isEmpty())
            o->setProperty ("linked", juce::var (names));
    }
}
