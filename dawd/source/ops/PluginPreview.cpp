#include "../ExternalMidi.h"
#include "Ops.h"
#include "../OpRegistry.h"
#include "../EngineHelpers.h"

#include <cmath>

// Preview of a plugin before it goes into the song (previewPlugin, family
// processing; global search and plugin lists of the Flow UI: ▶ or
// Shift+Enter on a plugin hit). The plugin is rendered in a throwaway edit —
// the project stays untouched, no node action, no undo step:
// - instrument: a short phrase (two chords, a rising line; 120 BPM, 4 s);
//   if that stays silent (a drum sampler without sounds on those keys) a
//   drum pattern in GM layout,
// - MIDI effect: the phrase through it into a 4OSC,
// - audio effect: the selected track ({track, start?, seconds?}, rendered
//   like a stem without the master chain) or, without a track or where the
//   track is silent, a built-in example (4OSC chords and the Drum Kit).
// preset (as loadPreset takes it) loads into that copy first: listening to a
// hit of findPresets before it goes into the song.
// The reply names the file (and for effects the dry input), the browser
// plays it through GET /audio. Each preview removes the files of the one
// before, so at most one pair stays in the temp folder.
namespace dawd
{
    namespace
    {
        juce::var obj (std::initializer_list<std::pair<juce::Identifier, juce::var>> props)
        {
            auto o = new juce::DynamicObject();

            for (auto& p : props)
                o->setProperty (p.first, p.second);

            return juce::var (o);
        }

        juce::var db1 (double v) { return std::round (v * 10.0) / 10.0 + 0.0; }

        constexpr double phraseBeats = 8.0;    // 4 s at the 120 BPM of a new edit
        constexpr double phraseSeconds = 4.0;

        struct Note { int pitch; double beat, length; int velocity; };

        // Two chords and a rising line (C major, middle register)
        const Note phrase[] = {
            { 48, 0.0, 1.9, 96 }, { 55, 0.0, 1.9, 90 }, { 60, 0.0, 1.9, 90 }, { 64, 0.0, 1.9, 90 },
            { 53, 2.0, 1.9, 96 }, { 57, 2.0, 1.9, 90 }, { 60, 2.0, 1.9, 90 }, { 65, 2.0, 1.9, 90 },
            { 60, 4.0, 0.45, 100 }, { 64, 4.5, 0.45, 90 }, { 67, 5.0, 0.45, 100 }, { 72, 5.5, 0.45, 90 },
            { 67, 6.0, 0.45, 96 }, { 72, 6.5, 1.4, 104 },
        };

        // Kick, snare, closed hat in GM layout (the Drum Kit), two bars
        std::vector<Note> drumPattern()
        {
            std::vector<Note> d;

            for (int bar = 0; bar < 2; ++bar)
            {
                const double b = bar * 4.0;
                d.push_back ({ 36, b, 0.25, 110 });
                d.push_back ({ 36, b + 2.5, 0.25, 100 });
                d.push_back ({ 38, b + 1.0, 0.25, 104 });
                d.push_back ({ 38, b + 3.0, 0.25, 104 });

                for (int i = 0; i < 8; ++i)
                    d.push_back ({ 42, b + i * 0.5, 0.2, i % 2 == 0 ? 90 : 70 });
            }

            return d;
        }

        juce::String addNotes (te::AudioTrack& track, const Note* begin, const Note* end)
        {
            auto* clip = dynamic_cast<te::MidiClip*> (track.insertNewClip (te::TrackItem::Type::midi, "preview",
                                                         { te::TimePosition(), te::TimePosition::fromSeconds (phraseSeconds) }, nullptr));

            if (clip == nullptr)
                return "cannot create the preview edit";

            for (auto* n = begin; n != end; ++n)
                clip->getSequence().addNote (n->pitch, te::BeatPosition::fromBeats (n->beat), te::BeatDuration::fromBeats (n->length),
                                             n->velocity, 0, nullptr);

            return {};
        }

        juce::String addNotes (te::AudioTrack& track, const std::vector<Note>& notes)
        {
            return addNotes (track, notes.data(), notes.data() + notes.size());
        }

        // A copy of a plugin state onto the track of a throwaway edit (behind the
        // plugins already there)
        te::Plugin* insertCopy (te::Edit& edit, te::AudioTrack& track, const juce::ValueTree& source, int index)
        {
            auto state = source.createCopy();
            edit.createNewItemID().writeID (state, nullptr);
            auto p = track.pluginList.insertPlugin (state, index);

            if (auto* ep = dynamic_cast<te::ExternalPlugin*> (p.get()))
            {
                ep->initialiseFully();

                if (ep->getAudioPluginInstance() == nullptr)
                    return nullptr;
            }

            return p.get();
        }

        juce::String renderEdit (DawdContext& ctx, te::Edit& edit, double length, const juce::File& dest)
        {
            te::Renderer::Parameters r (edit);
            r.edit = &edit;
            r.destFile = dest;
            r.audioFormat = ctx.engine->getAudioFileFormatManager().getWavFormat();
            r.bitDepth = 32;
            r.sampleRateForAudio = 44100.0;
            r.blockSizeForAudio = 512;
            r.canRenderInMono = false;
            r.checkNodesForAudio = false;
            r.ditheringEnabled = false;
            r.tracksToDo.setRange (0, (int) te::getAllTracks (edit).size(), true);
            r.time = { te::TimePosition(), te::TimePosition::fromSeconds (length) };
            return renderWithParams (ctx, r);
        }

        std::unique_ptr<te::Edit> newEdit (DawdContext& ctx, int tracks)
        {
            auto edit = te::Edit::createSingleTrackEdit (*ctx.engine);

            if (edit != nullptr)
                edit->ensureNumberOfAudioTracks (tracks);

            return edit;
        }

        // Peak in dBFS of a file (-inf as -200)
        double peakDbOf (DawdContext& ctx, const juce::File& f)
        {
            std::unique_ptr<juce::AudioFormatReader> reader (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (f));

            if (reader == nullptr || reader->lengthInSamples <= 0)
                return -200.0;

            juce::AudioBuffer<float> buf ((int) reader->numChannels, (int) reader->lengthInSamples);
            reader->read (&buf, 0, buf.getNumSamples(), 0, true, true);
            const float peak = buf.getMagnitude (0, buf.getNumSamples());
            return peak > 0.0f ? juce::Decibels::gainToDecibels ((double) peak, -200.0) : -200.0;
        }

        // Write the file again as 16-bit WAV with gain (dB) — the browser plays it
        bool writeWithGain (DawdContext& ctx, const juce::File& from, const juce::File& to, double gainDb)
        {
            std::unique_ptr<juce::AudioFormatReader> reader (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (from));

            if (reader == nullptr || reader->lengthInSamples <= 0)
                return false;

            juce::AudioBuffer<float> buf ((int) reader->numChannels, (int) reader->lengthInSamples);
            reader->read (&buf, 0, buf.getNumSamples(), 0, true, true);
            const double rate = reader->sampleRate;
            reader.reset();
            buf.applyGain ((float) juce::Decibels::decibelsToGain (gainDb));

            to.deleteFile();
            std::unique_ptr<juce::OutputStream> out (to.createOutputStream().release());
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (out.get(), rate, (unsigned int) buf.getNumChannels(), 16, {}, 0));

            if (w == nullptr)
                return false;

            out.release();
            return w->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
        }

        // The files of the previous preview go with the next one
        juce::Array<juce::File>& lastFiles()
        {
            static juce::Array<juce::File> files;
            return files;
        }

        constexpr double silentDb = -70.0;
        constexpr double tailSeconds = 1.5;     // release, reverb and delay tails
    }

    // previewPlugin {name, format?, uid?, class?, preset?, track?, start?, seconds?}
    juce::var opPreviewPlugin (DawdContext& ctx, const juce::var& cmd)
    {
        auto name = cmd.getProperty ("name", {}).toString();

        if (name.isEmpty())
            return resultObj (false, { { "error", "need name (a plugin from listPlugins)" } });

        auto cls = cmd.getProperty ("class", {}).toString();

        if (cls.isNotEmpty() && cls != "instrument" && cls != "midiFx" && cls != "audioFx")
            return resultObj (false, { { "error", "class must be midiFx, instrument or audioFx" } });

        const double seconds = cmd.hasProperty ("seconds") ? (double) cmd.getProperty ("seconds", 4.0) : 4.0;

        if (! std::isfinite (seconds) || seconds < 1.0 || seconds > 10.0)
            return resultObj (false, { { "error", "seconds must be 1..10" } });

        const double start = cmd.hasProperty ("start") ? (double) cmd.getProperty ("start", 0.0) : 0.0;

        if (! std::isfinite (start) || start < 0.0)
            return resultObj (false, { { "error", "start must be >= 0 (seconds)" } });

        int track = -1;

        if (cmd.hasProperty ("track"))
        {
            track = (int) (double) cmd.getProperty ("track", -1.0);

            if (track < 0 || track >= userTracks (*ctx.edit).size())
                return resultObj (false, { { "error", "no such track: " + cmd.getProperty ("track", {}).toString() } });
        }

        juce::String err, ownCls;
        auto state = newPluginState (ctx, name, cmd.getProperty ("format", {}).toString(), cmd.getProperty ("uid", {}).toString(), err, &ownCls);

        if (err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (state.getProperty (te::IDs::type).toString() == ExternalMidiPlugin::xmlTypeName)
            return resultObj (false, { { "error", "nothing to hear in a preview: External MIDI plays a device outside unidaw" } });

        // class given (VST3 MIDI effects do not report themselves), else the plugin's own
        if (cls.isEmpty())
            cls = ownCls;

        for (auto& f : lastFiles())
            f.deleteFile();

        lastFiles().clear();

        const auto id = juce::Uuid().toString();
        const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory);
        const auto wetFile = tmp.getChildFile ("unidaw-preview-" + id + ".wav");
        const auto dryFile = tmp.getChildFile ("unidaw-preview-" + id + "-dry.wav");
        const auto raw = uniqueTempFile ("unidaw-preview-raw", ".wav");
        const auto rawDry = uniqueTempFile ("unidaw-preview-raw", ".wav");
        const juce::ScopeGuard removeRaw { [&] { raw.deleteFile(); rawDry.deleteFile(); } };

        juce::String source, note;
        double length = 0.0, inputSeconds = 0.0;

        if (cls == "instrument" || cls == "midiFx")
        {
            // instrument: the phrase, if silent the drum pattern; MIDI effect: phrase → it → 4OSC
            juce::ValueTree synth;

            if (cls == "midiFx")
            {
                synth = newPluginState (ctx, "4OSC", "builtin", {}, err);

                if (err.isNotEmpty())
                    return resultObj (false, { { "error", err } });
            }

            for (int attempt = 0; attempt < 2; ++attempt)
            {
                auto edit = newEdit (ctx, 1);

                if (edit == nullptr)
                    return resultObj (false, { { "error", "cannot create the preview edit" } });

                auto* t = te::getAudioTracks (*edit).getFirst();

                if (auto e = attempt == 0 ? addNotes (*t, std::begin (phrase), std::end (phrase)) : addNotes (*t, drumPattern()); e.isNotEmpty())
                    return resultObj (false, { { "error", e } });

                auto* plugin = insertCopy (*edit, *t, state, 0);

                if (plugin == nullptr)
                    return resultObj (false, { { "error", "cannot load " + name } });

                if (cmd.hasProperty ("preset"))
                    if (auto e = applyPreset (ctx, *plugin, cmd.getProperty ("preset", {})); e.isNotEmpty())
                        return resultObj (false, { { "error", e } });

                if (synth.isValid() && insertCopy (*edit, *t, synth, 1) == nullptr)
                    return resultObj (false, { { "error", "cannot load 4OSC" } });

                length = phraseSeconds + tailSeconds;

                if (auto e = renderEdit (ctx, *edit, length, raw); e.isNotEmpty())
                    return resultObj (false, { { "error", e } });

                source = attempt == 0 ? "phrase" : "drums";

                if (cls == "midiFx" || peakDbOf (ctx, raw) > silentDb)
                    break;
            }
        }
        else
        {
            // audio effect: the selected track from start, else the built-in example
            if (track >= 0)
            {
                double s0 = 0.0, s1 = 0.0;
                int ti = -1;
                inputSeconds = juce::jmax (0.0, juce::jmin (seconds, ctx.edit->getLength().inSeconds() - start));
                auto e = inputSeconds < 0.5 ? juce::String ("less than 0.5 s of the song after " + juce::String (start, 2) + " s")
                                            : renderMixRange (ctx, obj ({ { "track", track }, { "start", start }, { "end", start + inputSeconds } }),
                                                              rawDry, s0, s1, ti);

                if (e.isEmpty() && peakDbOf (ctx, rawDry) > silentDb)
                    source = "track";
                else
                    note = (e.isNotEmpty() ? e : "the track is silent from " + juce::String (start, 2) + " s")
                           + juce::String::fromUTF8 (" — previewed on the example");
            }

            if (source.isEmpty())
            {
                // Example: chords through 4OSC and the Drum Kit, 4 s
                auto osc = newPluginState (ctx, "4OSC", "builtin", {}, err);
                auto kit = err.isEmpty() ? newPluginState (ctx, "Drum Kit", "builtin", {}, err) : juce::ValueTree();

                if (err.isNotEmpty())
                    return resultObj (false, { { "error", err } });

                auto edit = newEdit (ctx, 2);

                if (edit == nullptr)
                    return resultObj (false, { { "error", "cannot create the preview edit" } });

                auto tracks = te::getAudioTracks (*edit);

                if (auto e = addNotes (*tracks[0], std::begin (phrase), std::end (phrase)); e.isNotEmpty())
                    return resultObj (false, { { "error", e } });

                if (auto e = addNotes (*tracks[1], drumPattern()); e.isNotEmpty())
                    return resultObj (false, { { "error", e } });

                if (insertCopy (*edit, *tracks[0], osc, 0) == nullptr || insertCopy (*edit, *tracks[1], kit, 0) == nullptr)
                    return resultObj (false, { { "error", "cannot load the example instruments" } });

                inputSeconds = phraseSeconds;

                if (auto e = renderEdit (ctx, *edit, inputSeconds, rawDry); e.isNotEmpty())
                    return resultObj (false, { { "error", e } });

                source = "example";
            }

            // The effect on the input, with a tail
            auto edit = newEdit (ctx, 1);

            if (edit == nullptr)
                return resultObj (false, { { "error", "cannot create the preview edit" } });

            auto* t = te::getAudioTracks (*edit).getFirst();

            if (t->insertWaveClip ("input", rawDry, { { te::TimePosition(), te::TimePosition::fromSeconds (inputSeconds) }, {} }, false) == nullptr)
                return resultObj (false, { { "error", "cannot create the preview edit" } });

            auto* plugin = insertCopy (*edit, *t, state, 0);

            if (plugin == nullptr)
                return resultObj (false, { { "error", "cannot load " + name } });

            if (cmd.hasProperty ("preset"))
                if (auto e = applyPreset (ctx, *plugin, cmd.getProperty ("preset", {})); e.isNotEmpty())
                    return resultObj (false, { { "error", e } });

            length = inputSeconds + tailSeconds;

            if (auto e = renderEdit (ctx, *edit, length, raw); e.isNotEmpty())
                return resultObj (false, { { "error", e } });
        }

        // Instruments: to -1 dBFS peak (their level says little about the sound).
        // Effects: dry and wet with the same gain, only down so neither clips —
        // the level difference of the effect stays audible
        const double peakDb = peakDbOf (ctx, raw);
        const bool effect = cls == "audioFx";
        const double dryPeakDb = effect ? peakDbOf (ctx, rawDry) : -200.0;
        double gainDb = 0.0;

        if (! effect && peakDb > silentDb)
            gainDb = -1.0 - peakDb;
        else if (effect)
            gainDb = juce::jmin (0.0, -1.0 - juce::jmax (peakDb, dryPeakDb));

        if (! writeWithGain (ctx, raw, wetFile, gainDb) || (effect && ! writeWithGain (ctx, rawDry, dryFile, gainDb)))
            return resultObj (false, { { "error", "cannot write " + wetFile.getFullPathName() } });

        lastFiles().add (wetFile);

        if (effect)
            lastFiles().add (dryFile);

        if (peakDb <= silentDb)
            note = (note.isNotEmpty() ? note + "; " : juce::String()) + juce::String::fromUTF8 ("the preview is silent — the plugin made no sound here");

        auto res = resultObj (true, { { "file", wetFile.getFullPathName() }, { "class", cls }, { "source", source },
                                      { "seconds", db1 (length) }, { "peakDb", db1 (juce::jmax (-200.0, peakDb)) },
                                      { "gainDb", db1 (gainDb) } });

        if (effect)
        {
            res.getDynamicObject()->setProperty ("dry", dryFile.getFullPathName());
            res.getDynamicObject()->setProperty ("dryPeakDb", db1 (juce::jmax (-200.0, dryPeakDb)));
        }

        if (source == "track")
        {
            res.getDynamicObject()->setProperty ("start", db1 (start));
            res.getDynamicObject()->setProperty ("track", userTracks (*ctx.edit)[track]->getName());
        }

        if (note.isNotEmpty())
            res.getDynamicObject()->setProperty ("note", note);

        return res;
    }
}
