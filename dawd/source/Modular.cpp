#include "Modular.h"

namespace dawd
{
    const char* TrellisPlugin::xmlTypeName = "dawdTrellis";
    const char* ScreePlugin::xmlTypeName = "dawdScree";
    const char* TraceryPlugin::xmlTypeName = "dawdTracery";
    const char* FiligreePlugin::xmlTypeName = "dawdFiligree";
    const char* ClatterPlugin::xmlTypeName = "dawdClatter";
    const char* MarquetryPlugin::xmlTypeName = "dawdMarquetry";
    const char* SinewPlugin::xmlTypeName = "dawdSinew";
    const char* PergolaPlugin::xmlTypeName = "dawdPergola";

    namespace
    {
        const juce::Identifier cablesId ("CABLES"), cableId ("CABLE"), fromId ("from"), toId ("to"), levelId ("level");
        const juce::Identifier routesId ("ROUTES"), routeId ("ROUTE"), sampleId ("SAMPLE"), startId ("start"), lengthId ("length"), sourceId ("source"), targetId ("target"), depthId ("depth");

        // Switches and counts; set by text they arrive a little off (1.8 for 2)
        bool isWhole (const modular::ParamSpec& s) { return ! s.choices.empty() || s.decimals == 0; }

        juce::NormalisableRange<float> rangeOf (const modular::ParamSpec& s)
        {
            juce::NormalisableRange<float> r ((float) s.low, (float) s.high);

            if (isWhole (s))
                r.interval = 1.0f;

            r.skew = (float) s.skew();
            return r;
        }

        juce::String textOf (const modular::ParamSpec& s, float v)
        {
            if (! s.choices.empty())
                return s.choices[(size_t) juce::jlimit (0, (int) s.choices.size() - 1, (int) std::round (v))];

            const juce::String unit = s.unit.empty() ? juce::String() : " " + juce::String (s.unit);
            const double shown = s.isNote ? rung::midiHz (v) : (double) v;
            return (s.decimals == 0 ? juce::String ((int) std::round (shown)) : juce::String (shown, s.decimals)) + unit;
        }

        float valueOf (const modular::ParamSpec& s, const juce::String& t)
        {
            for (size_t i = 0; i < s.choices.size(); ++i)
                if (t.trim().equalsIgnoreCase (juce::String (s.choices[i])))
                    return (float) i;

            const float x = t.getFloatValue();
            return s.isNote ? 69.0f + 12.0f * std::log2 (juce::jmax (1.0f, x) / 440.0f) : x;
        }
    }

    ModularPlugin::ModularPlugin (te::PluginCreationInfo info, modular::Rack r) : te::Plugin (info), parts (std::move (r))
    {
        for (auto& p : parts.params)
        {
            auto k = std::make_unique<Knob>();
            const auto spec = p.spec;

            if (p.hidden)
            {
                knobs.push_back (std::move (k));
                continue;
            }

            k->value.referTo (state, juce::Identifier (p.id), getUndoManager(), (float) spec.start);
            k->param = addParam (p.id, p.name, rangeOf (spec), [spec] (float v) { return textOf (spec, v); },
                                 [spec] (const juce::String& t) { return valueOf (spec, t); });
            k->param->attachToCurrentValue (k->value);
            knobs.push_back (std::move (k));
        }

        rebuild();
    }

    ModularPlugin::~ModularPlugin()
    {
        for (auto& k : knobs)
            if (k->param != nullptr)
                k->param->detachFromCurrentValue();
    }

    int ModularPlugin::indexOf (const te::AutomatableParameter& p) const
    {
        for (size_t i = 0; i < knobs.size(); ++i)
            if (knobs[i]->param.get() == &p)
                return (int) i;

        return -1;
    }

    //==========================================================================
    std::vector<modular::Cable> ModularPlugin::cables() const
    {
        const auto tree = state.getChildWithName (cablesId);

        if (! tree.isValid())
            return parts.cables;

        std::vector<modular::Cable> out;

        for (auto c : tree)
            out.push_back ({ c[fromId].toString().toStdString(), c[toId].toString().toStdString(), (double) c[levelId] });

        return out;
    }

    std::vector<modular::Route> ModularPlugin::routes() const
    {
        std::vector<modular::Route> out;

        for (auto c : state.getChildWithName (routesId))
            out.push_back ({ c[sourceId].toString().toStdString(), c[targetId].toString().toStdString(), (double) c[depthId] });

        return out;
    }

    void ModularPlugin::setCables (const std::vector<modular::Cable>& all)
    {
        juce::ValueTree tree (cablesId);

        for (auto& c : all)
            tree.appendChild ({ cableId, { { fromId, juce::String (c.from) }, { toId, juce::String (c.to) }, { levelId, c.level } } }, nullptr);

        state.removeChild (state.getChildWithName (cablesId), getUndoManager());
        state.appendChild (tree, getUndoManager());
        rebuild();
    }

    void ModularPlugin::setRoutes (const std::vector<modular::Route>& all)
    {
        juce::ValueTree tree (routesId);

        for (auto& r : all)
            tree.appendChild ({ routeId, { { sourceId, juce::String (r.source) }, { targetId, juce::String (r.target) }, { depthId, r.depth } } }, nullptr);

        state.removeChild (state.getChildWithName (routesId), getUndoManager());

        if (! all.empty())
            state.appendChild (tree, getUndoManager());

        rebuild();
    }

    juce::var ModularPlugin::patchVar() const
    {
        const auto names = [] (const std::vector<std::string>& v)
        {
            juce::Array<juce::var> out;

            for (auto& n : v)
                out.add (juce::String (n));

            return out;
        };

        juce::Array<juce::var> list;

        for (auto& c : cables())
        {
            auto o = new juce::DynamicObject();
            o->setProperty ("from", juce::String (c.from));
            o->setProperty ("to", juce::String (c.to));
            o->setProperty ("level", std::round (c.level * 10000.0) / 100.0);
            list.add (juce::var (o));
        }

        auto o = new juce::DynamicObject();
        o->setProperty ("outputs", names (parts.outputs()));
        o->setProperty ("inputs", names (parts.inputs()));
        o->setProperty ("cables", list);

        if (parts.folds)
        {
            const modular::Patch patch (parts, cables(), {});
            juce::Array<juce::var> idle;

            for (size_t s = 0; s < parts.slots.size(); ++s)
                if (parts.slots[s].kind.output && std::none_of (patch.order.begin(), patch.order.end(), [&] (auto& step) { return step.slot == (int) s; }))
                    idle.add (juce::String (parts.slots[s].name));

            o->setProperty ("idle", idle);
        }

        return juce::var (o);
    }

    juce::StringArray ModularPlugin::swapModule (const std::string& oldName, const std::string& newName)
    {
        const auto slotOf = [this] (const std::string& name)
        {
            return (size_t) std::distance (parts.slots.begin(), std::find_if (parts.slots.begin(), parts.slots.end(), [&] (auto& s) { return s.name == name; }));
        };
        const size_t from = slotOf (oldName), to = slotOf (newName);
        const auto& was = parts.slots[from];
        const auto& now = parts.slots[to];
        juce::StringArray left;

        std::vector<modular::Cable> plugged;

        for (auto c : cables())
        {
            const auto old = c;

            if (c.from == was.name)
                c.from = now.name;

            bool fits = true;

            for (auto& input : was.kind.inputs)
                if (old.to == modular::Rack::inputName (was, input))
                {
                    c.to = modular::Rack::inputName (now, input);
                    fits = std::find (now.kind.inputs.begin(), now.kind.inputs.end(), input) != now.kind.inputs.end();
                }

            if (! fits)
                left.add ("cable " + juce::String (old.from) + " > " + juce::String (old.to));
            else if (std::none_of (plugged.begin(), plugged.end(), [&] (auto& p) { return p.from == c.from && p.to == c.to; }))
                plugged.push_back (c);
        }

        // Knobs of the same name and range
        const auto twin = [&] (const std::string& id) -> int
        {
            for (size_t p = 0; p < was.kind.params.size(); ++p)
                if (was.id + was.kind.params[p].id == id)
                    for (size_t q = 0; q < now.kind.params.size(); ++q)
                        if (const auto &a = was.kind.params[p], &b = now.kind.params[q]; a.id == b.id && a.low == b.low && a.high == b.high && a.choices == b.choices)
                            return parts.offsets[to] + (int) q;

            return -1;
        };

        for (size_t p = 0; p < was.kind.params.size(); ++p)
            if (const int q = twin (was.id + was.kind.params[p].id); q >= 0)
                parameterAt (q)->setParameter (parameterAt (parts.offsets[from] + (int) p)->getCurrentBaseValue(), juce::sendNotification);

        std::vector<modular::Route> moved;

        for (auto r : routes())
        {
            if (const int q = twin (r.target); q >= 0)
                r.target = parts.params[(size_t) q].id;
            else if (std::any_of (was.kind.params.begin(), was.kind.params.end(), [&] (auto& p) { return was.id + p.id == r.target; }))
                left.add ("route " + juce::String (r.source) + " > " + juce::String (was.before + r.target.substr (was.id.size())));

            if (std::none_of (moved.begin(), moved.end(), [&] (auto& m) { return m.source == r.source && m.target == r.target; }))
                moved.push_back (r);
        }

        setCables (plugged);
        setRoutes (moved);
        return left;
    }

    void ModularPlugin::rebuild()
    {
        auto made = std::make_unique<modular::Patch> (parts, cables(), routes());
        const juce::SpinLock::ScopedLockType sl (patchLock);
        std::swap (next, made);
        fresh = true;
    }

    void ModularPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        // The parameters do not read the new value by themselves (see Limiter.cpp)
        for (auto& k : knobs)
        {
            if (k->param == nullptr)
                continue;

            te::copyPropertiesToCachedValues (v, k->value);
            k->param->updateFromAttachedValue();
        }

        for (auto& id : { cablesId, routesId })
        {
            state.removeChild (state.getChildWithName (id), getUndoManager());

            if (const auto child = v.getChildWithName (id); child.isValid())
                state.appendChild (child.createCopy(), getUndoManager());
        }

        rebuild();
    }

    //==========================================================================
    double ModularPlugin::getTailLength() const
    {
        // A time until 40 dB below: the longest of the drums, or the release
        // of the last module
        const auto& p = parts.params;

        if (! parts.pads.empty())
        {
            double longest = 0.0;

            for (size_t i = 0; i < p.size(); ++i)
                if (p[i].spec.id == "Decay" || p[i].spec.id == "NoiseDecay")
                    longest = juce::jmax (longest, knobValue (i));

            return 2.5 * longest / 1000.0;
        }

        for (size_t i = (size_t) parts.offsets.back(); i < p.size(); ++i)
            if (p[i].spec.id == "Release")
                return 2.5 * knobValue (i) / 1000.0;

        return 0.0;
    }

    bool ModularPlugin::isMpe() const { return knobValue (modular::Global::mpe) > 0.5; }

    double ModularPlugin::knobValue (size_t i) const
    {
        return knobs[i]->param != nullptr ? (double) knobs[i]->param->getCurrentValue() : parts.params[i].spec.start;
    }

    void ModularPlugin::readKnobs()
    {
        auto& base = synth.knobs();

        for (size_t i = 0; i < knobs.size(); ++i)
        {
            const double v = knobValue (i);
            base[i] = isWhole (parts.params[i].spec) ? std::round (v) : v;
        }

        const juce::SpinLock::ScopedTryLockType sl (patchLock);

        if (sl.isLocked() && fresh)
        {
            std::swap (playing, next);
            fresh = false;
            synth.setPatch (playing.get());
        }

        if (sl.isLocked() && freshStretches)
        {
            std::swap (stretches, nextStretches);
            freshStretches = false;
        }
    }

    void ModularPlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        sampleRate = info.sampleRate;
        songPosition = std::make_unique<te::tempo::Sequence::Position> (te::createPosition (edit.tempoSequence));
        sectionsMoved();
        synth.knobs().assign (knobs.size(), 0.0);
        synth.prepare (parts, info.sampleRate);

        {
            const juce::SpinLock::ScopedLockType sl (patchLock);

            if (fresh || playing == nullptr)
            {
                std::swap (playing, next);
                fresh = false;
            }

            synth.setPatch (playing.get());
        }

        readKnobs();
    }

    void ModularPlugin::reset() { synth.silence(); }

    void ModularPlugin::handle (const juce::MidiMessage& m)
    {
        const int channel = juce::jlimit (0, 15, m.getChannel() - 1);

        if (m.isNoteOn())
            synth.noteOn (m.getNoteNumber(), channel, m.getFloatVelocity());
        else if (m.isNoteOff())
            synth.noteOff (m.getNoteNumber(), channel);
        else if (m.isPitchWheel())
            synth.setBend (channel, (m.getPitchWheelValue() - 8192) / 8192.0);
        else if (m.isChannelPressure())
            synth.setPressure (channel, m.getChannelPressureValue() / 127.0);
        else if (m.isAllNotesOff())
            synth.releaseAll();
        else if (m.isAllSoundOff())
            synth.silence();
        else if (m.isController())
        {
            if (m.getControllerNumber() == 64)
                synth.setPedal (m.getControllerValue() >= 64);

            synth.setController (channel, m.getControllerNumber(), m.getControllerValue() / 127.0);
        }
    }

    void ModularPlugin::sectionsMoved()
    {
        auto made = songStretches (edit);
        const juce::SpinLock::ScopedLockType sl (patchLock);
        std::swap (nextStretches, made);
        freshStretches = true;
    }

    double ModularPlugin::placeInSong (te::TimePosition t) const
    {
        double offset = 0.0;

        for (auto& s : stretches)
            if (s.start <= t.inSeconds() + 1.0e-6)
                offset = s.offset;

        songPosition->set (t);
        return songPosition->getPPQTime() + offset;
    }

    double ModularPlugin::nextStretch (te::TimeRange r) const
    {
        for (auto& s : stretches)
            if (s.start > r.getStart().inSeconds() + 1.0e-6 && s.start < r.getEnd().inSeconds())
                return s.start;

        return -1.0;
    }

    void ModularPlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0)
            return;

        readKnobs();

        // The place in the song at the start of the block and its speed, for the
        // LFOs with a note value; from `border` on another section counts.
        // Stopped, it runs on at the tempo of the playhead, so keys played live
        // still move
        const auto from = fc.editTime.getStart(), to = fc.editTime.getEnd();
        const bool stopped = fc.editTime.isEmpty();
        const double perSample = stopped ? 0.0 : (to - from).inSeconds() / fc.bufferNumSamples;
        const double change = songPosition == nullptr || stopped ? -1.0 : nextStretch (fc.editTime);
        int border = change < 0.0 ? -1 : juce::jlimit (0, fc.bufferNumSamples, juce::roundToInt ((change - from.inSeconds()) / perSample));

        // up to just before b: there the count of a itself still holds
        const auto follow = [&] (te::TimePosition a, te::TimePosition b, int samples)
        {
            const double place = placeInSong (a);
            synth.setSong (place, samples > 0 ? (placeInSong (b - te::TimeDuration::fromSeconds (2.0e-6)) - place) / samples : 0.0);
        };

        if (songPosition != nullptr)
        {
            if (stopped)
                synth.setSongSpeed ((placeInSong (from + te::TimeDuration::fromSeconds (0.01)) - placeInSong (from)) / (0.01 * sampleRate));
            else if (border < 0)
                follow (from, to, fc.bufferNumSamples);
            else
                follow (from, te::TimePosition::fromSeconds (change), border);
        }

        if (fc.bufferForMidiMessages != nullptr && fc.bufferForMidiMessages->isAllNotesOff)
            synth.releaseAll();

        auto& buffer = *fc.destBuffer;
        const bool stereo = buffer.getNumChannels() > 1;

        // One channel only: the right side goes to a spare buffer and is mixed in
        std::array<float, 64> spare {};
        int at = 0;

        const auto renderUpTo = [&] (int end) {
            while (at < end)
            {
                const int n = stereo ? end - at : juce::jmin (end - at, (int) spare.size());
                auto* left = buffer.getWritePointer (0, fc.bufferStartSample + at);
                auto* right = stereo ? buffer.getWritePointer (1, fc.bufferStartSample + at) : spare.data();
                synth.render (left, right, n);

                if (! stereo)
                    for (int i = 0; i < n; ++i)
                        left[i] = 0.5f * (left[i] + right[i]);

                at += n;
            }
        };

        const auto renderTo = [&] (int end) {
            if (border >= 0 && border <= end)
            {
                renderUpTo (border);
                follow (te::TimePosition::fromSeconds (change), to, fc.bufferNumSamples - border);
                border = -1;
            }

            renderUpTo (end);
        };

        if (fc.bufferForMidiMessages != nullptr)
            for (auto& m : *fc.bufferForMidiMessages)
            {
                renderTo (juce::jlimit (at, fc.bufferNumSamples - 1, juce::roundToInt (m.getTimeStamp() * sampleRate) - fc.bufferStartSample));
                handle (m);
            }

        renderTo (fc.bufferNumSamples);

        for (int c = 2; c < buffer.getNumChannels(); ++c)
            buffer.clear (c, fc.bufferStartSample, fc.bufferNumSamples);
    }

    //==========================================================================
    namespace
    {
        // Message thread. Instances with the same sample share it (also the
        // edit before and after undo)
        std::shared_ptr<const scree::Material> readMaterial (te::Engine& engine, const juce::File& file, double start, double length)
        {
            static std::map<juce::String, std::weak_ptr<const scree::Material>> known;
            const auto key = file.getFullPathName() + "|" + juce::String (file.getLastModificationTime().toMilliseconds()) + "|" + juce::String (start, 4) + "|" + juce::String (length, 4);

            if (auto m = known[key].lock())
                return m;

            std::erase_if (known, [] (auto& k) { return k.second.expired(); });
            std::unique_ptr<juce::AudioFormatReader> reader (engine.getAudioFileFormatManager().readFormatManager.createReaderFor (file));

            if (reader == nullptr || reader->sampleRate <= 0.0)
                return {};

            const auto from = (juce::int64) (start * reader->sampleRate);
            const auto most = (juce::int64) ((length > 0.0 ? juce::jmin (length, ScreePlugin::longestSample) : ScreePlugin::longestSample) * reader->sampleRate);
            const auto size = (int) juce::jmin (most, reader->lengthInSamples - from);

            if (size < 64)
                return {};

            juce::AudioBuffer<float> audio ((int) juce::jmin (2u, reader->numChannels), size);

            if (! reader->read (&audio, 0, size, from, true, true))
                return {};

            std::vector<float> mono ((size_t) size, 0.0f);

            for (int c = 0; c < audio.getNumChannels(); ++c)
                for (int i = 0; i < size; ++i)
                    mono[(size_t) i] += audio.getSample (c, i) / (float) audio.getNumChannels();

            auto m = std::make_shared<const scree::Material> (std::move (mono), reader->sampleRate);
            known[key] = m;
            return m;
        }
    }

    te::AutomatableParameter& ScreePlugin::sourceKnob() const { return *parameterAt (rack().offsets[0] + scree::GrainsModule::source); }
    bool ScreePlugin::playsSample() const { return juce::roundToInt (sourceKnob().getCurrentValue()) == (int) shelf->own.size(); }

    juce::File ScreePlugin::sampleFile() const
    {
        const auto path = state.getChildWithName (sampleId)[sourceId].toString();
        return path.isEmpty() ? juce::File() : te::SourceFileReference::findFileFromString (edit, path);
    }

    juce::String ScreePlugin::setSample (const juce::File& file, double start, double length)
    {
        auto& knob = sourceKnob();

        if (file == juce::File())
        {
            state.removeChild (state.getChildWithName (sampleId), getUndoManager());

            if (playsSample())
                knob.setParameter (0.0f, juce::sendNotification);
        }
        else
        {
            if (readMaterial (engine, file, start, length) == nullptr)
                return "cannot read audio from " + file.getFileName();

            state.removeChild (state.getChildWithName (sampleId), getUndoManager());
            state.appendChild ({ sampleId, { { sourceId, file.getFullPathName() }, { startId, start }, { lengthId, length } } }, getUndoManager());
            knob.setParameter ((float) shelf->own.size(), juce::sendNotification);
        }

        loadSample();
        return {};
    }

    void ScreePlugin::loadSample()
    {
        const auto tree = state.getChildWithName (sampleId);
        const auto file = sampleFile();
        auto made = file.existsAsFile() ? readMaterial (engine, file, tree[startId], tree[lengthId]) : nullptr;
        const juce::SpinLock::ScopedLockType sl (sampleLock);
        std::swap (next, made);
        freshSample = true;
    }

    juce::var ScreePlugin::sampleVar() const
    {
        const auto file = sampleFile();

        if (file == juce::File())
            return {};

        const auto tree = state.getChildWithName (sampleId);
        const auto material = file.existsAsFile() ? readMaterial (engine, file, tree[startId], tree[lengthId]) : nullptr;
        auto o = new juce::DynamicObject();
        o->setProperty ("file", file.getFullPathName());
        o->setProperty ("name", file.getFileNameWithoutExtension());
        o->setProperty ("start", (double) tree[startId]);

        if (material != nullptr)
            o->setProperty ("seconds", std::round (material->seconds() * 1000.0) / 1000.0);
        else
            o->setProperty ("missing", true);   // Source = Sample stays silent

        return juce::var (o);
    }

    void ScreePlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
    {
        ModularPlugin::restorePluginStateFromValueTree (v);
        state.removeChild (state.getChildWithName (sampleId), getUndoManager());

        if (const auto child = v.getChildWithName (sampleId); child.isValid())
            state.appendChild (child.createCopy(), getUndoManager());

        loadSample();
    }

    // Under the lock
    void ScreePlugin::takeSample()
    {
        if (! freshSample)
            return;

        std::swap (playing, next);
        freshSample = false;
        shelf->sample = playing.get();
        knobsAgain();   // no voice reads the old one any more
    }

    void ScreePlugin::initialise (const te::PluginInitialisationInfo& info)
    {
        {
            const juce::SpinLock::ScopedLockType sl (sampleLock);
            takeSample();
        }

        ModularPlugin::initialise (info);
    }

    void ScreePlugin::applyToBuffer (const te::PluginRenderContext& fc)
    {
        {
            const juce::SpinLock::ScopedTryLockType sl (sampleLock);

            if (sl.isLocked())
                takeSample();
        }

        ModularPlugin::applyToBuffer (fc);
    }

    void registerModularPlugins (te::Engine& engine)
    {
        engine.getPluginManager().createBuiltInType<TrellisPlugin>();
        engine.getPluginManager().createBuiltInType<ScreePlugin>();
        engine.getPluginManager().createBuiltInType<TraceryPlugin>();
        engine.getPluginManager().createBuiltInType<FiligreePlugin>();
        engine.getPluginManager().createBuiltInType<ClatterPlugin>();
        engine.getPluginManager().createBuiltInType<MarquetryPlugin>();
        engine.getPluginManager().createBuiltInType<SinewPlugin>();
        engine.getPluginManager().createBuiltInType<PergolaPlugin>();
    }
}
