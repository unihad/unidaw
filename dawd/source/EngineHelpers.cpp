#include "EngineHelpers.h"
#include "Ara.h"
#include "ClipAlias.h"
#include "ClipChain.h"
#include "Push2.h"
#include "Mackie.h"
#include "Modular.h"
#include "Origins.h"
#include "PluginSettings.h"
#include "PluginSandbox.h"
#include "SampleLibrary.h"

#include <algorithm>
#include <cmath>

namespace dawd
{
    te::AudioTrack* getOrInsertAudioTrackAt (te::Edit& edit, int index)
    {
        while (userTracks (edit).size() <= index)
        {
            edit.getTransport().stopIfRecording();

            if (appendUserTrack (edit) == nullptr)
                return nullptr;
        }

        return userTracks (edit)[index];
    }

    te::AudioTrack* makeLaneTrack (te::Edit& edit, te::AudioTrack& target)
    {
        auto* laneTrack = getOrInsertAudioTrackAt (edit, (int) userTracks (edit).size());

        if (laneTrack == nullptr)
            return nullptr;

        // The lane runs into its group — no send of its own to Main
        for (auto* p : laneTrack->pluginList.getPlugins())
            if (dynamic_cast<te::AuxSendPlugin*> (p) != nullptr)
                p->deleteFromParent();

        laneTrack->getOutput().setOutputToTrack (&target);
        laneTrack->getOutput().updateOutput();
        setTrackType (edit, *laneTrack, isMidiTrack (target));

        int laneNo = 1;

        for (auto* t : userTracks (edit))
            if (t != laneTrack && laneGroupOf (*t) == &target && ! isCompLane (*t))   // the comp does not count
                ++laneNo;

        laneTrack->setName (target.getName() + "." + juce::String (laneNo));
        return laneTrack;
    }

    void activateLane (te::Edit& edit, te::AudioTrack& lane)
    {
        auto* groupHead = &lane;

        if (auto* dest = laneGroupOf (lane))
            groupHead = dest;

        for (auto* t : userTracks (edit))
            if (t != &lane && laneGroupOf (*t) == groupHead)
                t->setMute (true);

        groupHead->setMute (false);
        lane.setMute (false);
    }

    juce::String parseGrid (const juce::var& grid, double& beats)
    {
        const auto fail = juce::String ("grid must be like 1/16, 1/8T, 1/8. or a number of beats");

        if (grid.isInt() || grid.isDouble() || grid.isInt64())
        {
            beats = (double) grid;

            // grid: 16 meant "16 beats per grid slot" (field test 1d: a
            // slot with -680 ms) — almost always 1/16 was meant
            if (beats > 4.0 && beats <= 64.0 && std::abs (beats - std::round (beats)) < 1.0e-9)
                return "grid " + juce::String ((int) beats) + " would be " + juce::String ((int) beats)
                       + juce::String::fromUTF8 (" beats per slot — did you mean \"1/") + juce::String ((int) beats) + "\"?";

            return beats > 0.0 && beats <= 4.0 ? juce::String() : fail;
        }

        auto s = grid.toString().trim();

        if (! s.startsWith ("1/"))
            return fail;

        bool triplet = s.endsWithIgnoreCase ("T"), dotted = s.endsWith (".");
        auto den = s.substring (2, s.length() - (triplet || dotted ? 1 : 0)).getIntValue();

        if (den != 1 && den != 2 && den != 4 && den != 8 && den != 16 && den != 32 && den != 64)
            return fail;

        beats = 4.0 / den * (triplet ? 2.0 / 3.0 : 1.0) * (dotted ? 1.5 : 1.0);
        return {};
    }

    te::AudioTrack* activeLaneOf (te::Edit& edit, te::AudioTrack& group)
    {
        for (auto* t : userTracks (edit))
            if (laneGroupOf (*t) == &group && ! t->isMuted (false))
                return t;

        return nullptr;
    }

    bool rangeIsFree (te::AudioTrack& track, double start, double end)
    {
        for (auto* c : track.getClips())
        {
            auto pos = c->getPosition();

            if (pos.getStart().inSeconds() < end - 1.0e-6 && pos.getEnd().inSeconds() > start + 1.0e-6)
                return false;
        }

        return true;
    }

    juce::StringArray clipsInRange (te::AudioTrack& track, double start, double end)
    {
        juce::StringArray out;

        for (auto* c : track.getClips())
        {
            auto pos = c->getPosition();

            if (pos.getStart().inSeconds() < end - 1.0e-6 && pos.getEnd().inSeconds() > start + 1.0e-6)
                out.add ("'" + c->getName() + "' (" + juce::String (pos.getStart().inSeconds(), 1) + "-"
                         + juce::String (pos.getEnd().inSeconds(), 1) + " s)");
        }

        return out;
    }

    juce::StringArray playingLanesWithClips (te::Edit& edit, te::AudioTrack& group)
    {
        juce::StringArray out;

        for (auto* t : userTracks (edit))
            if (laneGroupOf (*t) == &group && ! t->isMuted (false) && ! t->getClips().isEmpty())
                out.add (t->getName());

        return out;
    }

    bool inputAllowed (DawdContext& ctx, te::InputDevice& device)
    {
        // Push 2: its port and the pad input belong to the Push 2 control
        if (device.isMidi() && push2OwnsInput (device.getName()))
            return false;

        // Mackie Control: its port feeds the controller profile
        if (device.isMidi() && mackieOwnsInput (device.getName()))
            return false;

        return ! ctx.midiLoopbackOnly
            || dynamic_cast<te::PhysicalMidiInputDevice*> (&device) == nullptr
            || isTestMidiInput (device.getName());
    }

    te::InputDeviceInstance* armInputInstance (DawdContext& ctx, bool midi)
    {
        auto& dm = ctx.engine->getDeviceManager();

        if (midi && dm.getNumMidiInDevices() == 0)
        {
            // The ALSA seq device only shows up in the enumeration after
            // seconds (PipeWire) — rescan with retries instead of letting
            // the first record run into nothing.
            for (int i = 0; i < 20 && dm.getNumMidiInDevices() == 0; ++i)
            {
                dm.rescanMidiDeviceList();
                juce::Thread::sleep (100);
                juce::Timer::callPendingTimersSynchronously();
            }
        }

        if (midi)
        {
            for (auto mi : dm.getMidiInDevices())
                if (inputAllowed (ctx, *mi))
                    mi->setEnabled (true);
        }
        else
            for (auto* wi : dm.getWaveInputDevices())
                wi->setEnabled (true);

        dm.dispatchPendingUpdates();

        ctx.edit->getTransport().ensureContextAllocated();
        auto context = ctx.edit->getTransport().getCurrentPlaybackContext();
        te::InputDeviceInstance* instance = nullptr;

        if (midi)
        {
            if (auto* dev = dm.getDefaultMidiInDevice(); dev != nullptr && inputAllowed (ctx, *dev))
                instance = context->getInputFor (dev);

            if (instance == nullptr)
                for (auto in : context->getAllInputs())
                    if (in->getInputDevice().isMidi() && inputAllowed (ctx, in->getInputDevice()))
                        { instance = in; break; }
        }
        else
        {
            if (auto* dev = dm.getDefaultWaveInDevice())
                instance = context->getInputFor (dev);

            if (instance == nullptr)
                for (auto in : context->getAllInputs())
                    if (! in->getInputDevice().isMidi())
                        { instance = in; break; }
        }

        return instance;
    }

    te::InputDeviceInstance* inputInstanceFor (DawdContext& ctx, te::InputDevice* device)
    {
        if (device == nullptr)
            return nullptr;

        ctx.edit->getTransport().ensureContextAllocated();
        return ctx.edit->getTransport().getCurrentPlaybackContext()->getInputFor (device);
    }

    namespace
    {
        std::vector<te::InputDevice*> allInputs (DawdContext& ctx)
        {
            auto& dm = ctx.engine->getDeviceManager();
            std::vector<te::InputDevice*> all;

            for (auto* wi : dm.getWaveInputDevices())
                all.push_back (wi);

            for (auto mi : dm.getMidiInDevices())
                if (inputAllowed (ctx, *mi))
                    all.push_back (mi.get());

            return all;
        }
    }

    namespace
    {
        // The engine names a wave input after its channels ("capture_AUX 0 + 1"
        // over JACK) and derives the deviceID from that name; saved songs keep
        // both in INPUTDEVICES. So only the display changes: over JACK the
        // name of the chosen input device.
        juce::String inputBaseName (DawdContext& ctx, te::InputDevice& device)
        {
            if (device.getDeviceType() == te::InputDevice::waveDevice)
                if (auto& adm = ctx.engine->getDeviceManager().deviceManager; adm.getCurrentAudioDeviceType() == "JACK")
                    if (auto name = adm.getAudioDeviceSetup().inputDeviceName; name.isNotEmpty())
                        return name;

            return device.getName();
        }
    }

    juce::String inputDisplayName (DawdContext& ctx, te::InputDevice& device)
    {
        const auto name = inputBaseName (ctx, device);
        int same = 0;

        for (auto* d : allInputs (ctx))
        {
            if (inputBaseName (ctx, *d) != name)
                continue;

            ++same;

            if (d == &device)
                return same == 1 ? name : name + " #" + juce::String (same);
        }

        return name;
    }

    te::InputDevice* findInputByName (DawdContext& ctx, const juce::String& name)
    {
        for (auto* d : allInputs (ctx))
            if (inputDisplayName (ctx, *d) == name)
                return d;

        return nullptr;
    }

    juce::Array<juce::var> enumerateInputs (DawdContext& ctx)
    {
        auto& dm = ctx.engine->getDeviceManager();
        auto tracks = userTracks (*ctx.edit);
        // Read only: do NOT create the audio graph for this. ensureContextAllocated
        // built, on every state after loading or after the idle release
        // (releaseIdleGraph), the whole graph including prepareToPlay of all plugins
        // (agent project with Surge/samplers: 1.1-1.4 s on the message thread).
        // Without a graph the assignments are in the Edit (INPUTDEVICES), the same
        // source the InputDeviceInstance reads its targets from.
        auto context = ctx.edit->getTransport().getCurrentPlaybackContext();
        auto inputDevices = ctx.edit->state.getChildWithName (te::IDs::INPUTDEVICES);

        auto toIndices = [&] (const juce::Array<te::EditItemID>& targets)
        {
            juce::Array<juce::var> idx;

            for (auto id : targets)
                for (int i = 0; i < tracks.size(); ++i)
                    if (tracks[i]->itemID == id)
                        { idx.add (i); break; }

            return idx;
        };

        auto trackIndicesFor = [&] (te::InputDevice& device)
        {
            if (context != nullptr)
            {
                auto* in = context->getInputFor (&device);
                return in != nullptr ? toIndices (in->getTargets()) : juce::Array<juce::var>();
            }

            // like InputDeviceInstance::getTargets: disabled devices have
            // no targets; state by deviceID, otherwise by name (old Edits)
            juce::Array<te::EditItemID> targets;

            if (! device.isEnabled())
                return juce::Array<juce::var>();

            juce::ValueTree st;

            for (const auto& v : inputDevices)
                if (v.hasType (te::IDs::INPUTDEVICE) && v[te::IDs::deviceID] == device.getDeviceID())
                    { st = v; break; }

            if (! st.isValid())
                for (const auto& v : inputDevices)
                    if (v.hasType (te::IDs::INPUTDEVICE) && v[te::IDs::name] == device.getName())
                        { st = v; break; }

            for (const auto& d : st)
                if (d.hasType (te::IDs::INPUTDEVICEDESTINATION))
                    if (auto tid = te::EditItemID::fromProperty (d, te::IDs::targetID); tid.isValid())
                        targets.add (tid);

            return toIndices (targets);
        };

        juce::Array<juce::var> inputs;

        for (auto* wi : dm.getWaveInputDevices())
            inputs.add (resultObj (true, {
                { "name", inputDisplayName (ctx, *wi) }, { "type", "audio" },
                { "enabled", wi->isEnabled() },
                { "tracks", trackIndicesFor (*wi) } }));

        for (auto mi : dm.getMidiInDevices())
            if (inputAllowed (ctx, *mi))
                inputs.add (resultObj (true, {
                    { "name", inputDisplayName (ctx, *mi) }, { "type", "midi" },
                    { "enabled", mi->isEnabled() },
                    { "tracks", trackIndicesFor (*mi) } }));

        return inputs;
    }

    const char* const inputTargetReason = "an input feeds tracks only - connect it to a track and route that track on";

    void addInputRouting (DawdContext& ctx, juce::var& routing, bool compact, bool reasons, const MatrixCells& wanted)
    {
        auto* r = routing.getDynamicObject();

        if (r == nullptr || ctx.edit == nullptr)
            return;

        auto& edit = *ctx.edit;
        auto tracks = userTracks (edit);

        // The columns of the matrix, in the order of routingState
        juce::StringArray cols;

        for (auto key : { "plugins", "groups" })
            if (auto* arr = r->getProperty (key).getArray())
                for (auto& n : *arr)
                    cols.add (n.getProperty ("id", {}).toString());

        cols.add ("main");

        if (auto* arr = r->getProperty ("sources").getArray())
            for (auto& n : *arr)
                cols.add (n.getProperty ("id", {}).toString());

        juce::Array<juce::var> inputs, rows, reasonRows;

        for (auto& in : enumerateInputs (ctx))
        {
            const auto id = "in:" + in.getProperty ("name", {}).toString();
            juce::StringArray targets;

            // A lane target (during a recording) counts for its track
            if (auto* idx = in.getProperty ("tracks", {}).getArray())
                for (auto& i : *idx)
                    if (auto* t = tracks[(int) i])
                        if (auto tid = trackNodeId (edit, laneGroupOf (*t) != nullptr ? *laneGroupOf (*t) : *t); tid.isNotEmpty())
                            targets.addIfNotAlreadyThere (tid);

            juce::Array<juce::var> targetVars, cells, allowed;
            juce::NamedValueSet blocked;

            for (auto& t : targets)
                targetVars.add (t);

            inputs.add (resultObj (true, { { "id", id }, { "name", in.getProperty ("name", {}) },
                                           { "type", in.getProperty ("type", {}) }, { "targets", targetVars } }));

            for (auto& to : cols)
            {
                if (! compact && (wanted.none || ! wanted.covers (id, to)))
                    continue;

                const bool connected = targets.contains (to);
                juce::String reason;

                if (! to.startsWithChar ('t'))
                    reason = inputTargetReason;
                else if (! connected)
                    reason = trackInputError (edit, findRouteNode (edit, to));

                if (! compact)
                    cells.add (resultObj (true, { { "to", to }, { "connected", connected }, { "reason", reason },
                                                  { "level", connected ? 1.0 : 0.0 }, { "feedback", juce::var() },
                                                  { "feedbackReason", inputTargetReason }, { "sidechain", false },
                                                  { "sidechainReason", inputTargetReason } }));
                else if (connected)
                    continue;
                else if (reason.isEmpty())
                    allowed.add (to);
                else if (auto* list = blocked.getVarPointer (juce::Identifier (reason)))
                    list->append (to);
                else
                    blocked.set (juce::Identifier (reason), juce::Array<juce::var> { to });
            }

            if (! compact)
                rows.add (resultObj (true, { { "from", id }, { "input", true }, { "cells", cells } }));
            else if (reasons)
            {
                auto* o = new juce::DynamicObject();
                o->setProperty ("from", id);

                if (! allowed.isEmpty())
                    o->setProperty ("allowed", allowed);

                if (! blocked.isEmpty())
                {
                    auto* b = new juce::DynamicObject();

                    for (auto& nv : blocked)
                        b->setProperty (nv.name, nv.value);

                    o->setProperty ("blocked", juce::var (b));
                }

                reasonRows.add (juce::var (o));
            }
        }

        r->setProperty ("inputs", inputs);

        if (! compact && ! wanted.none)
            r->setProperty ("inputMatrix", rows);
        else if (compact && reasons)
            r->setProperty ("inputReasons", reasonRows);
    }

    // Decode compressed formats (ogg, flac, mp3) to WAV once —
    // a render with such a clip in the Edit does not come back. The
    // WAV lies in media/ next to the Edit ("<name>.<ext>.wav", new after a
    // change of the source); uncompressed files stay as they are.
    juce::File playableAudioFile (DawdContext& ctx, const juce::File& file, juce::String& err)
    {
        juce::AudioFormat* format = nullptr;
        std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFindingFormat (*ctx.engine, file, format));

        if (reader == nullptr || format == nullptr || ! format->isCompressed())
            return file;

        auto editFile = ctx.edit->editFileRetriever ? ctx.edit->editFileRetriever() : juce::File();
        auto dir = editFile != juce::File() ? editFile.getSiblingFile ("media")
                                            : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("dawd-media");
        auto wav = dir.getChildFile (file.getFileName() + ".wav");

        if (wav.existsAsFile() && wav.getLastModificationTime() >= file.getLastModificationTime())
        {
            recordOrigins (wav, { file.getFullPathName() });   // also for older projects
            return wav;
        }

        if (! dir.createDirectory().wasOk())
        {
            err = "cannot create " + dir.getFullPathName();
            return {};
        }

        juce::TemporaryFile tmp (wav);
        std::unique_ptr<juce::AudioFormatWriter> writer (
            juce::WavAudioFormat().createWriterFor (new juce::FileOutputStream (tmp.getFile()), reader->sampleRate,
                                                    reader->numChannels, 24, {}, 0));

        if (writer == nullptr || ! writer->writeFromAudioReader (*reader, 0, -1))
        {
            err = "cannot decode " + file.getFileName();
            return {};
        }

        writer.reset();

        if (! tmp.overwriteTargetFileWithTemporary())
        {
            err = "cannot write " + wav.getFullPathName();
            return {};
        }

        recordOrigins (wav, { file.getFullPathName() });
        return wav;
    }

    juce::String insertAudioClip (DawdContext& ctx, int trackIndex, const juce::File& file, double start,
                                  double* lengthOut, double sourceStart, double sourceLength)
    {
        juce::String decodeError;
        auto source = playableAudioFile (ctx, file, decodeError);

        if (decodeError.isNotEmpty())
            return decodeError;

        te::AudioFile audioFile (*ctx.engine, source);

        if (! audioFile.isValid())
            return "invalid audio file";

        auto tracks = userTracks (*ctx.edit);

        // The next track (index == count) is created — the Edit starts without tracks
        if (trackIndex < 0 || trackIndex > tracks.size())
            return "no such track";

        auto* track = trackIndex == tracks.size()
                          ? getOrInsertAudioTrackAt (*ctx.edit, trackIndex)
                          : tracks[trackIndex];

        if (track == nullptr)
            return "cannot create track";

        // A range of the file (a chop) — opAddClip checks it against the
        // file before any track artefact
        const double fileLength = audioFile.getLength();
        sourceStart = juce::jlimit (0.0, fileLength, sourceStart);
        double length = sourceLength > 0.0 ? juce::jmin (sourceLength, fileLength - sourceStart)
                                           : fileLength - sourceStart;

        if (lengthOut != nullptr)
            *lengthOut = length;

        if (track->insertWaveClip (file.getFileNameWithoutExtension(), source,
                                   { { te::TimePosition::fromSeconds (start),
                                       te::TimePosition::fromSeconds (start + length) },
                                     te::TimeDuration::fromSeconds (sourceStart) }, false) == nullptr)
            return "cannot insert the clip";

        // The AudioFileCache scans asynchronously — until then AudioFile::isValid reports
        // rate 0 and the live graph does not include the clip node (first playback
        // silent). Fill the info synchronously so the next graph contains the clip.
        ctx.engine->getAudioFileManager().validateFile (audioFile, true);

        return {};
    }

    bool waitForClipRenders (te::Edit& edit, int timeoutMs)
    {
        auto busy = [&edit]
        {
            for (auto* t : te::getAudioTracks (edit))
                for (auto* c : t->getClips())
                    if (auto* ac = dynamic_cast<te::AudioClipBase*> (c))
                        // reverse only: stretched clips (Rubberband) report
                        // "proxy needed" permanently when headless, but are
                        // stretched in real time in the render and sound right
                        if (ac->isGeneratingPlaybackFile() && ac->getIsReversed())
                            return true;

            return false;
        };

        auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;

        while (busy())
        {
            if (juce::Time::getMillisecondCounter() > end)
                return false;

            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        }

        return true;
    }

    bool isClipFileMissing (const te::AudioClipBase& ac)
    {
        return ! ac.getOriginalFile().existsAsFile();
    }

    juce::Array<MissingFile> missingMedia (te::Edit& edit, const te::Renderer::Parameters* scope)
    {
        juce::Array<MissingFile> out;
        const auto users = userTracks (edit);
        const auto all = te::getAllTracks (edit);

        for (int ti = 0; ti < all.size(); ++ti)
        {
            auto* at = dynamic_cast<te::AudioTrack*> (all[ti]);

            if (at == nullptr || (scope != nullptr && ! scope->tracksToDo.isZero() && ! scope->tracksToDo[ti]))
                continue;

            auto* group = dynamic_cast<te::AudioTrack*> (at->getOutput().getDestinationTrack());
            const bool freeze = ! users.contains (at) && group != nullptr && freezeTrackOf (edit, *group) == at;

            if (! users.contains (at) && ! freeze)
                continue;

            for (auto* c : at->getClips())
            {
                auto* ac = dynamic_cast<te::AudioClipBase*> (c);

                if (ac == nullptr || ac->disabled)
                    continue;

                // An ARA editor whose plugin is gone: the engine would play
                // the clip silent (Ara.h)
                const auto ara = isClipFileMissing (*ac) ? juce::String() : araProblem (*ac);

                if (! isClipFileMissing (*ac) && ara.isEmpty())
                    continue;

                if (scope != nullptr && (! scope->allowedClips.isEmpty() && ! scope->allowedClips.contains (c)))
                    continue;

                if (scope != nullptr && ! scope->time.overlaps (c->getEditTimeRange()))
                    continue;

                MissingFile m;
                m.kind = ara.isNotEmpty() ? "ara" : freeze ? "freeze" : "clip";
                m.problem = ara;
                m.name = c->getName();
                m.file = ac->getOriginalFile();
                auto* owner = freeze ? group : at;
                m.track = users.indexOf (owner);
                m.trackName = owner->getName();
                out.add (m);
            }
        }

        if (scope == nullptr)
            // From the module track to its plugin: a plugin in the rack of a
            // module has no owner track
            for (auto* mt : te::getAudioTracks (edit))
                if (auto* sp = mt->state.hasProperty ("dawdModule") ? dynamic_cast<te::SamplerPlugin*> (modulePlugin (*mt)) : nullptr)
                    for (int i = 0; i < sp->getNumSounds(); ++i)
                        if (auto f = te::SourceFileReference::findFileFromString (edit, sp->getSoundMedia (i)); ! f.existsAsFile())
                        {
                            MissingFile m;
                            m.kind = "sample";
                            m.name = sp->getSoundName (i);
                            m.file = f;
                            m.module = "p" + mt->state.getProperty ("dawdModule").toString();
                            out.add (m);
                        }

        // The same for the grains of a Scree that plays its sample
        if (scope == nullptr)
            for (auto* mt : te::getAudioTracks (edit))
                if (auto* grains = mt->state.hasProperty ("dawdModule") ? dynamic_cast<ScreePlugin*> (modulePlugin (*mt)) : nullptr)
                    if (const auto f = grains->sampleFile(); f != juce::File() && ! f.existsAsFile() && grains->playsSample())
                    {
                        MissingFile m;
                        m.kind = "sample";
                        m.name = f.getFileNameWithoutExtension();
                        m.file = f;
                        m.module = "p" + mt->state.getProperty ("dawdModule").toString();

                        out.add (m);
                    }

        return out;
    }

    juce::var missingMediaList (const juce::Array<MissingFile>& list)
    {
        juce::Array<juce::var> out;

        for (auto& m : list)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("kind", m.kind);

            if (m.kind == "sample")
                o->setProperty ("module", m.module);
            else
            {
                o->setProperty ("track", m.track);
                o->setProperty ("trackName", m.trackName);
            }

            o->setProperty ("name", m.name);
            o->setProperty ("file", m.file.getFullPathName());

            if (m.problem.isNotEmpty())
                o->setProperty ("problem", m.problem);
            out.add (juce::var (o));
        }

        return out;
    }

    juce::String missingMediaError (const juce::Array<MissingFile>& list)
    {
        if (list.isEmpty())
            return {};

        auto& m = list.getReference (0);
        const auto where = "track " + juce::String (m.track) + " (" + m.trackName + ")";
        juce::String text;

        if (m.kind == "freeze")
            text = "freeze audio missing for " + where + ": " + m.file.getFullPathName()
                 + " - unfreeze the track (freezeTrack on: false) and freeze it again";
        else if (m.kind == "ara")
            text = m.problem + " (clip \"" + m.name + "\" on " + where
                 + ") - install the plugin or remove the editor (setClipAra clear: true)";
        else if (m.kind == "sample")
            text = "sample file missing in " + m.module + " (" + m.name + "): " + m.file.getFullPathName()
                 + " - put the file back or replace the sample (setSamples, for Scree setPluginFile)";
        else
            text = "audio file missing for clip \"" + m.name + "\" on " + where + ": " + m.file.getFullPathName()
                 + " - put the file back or delete the clip (deleteClip)";

        if (list.size() > 1)
            text << " (" << (list.size() - 1) << " more missing - see state.missingFiles)";

        return text;
    }

    double beatsToSeconds (te::Edit& edit, double fromSeconds, double beats)
    {
        // The way there and back via the tempo track rounds: beat 0 from the
        // start of a later section gave -7e-15 s and so "start must
        // be >= 0" (field test 3, addMidiClip {section: "Refrain",
        // startBeat: 0}) — non-negative beats stay non-negative
        if (beats == 0.0)
            return 0.0;

        auto& ts = edit.tempoSequence;
        auto b0 = ts.toBeats (te::TimePosition::fromSeconds (fromSeconds));
        auto s = ts.toTime (b0 + te::BeatDuration::fromBeats (beats)).inSeconds() - fromSeconds;
        return beats > 0.0 ? juce::jmax (0.0, s) : s;
    }

    double secondsToBeats (te::Edit& edit, double fromSeconds, double seconds)
    {
        auto& ts = edit.tempoSequence;
        return (ts.toBeats (te::TimePosition::fromSeconds (fromSeconds + seconds))
                - ts.toBeats (te::TimePosition::fromSeconds (fromSeconds))).inBeats();
    }

    juce::String parseExpressionFields (const juce::var& note, double noteBeats, ExpressionDims& dims)
    {
        struct Dim { const char* name; float lo, hi; const char* unit; };
        static const Dim known[] = { { "bend", -48.0f, 48.0f, " (semitones)" }, { "pressure", 0.0f, 1.0f, "" }, { "slide", 0.0f, 1.0f, "" } };

        for (auto& d : known)
        {
            if (! note.hasProperty (d.name))
                continue;

            auto* points = note.getProperty (d.name, {}).getArray();
            auto what = juce::String (d.name);

            if (points == nullptr)
                return what + " must be a list of points [{beat, value}] (beat from the note start; [] clears)";

            std::vector<std::pair<double, float>> out;

            for (int i = 0; i < points->size(); ++i)
            {
                const auto& p = points->getReference (i);
                const auto where = what + " point " + juce::String (i + 1) + ": ";

                if (auto* o = p.getDynamicObject())
                    for (auto& prop : o->getProperties())
                        if (prop.name.toString() != "beat" && prop.name.toString() != "value")
                            return where + "unknown field '" + prop.name.toString() + "' (points take beat and value)";

                const auto bv = p.getProperty ("beat", {}), vv = p.getProperty ("value", {});

                if (! (bv.isInt() || bv.isInt64() || bv.isDouble()) || ! (vv.isInt() || vv.isInt64() || vv.isDouble()))
                    return where + "needs beat and value (numbers)";

                const double b = (double) bv;
                const double v = (double) vv;

                if (b < 0.0 || b > noteBeats + 1.0e-6)
                    return where + "beat must be 0.." + juce::String (std::round (noteBeats * 1000.0) / 1000.0)
                           + " (beats from the note start, inside the note)";

                if (v < d.lo || v > d.hi)
                    return where + "value must be " + juce::String (d.lo, 0) + ".." + juce::String (d.hi, 0) + d.unit;

                out.push_back ({ b, (float) v });
            }

            std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.first < b.first; });
            dims[what] = out;
        }

        return {};
    }

    namespace
    {
        const juce::Identifier& expressionTypeOf (const juce::String& dim)
        {
            return dim == "bend" ? te::IDs::PITCHBEND : dim == "pressure" ? te::IDs::PRESSURE : te::IDs::TIMBRE;
        }

        // Value at the note-on (sent before the note, the synth starts there)
        const juce::Identifier& initialPropOf (const juce::String& dim)
        {
            return dim == "bend" ? te::IDs::bend : dim == "pressure" ? te::IDs::pres : te::IDs::timb;
        }
    }

    void setNoteExpression (te::MidiNote& note, const ExpressionDims& dims)
    {
        auto state = note.state;

        for (auto& [dim, points] : dims)
        {
            const auto& type = expressionTypeOf (dim);

            for (int i = state.getNumChildren(); --i >= 0;)
                if (state.getChild (i).hasType (type))
                    state.removeChild (i, nullptr);

            state.removeProperty (initialPropOf (dim), nullptr);

            for (auto& [b, v] : points)
            {
                te::MidiExpression::createAndAddExpressionToNote (state, type, te::BeatPosition::fromBeats (b), v, nullptr);

                if (b < 1.0e-6)
                    state.setProperty (initialPropOf (dim), v, nullptr);
            }
        }
    }

    juce::var noteExpressionVar (const te::MidiNote& note)
    {
        auto o = new juce::DynamicObject();

        for (auto dim : { "bend", "pressure", "slide" })
        {
            juce::Array<juce::var> points;

            for (auto child : note.state)
                if (child.hasType (expressionTypeOf (dim)))
                {
                    auto p = new juce::DynamicObject();
                    p->setProperty ("beat", std::round ((double) child[te::IDs::b] * 1000.0) / 1000.0);
                    p->setProperty ("value", std::round ((double) child[te::IDs::v] * 1000.0) / 1000.0);
                    points.add (juce::var (p));
                }

            if (! points.isEmpty())
                o->setProperty (dim, points);
        }

        return juce::var (o);
    }

    void updateMpeMode (te::MidiClip& clip)
    {
        const bool mpe = te::MidiExpression::listHasExpression (clip.getSequence());

        if (clip.getMPEMode() != mpe)
            clip.setMPEMode (mpe);
    }

    void attachNoteExpression (te::MidiClip& clip, const std::vector<NoteExpression>& expr)
    {
        const auto clipStart = clip.getPosition().getStart().inSeconds();

        for (auto& e : expr)
            for (auto* n : clip.getSequence().getNotes())
                if (n->getNoteNumber() == e.pitch
                    && std::abs (n->getEditStartTime (clip).inSeconds() - clipStart - e.start) < 1.0e-3)
                {
                    setNoteExpression (*n, e.dims);
                    break;
                }

        updateMpeMode (clip);
    }

    juce::String parseNotes (te::Edit& edit, const juce::var& notes, double clipStart,
                             juce::MidiMessageSequence& seq, double& notesEnd, bool* inBeatsOut,
                             std::vector<NoteExpression>* expression)
    {
        notesEnd = 0.0;
        int inSeconds = 0, inBeats = 0;
        const juce::StringArray known { "pitch", "velocity", "start", "length", "beat", "beats", "startBeat", "lengthBeats",
                                        "bend", "pressure", "slide" };
        const auto fields = juce::String::fromUTF8 ("notes take pitch, velocity? and either start/length (seconds) or beat/beats (beats, also startBeat/lengthBeats); bend?/pressure?/slide? for MPE");

        int noteNo = 0;
        struct Note { int pitch, velocity; double start, end; };
        std::vector<Note> parsed;

        for (auto& nv : *notes.getArray())
        {
            ++noteNo;

            // Do not silently skip unknown fields — otherwise a typo
            // becomes a note at the wrong place or "invalid note"
            if (auto* o = nv.getDynamicObject())
                for (auto& prop : o->getProperties())
                    if (! known.contains (prop.name.toString()))
                        return "unknown note field '" + prop.name.toString() + juce::String::fromUTF8 ("' — ") + fields;

            const bool beats = nv.hasProperty ("beat") || nv.hasProperty ("beats")
                            || nv.hasProperty ("startBeat") || nv.hasProperty ("lengthBeats");
            ++(beats ? inBeats : inSeconds);

            if (inBeats > 0 && inSeconds > 0)
                return juce::String::fromUTF8 ("notes mix seconds (start/length) and beats (beat/beats) — use one per call");

            auto pitch = (int) (double) nv.getProperty ("pitch", -1.0);
            auto velocity = (int) (double) nv.getProperty ("velocity", 100.0);
            double noteStart, noteLength;

            if (beats)
            {
                auto b = (double) nv.getProperty ("beat", nv.getProperty ("startBeat", -1.0));
                auto len = (double) nv.getProperty ("beats", nv.getProperty ("lengthBeats", 0.0));

                if (b < 0.0 || len <= 0.0)
                    return "invalid note " + juce::String (noteNo) + ": beat must be >= 0 and beats > 0";

                // Beat 0 goes there and back through the tempo track; if the
                // clip lies on an odd beat, a tiny negative value
                // comes out (b >= 0 is checked above)
                noteStart = juce::jmax (0.0, beatsToSeconds (edit, clipStart, b));
                noteLength = beatsToSeconds (edit, clipStart, b + len) - noteStart;

                if (pitch < 0 || pitch > 127 || noteLength <= 0.0 || velocity < 1 || velocity > 127)
                    return "invalid note " + juce::String (noteNo) + ": pitch 0..127, velocity 1..127, beat >= 0, beats > 0";
            }
            else
            {
                noteStart = (double) nv.getProperty ("start", -1.0);
                noteLength = (double) nv.getProperty ("length", 0.0);
            }

            if (pitch < 0 || pitch > 127 || noteStart < 0.0 || noteLength <= 0.0 || velocity < 1 || velocity > 127)
                return "invalid note " + juce::String (noteNo) + ": pitch 0..127, velocity 1..127, start >= 0, length > 0";

            ExpressionDims dims;

            if (auto err = parseExpressionFields (nv, secondsToBeats (edit, clipStart + noteStart, noteLength), dims); err.isNotEmpty())
                return "note " + juce::String (noteNo) + ": " + err;

            if (expression != nullptr && ! dims.empty())
                expression->push_back ({ pitch, noteStart, dims });

            parsed.push_back ({ pitch, velocity, noteStart, noteStart + noteLength });
            notesEnd = juce::jmax (notesEnd, noteStart + noteLength);
        }

        // Same pitch overlapping (field test 1f P11: notes lengthened by 0.05
        // beat so they join each other): the earlier one
        // ends at the onset of the later one, as the engine does during playback.
        // Otherwise updateMatchedPairs paired them in order — the later
        // note got the note-off of the earlier one and was off after 0.05 s, in
        // every instrument (4OSC, Surge, Dexed). Same onset: the longer one stays
        std::sort (parsed.begin(), parsed.end(), [] (const Note& a, const Note& b)
        {
            return a.pitch != b.pitch ? a.pitch < b.pitch : a.start != b.start ? a.start < b.start : a.end > b.end;
        });

        std::vector<Note> kept;

        for (auto& n : parsed)
        {
            if (! kept.empty() && kept.back().pitch == n.pitch)
            {
                if (n.start <= kept.back().start)
                    continue;

                kept.back().end = juce::jmin (kept.back().end, n.start);
            }

            kept.push_back (n);
        }

        // Note-offs first: at the same time the off of the earlier
        // note then lies before the on of the next (addEvent puts it after simultaneous ones)
        std::vector<juce::MidiMessage> events;
        events.reserve (kept.size() * 2);

        for (auto& n : kept)
            events.push_back (juce::MidiMessage (juce::MidiMessage::noteOff (1, n.pitch), n.end));

        for (auto& n : kept)
            events.push_back (juce::MidiMessage (juce::MidiMessage::noteOn (1, n.pitch, (juce::uint8) n.velocity), n.start));

        // In time order: addEvent looks for the place of an event from the end,
        // with notes by pitch it went through most of the sequence for each one
        std::stable_sort (events.begin(), events.end(), [] (auto& a, auto& b) { return a.getTimeStamp() < b.getTimeStamp(); });

        for (auto& e : events)
            seq.addEvent (e);

        seq.updateMatchedPairs();

        if (inBeatsOut != nullptr)
            *inBeatsOut = inBeats > 0;

        return {};
    }

    juce::Array<juce::var> clipControllers (te::Edit& edit, te::MidiClip& clip)
    {
        juce::Array<juce::var> out;
        const auto pos = clip.getPosition();
        const auto clipStart = pos.getStart().inSeconds();
        std::vector<std::pair<double, te::MidiControllerEvent*>> events;

        // As with the notes, only what lies in the clip (do not report events
        // hidden after trimClip/splitClip)
        for (auto* e : clip.getSequence().getControllerEvents())
            if (auto s = e->getEditTime (clip).inSeconds() - clipStart; s >= -0.0005 && s < pos.getLength().inSeconds() - 0.0005)
                events.push_back ({ s, e });

        std::stable_sort (events.begin(), events.end(), [] (auto& a, auto& b) { return a.first < b.first; });

        for (auto& [s, e] : events)
        {
            const auto type = e->getType();
            juce::var controller = type;
            auto value = e->getControllerValue() >> 7;   // the engine holds 14 bits

            if (type == te::MidiControllerEvent::pitchWheelType)
            {
                controller = "pitchBend";
                value = e->getControllerValue() - 8192;
            }
            else if (type == te::MidiControllerEvent::programChangeType)
                controller = "program";
            else if (type == te::MidiControllerEvent::channelPressureType)
                controller = "channelPressure";
            else if (type == te::MidiControllerEvent::aftertouchType)
                controller = "aftertouch";
            else if (type < 0 || type > 127)
                continue;

            auto o = new juce::DynamicObject();
            o->setProperty ("controller", controller);
            o->setProperty ("beat", std::round (secondsToBeats (edit, clipStart, juce::jmax (0.0, s)) * 1000.0) / 1000.0);
            o->setProperty ("start", std::round (juce::jmax (0.0, s) * 1000.0) / 1000.0);
            o->setProperty ("value", value);

            if (type == te::MidiControllerEvent::aftertouchType)
                o->setProperty ("pitch", e->getMetadata());

            out.add (juce::var (o));
        }

        return out;
    }

    void mergeNotesRelative (te::MidiClip& clip, juce::MidiMessageSequence& seq)
    {
        // seq counts from the clip start; the engine subtracts the start of the
        // content, so notes of a clip trimmed at the left land behind its edge
        seq.addTimeToMessages (clip.getPosition().getStart().inSeconds());
        clip.mergeInMidiSequence (seq, te::MidiList::NoteAutomationType::none);
    }

    juce::String insertMidiSequence (DawdContext& ctx, int trackIndex, const juce::String& name,
                                     juce::MidiMessageSequence& seq, double start, double length,
                                     double* lengthOut, int* notesOut)
    {
        if (length <= 0.0)
            length = seq.getEndTime();

        auto* track = getOrInsertAudioTrackAt (*ctx.edit, trackIndex);

        if (track == nullptr)
            return "cannot create track";

        if (! isMidiTrack (*track))
            setTrackType (*ctx.edit, *track, true);

        auto* clip = track->insertNewClip (te::TrackItem::Type::midi, name,
                                           { te::TimePosition::fromSeconds (start),
                                             te::TimePosition::fromSeconds (start + length) }, nullptr);

        if (auto* mc = dynamic_cast<te::MidiClip*> (clip))
        {
            mergeNotesRelative (*mc, seq);

            if (notesOut != nullptr)
                *notesOut = mc->getSequence().getNumNotes();
        }
        else
            return "cannot insert the clip";

        if (lengthOut != nullptr)
            *lengthOut = length;

        return {};
    }

    namespace
    {
        // Member channels of the MPE lower zone a file track sets up (MPE
        // configuration message: RPN 6 on channel 1), 0 = not an MPE track
        int mpeMembers (const juce::MidiMessageSequence& track)
        {
            int msb = 127, lsb = 127;

            for (auto* e : track)
            {
                const auto& m = e->message;

                if (! m.isController() || m.getChannel() != 1)
                    continue;

                if (m.getControllerNumber() == 101)
                    msb = m.getControllerValue();
                else if (m.getControllerNumber() == 100)
                    lsb = m.getControllerValue();
                else if (m.getControllerNumber() == 6 && msb == 0 && lsb == 6)
                    return juce::jmin (15, m.getControllerValue());
            }

            return 0;
        }

        // One value of a member channel while a note sounds
        struct RawPoint { double seconds, beat, value; };

        // The few points whose straight lines follow the messages of a file
        // (a glide arrives as hundreds of them) within `tolerance`. A larger
        // step (more than `step`) after more than 50 ms of rest is a jump: two
        // points at the same beat
        std::vector<std::pair<double, float>> fitPoints (const std::vector<RawPoint>& raw, double tolerance, double step)
        {
            std::vector<std::pair<double, double>> line;

            for (size_t i = 0; i < raw.size(); ++i)
            {
                if (i > 0 && raw[i].seconds - raw[i - 1].seconds > 0.05 && std::abs (raw[i].value - raw[i - 1].value) > step)
                    line.push_back ({ raw[i].beat, raw[i - 1].value });

                line.push_back ({ raw[i].beat, raw[i].value });
            }

            // Douglas-Peucker: keep the point farthest from the line between
            // two kept ones until all lie within the tolerance
            std::vector<bool> keep (line.size(), false);
            keep.front() = keep.back() = true;
            std::vector<std::pair<size_t, size_t>> open { { 0, line.size() - 1 } };

            while (! open.empty())
            {
                const auto [a, b] = open.back();
                open.pop_back();
                const double length = line[b].first - line[a].first;
                const double rise = line[b].second - line[a].second;
                // Ticks round the time of a message: on a steep line that is a lot of value
                double worst = tolerance + (length > 1.0e-9 ? std::abs (rise) / length / 960.0 : 0.0);
                size_t at = a;

                for (size_t i = a + 1; i < b; ++i)
                {
                    const double x = length > 1.0e-9 ? (line[i].first - line[a].first) / length : 0.0;
                    const double off = std::abs (line[i].second - line[a].second - x * rise);

                    if (off > worst)
                    {
                        worst = off;
                        at = i;
                    }
                }

                if (at != a)
                {
                    keep[at] = true;
                    open.push_back ({ a, at });
                    open.push_back ({ at, b });
                }
            }

            // Two digits: finer than the steps of 7-bit values, and a bend of
            // 2 semitones comes back as 2, not as 1.998
            std::vector<std::pair<double, float>> out;

            for (size_t i = 0; i < line.size(); ++i)
                if (keep[i])
                    out.push_back ({ line[i].first, (float) (std::round (line[i].second * 100.0) / 100.0) });

            return out;
        }

        // An MPE file track (times in seconds): bend, pressure and slide of the
        // member channels become the expression of their notes, everything else
        // (notes, controllers of the master channel) goes to `out`
        void readMpeTrack (te::Edit& edit, const juce::MidiMessageSequence& track, int members, double clipStart,
                           juce::MidiMessageSequence& out, std::vector<NoteExpression>& expression)
        {
            struct Channel { std::map<juce::String, double> now; int msb = 127, lsb = 127, range = 48; std::vector<size_t> sounding; };
            const std::map<juce::String, double> rest { { "bend", 0.0 }, { "pressure", 0.0 }, { "slide", 0.5 } };
            struct Note { int pitch; double start; std::map<juce::String, std::vector<RawPoint>> dims; };
            std::array<Channel, 17> channels;
            std::vector<Note> notes;

            for (auto& c : channels)
                c.now = rest;

            for (auto* e : track)
            {
                const auto& m = e->message;
                const double t = m.getTimeStamp();
                auto& c = channels[(size_t) juce::jlimit (0, 16, m.getChannel())];
                const bool member = m.getChannel() >= 2 && m.getChannel() <= members + 1;

                auto change = [&] (const juce::String& dim, double v)
                {
                    c.now[dim] = v;

                    for (auto i : c.sounding)
                    {
                        const double beat = secondsToBeats (edit, clipStart + notes[i].start, t - notes[i].start);
                        auto& points = notes[i].dims[dim];

                        if (beat < 1.0e-6)
                            points.clear();   // right behind the note-on: the start value

                        points.push_back ({ t, juce::jmax (0.0, beat), v });
                    }
                };

                if (m.isController())
                {
                    const int cc = m.getControllerNumber(), v = m.getControllerValue();

                    if (cc == 101 || cc == 100)
                    {
                        (cc == 101 ? c.msb : c.lsb) = v;
                        continue;
                    }

                    if ((cc == 6 || cc == 38) && ! (c.msb == 127 && c.lsb == 127))
                    {
                        if (cc == 6 && c.msb == 0 && c.lsb == 0 && member)
                            for (int ch = 2; ch <= members + 1; ++ch)   // counts for all members
                                channels[(size_t) ch].range = v;

                        continue;
                    }

                    if (cc == 74 && member)
                    {
                        change ("slide", v / 127.0);
                        continue;
                    }
                }
                else if (member && m.isPitchWheel())
                {
                    const int v = m.getPitchWheelValue() - 8192;
                    change ("bend", juce::jlimit (-48.0, 48.0, v / (v > 0 ? 8191.0 : 8192.0) * c.range));
                    continue;
                }
                else if (member && m.isChannelPressure())
                {
                    change ("pressure", m.getChannelPressureValue() / 127.0);
                    continue;
                }
                else if (member && m.isNoteOn())
                {
                    Note n { m.getNoteNumber(), t, {} };

                    for (auto& [dim, v] : c.now)
                        n.dims[dim] = { { t, 0.0, v } };

                    c.sounding.push_back (notes.size());
                    notes.push_back (n);
                }
                else if (member && m.isNoteOff())
                {
                    for (auto it = c.sounding.begin(); it != c.sounding.end(); ++it)
                        if (notes[*it].pitch == m.getNoteNumber())
                        {
                            c.sounding.erase (it);
                            break;
                        }
                }

                out.addEvent (m);
            }

            // Only what moves away from rest is expression
            for (auto& n : notes)
            {
                NoteExpression e;
                e.pitch = n.pitch;
                e.start = n.start;

                for (auto& [dim, v] : rest)
                {
                    const bool bend = dim == "bend";
                    auto points = fitPoints (n.dims[dim], bend ? 0.03 : 0.008, bend ? 0.05 : 0.02);

                    if (! std::all_of (points.begin(), points.end(), [v = v] (auto& p) { return std::abs (p.second - v) < 1.0e-4; }))
                        e.dims[dim] = points;
                }

                if (! e.dims.empty())
                    expression.push_back (e);
            }
        }
    }

    std::vector<NoteExpression> readMpeNotes (te::Edit& edit, const juce::MidiMessageSequence& stream,
                                              juce::MidiMessageSequence& rest)
    {
        std::vector<NoteExpression> notes;
        readMpeTrack (edit, stream, 15, 0.0, rest, notes);
        return notes;
    }

    juce::String readMidiFile (te::Edit& edit, const juce::File& file, double start, juce::MidiMessageSequence& seq,
                               double& length, std::vector<NoteExpression>& expression)
    {
        juce::MidiFile mf;
        juce::FileInputStream in (file);

        if (! in.openedOk() || ! mf.readFrom (in))
            return "invalid midi file";

        mf.convertTimestampTicksToSeconds();

        for (int i = 0; i < mf.getNumTracks(); ++i)
            if (auto* t = mf.getTrack (i))
            {
                if (const int members = mpeMembers (*t); members > 0)
                    readMpeTrack (edit, *t, members, start, seq, expression);
                else
                    for (int j = 0; j < t->getNumEvents(); ++j)
                        seq.addEvent (t->getEventPointer (j)->message);
            }

        seq.updateMatchedPairs();
        length = seq.getEndTime();

        if (! (length > 0.0))
            return "no notes in midi file";

        return {};
    }

    te::Clip* findClipByName (te::AudioTrack& track, const juce::String& name)
    {
        for (auto* clip : track.getClips())
            if (clip->getName() == name)
                return clip;

        return nullptr;
    }

    juce::String uniqueClipName (te::AudioTrack& track, const juce::String& base)
    {
        auto stem = base;
        auto last = base.fromLastOccurrenceOf (" ", false, false);

        if (base.containsChar (' ') && last.containsOnly ("0123456789") && last.isNotEmpty())
            stem = base.upToLastOccurrenceOf (" ", false, false);

        if (findClipByName (track, stem) == nullptr)
            return stem;

        for (int n = 2;; ++n)
            if (findClipByName (track, stem + " " + juce::String (n)) == nullptr)
                return stem + " " + juce::String (n);
    }

    te::MarkerClip* findSection (te::Edit& edit, const juce::String& name)
    {
        if (auto* mt = edit.getMarkerTrack())
            for (auto* clip : mt->getClips())
                if (auto* mc = dynamic_cast<te::MarkerClip*> (clip))
                    if (mc->getName() == name)
                        return mc;

        return nullptr;
    }

    std::vector<te::MarkerClip*> sortedSections (te::Edit& edit)
    {
        std::vector<te::MarkerClip*> sections;

        if (auto* mt = edit.getMarkerTrack())
            for (auto* clip : mt->getClips())
                if (auto* mc = dynamic_cast<te::MarkerClip*> (clip))
                    sections.push_back (mc);

        std::sort (sections.begin(), sections.end(), [] (auto* a, auto* b)
                   { return a->getPosition().getStart() < b->getPosition().getStart(); });

        return sections;
    }

    namespace
    {
        const juce::Identifier bpmProp ("dawdBpm");
        const juce::Identifier timeSigProp ("dawdTimeSig");
        const juce::Identifier rampProp ("dawdRamp");

        // Seconds of a linear ramp over `beats` beats from bpm1 to
        // bpm2 — the way the engine plays it (tempo::Sequence: 4 steps
        // per beat, 1..100, each with the tempo at its start). The engine's beats
        // count in denominator values (in 3/8 eighths: 240 / (bpm * den) s
        // per beat, tracktion_Tempo.h), bpm counts quarters.
        double rampSeconds (double beats, double bpm1, double bpm2, int den)
        {
            const int n = (int) juce::jlimit (1.0, 100.0, 4.0 * beats);
            double t = 0.0;

            for (int k = 0; k < n; ++k)
                t += beats / n * 240.0 / (den * (bpm1 + (bpm2 - bpm1) * k / n));

            return t;
        }

        bool parseTimeSig (const juce::String& s, int& num, int& den)
        {
            if (! s.containsChar ('/'))
                return false;

            auto n = s.upToFirstOccurrenceOf ("/", false, false).trim();
            auto d = s.fromFirstOccurrenceOf ("/", false, false).trim();

            if (n.isEmpty() || d.isEmpty() || ! n.containsOnly ("0123456789") || ! d.containsOnly ("0123456789"))
                return false;

            num = n.getIntValue();
            den = d.getIntValue();
            return num >= 1 && num <= 32 && (den == 1 || den == 2 || den == 4 || den == 8 || den == 16 || den == 32);
        }
    }

    std::vector<SectionTempo> sectionTempos (te::Edit& edit)
    {
        std::vector<SectionTempo> out;
        SectionTempo cur;

        for (auto* sec : sortedSections (edit))
        {
            SectionTempo t = cur;
            t.bpmSet = t.sigSet = false;
            auto bpm = (double) sec->state.getProperty (bpmProp, 0.0);

            if (bpm > 0.0)
            {
                t.bpm = bpm;
                t.bpmSet = true;
            }

            int num = 4, den = 4;

            if (parseTimeSig (sec->state.getProperty (timeSigProp).toString(), num, den))
            {
                t.num = num;
                t.den = den;
                t.sigSet = true;
            }

            t.ramp = (bool) sec->state.getProperty (rampProp, false);
            out.push_back (t);
            cur = t;
        }

        for (size_t i = 0; i < out.size(); ++i)
            out[i].bpmEnd = out[i].ramp && i + 1 < out.size() ? out[i + 1].bpm : out[i].bpm;

        return out;
    }

    SectionTempo tempoBefore (te::Edit& edit, double t)
    {
        auto secs = sortedSections (edit);
        auto tempos = sectionTempos (edit);
        SectionTempo result;

        for (size_t i = 0; i < secs.size(); ++i)
            if (secs[i]->getPosition().getEnd().inSeconds() <= t + 1e-6)
                result = tempos[i];

        result.bpmSet = result.sigSet = result.ramp = false;
        result.bpmEnd = result.bpm;
        return result;
    }

    juce::String setSectionRamp (te::MarkerClip& section, const juce::var& ramp)
    {
        if (ramp.isVoid())
            return {};

        if (! ramp.isBool())
            return "ramp must be true or false";

        if ((bool) ramp)
            section.state.setProperty (rampProp, true, nullptr);
        else
            section.state.removeProperty (rampProp, nullptr);

        return {};
    }

    double sectionBars (te::Edit& edit, te::MarkerClip& section, const SectionTempo& tempo)
    {
        auto pos = section.getPosition();

        if (! tempo.ramps())
            return pos.getLength().inSeconds() / tempo.barSeconds();

        // Engine beats in denominator values: num per bar
        auto& ts = edit.tempoSequence;
        return (ts.toBeats (pos.getEnd()) - ts.toBeats (pos.getStart())).inBeats() / tempo.num;
    }

    double secondsForBars (const SectionTempo& tempo, double bars)
    {
        return tempo.ramps() ? rampSeconds (bars * tempo.num, tempo.bpm, tempo.bpmEnd, tempo.den)
                             : bars * tempo.barSeconds();
    }

    juce::String validateSectionTempo (const juce::var& bpm, const juce::var& timeSig)
    {
        if (! bpm.isVoid() && (double) bpm != 0.0 && ((double) bpm < 20.0 || (double) bpm > 300.0))
            return "bpm must be 20..300 (0 = inherit)";

        int num = 4, den = 4;

        if (! timeSig.isVoid() && timeSig.toString().isNotEmpty() && ! parseTimeSig (timeSig.toString(), num, den))
            return "timeSig must be n/d (n 1..32, d 1, 2, 4, 8, 16 or 32; empty = inherit)";

        return {};
    }

    juce::String setSectionTempo (te::MarkerClip& section, const juce::var& bpm, const juce::var& timeSig)
    {
        if (auto err = validateSectionTempo (bpm, timeSig); err.isNotEmpty())
            return err;

        if (! bpm.isVoid())
        {
            if ((double) bpm == 0.0)
                section.state.removeProperty (bpmProp, nullptr);
            else
                section.state.setProperty (bpmProp, (double) bpm, nullptr);
        }

        if (! timeSig.isVoid())
        {
            if (timeSig.toString().isEmpty())
                section.state.removeProperty (timeSigProp, nullptr);
            else
                section.state.setProperty (timeSigProp, timeSig.toString().removeCharacters (" "), nullptr);
        }

        return {};
    }

    void applySectionTempos (te::Edit& edit)
    {
        auto& ts = edit.tempoSequence;

        // Remove everything from the second entry on — without remap: clips lie in
        // seconds and stay where they are
        for (int i = ts.getNumTempos(); --i > 0;)
            ts.removeTempo (i, false);

        for (int i = ts.getNumTimeSigs(); --i > 0;)
            ts.removeTimeSig (i);

        auto secs = sortedSections (edit);
        auto tempos = sectionTempos (edit);
        SectionTempo first = tempos.empty() ? SectionTempo() : tempos.front();

        // Curve of the point at the section start: 0 = linear to the next point
        // (ramp), 1 = jump
        auto curveOf = [&] (size_t i) { return i < tempos.size() && tempos[i].ramps() ? 0.0f : 1.0f; };

        // set with remap = false: setBpm recomputes all positions in the Edit to the
        // beat position (sections, clips) — dawd keeps them in seconds
        if (auto* t0 = ts.getTempo (0))
            t0->set (t0->getStartBeat(), first.bpm, curveOf (0), false);

        if (auto* s0 = ts.getTimeSig (0))
        {
            s0->numerator = first.num;
            s0->denominator = first.den;
        }

        // Place the end point of a ramp so that it falls on the second of the
        // section start: the beat depends on the ramp, which depends on the
        // beat — adjust until the engine hits the time (the
        // engine's step count jumps with the beat: the best value counts)
        // (step in engine beats: denominator values, `den` of the ramp section)
        auto settle = [&] (te::TempoSetting& t, double target, double bpm, int den, float curve)
        {
            auto best = t.getStartBeat();
            double bestErr = HUGE_VAL;

            for (int k = 0; k < 40; ++k)
            {
                const double err = target - ts.toTime (t.getStartBeat()).inSeconds();

                if (std::abs (err) < std::abs (bestErr))
                    best = t.getStartBeat(), bestErr = err;

                if (std::abs (err) < 1.0e-7)
                    break;

                t.set (t.getStartBeat() + te::BeatDuration::fromBeats (err * bpm * den / 240.0), bpm, curve, false);
            }

            t.set (best, bpm, curve, false);
        };

        // In order: the mapping time -> beat up to the section start
        // is then already in place (later changes do not alter it)
        for (size_t i = 1; i < secs.size(); ++i)
        {
            auto& prev = tempos[i - 1];
            auto& cur = tempos[i];
            auto start = secs[i]->getPosition().getStart();
            te::TempoSetting::Ptr point;

            if (cur.bpm != prev.bpm || curveOf (i) == 0.0f)
            {
                auto beat = ts.toBeats (start);

                // After a ramp: start value from the formula of the linear
                // ramp (seconds -> quarters -> engine beats in
                // denominator values), settle makes it exact
                if (prev.ramps())
                {
                    const double secs0 = secs[i - 1]->getPosition().getStart().inSeconds();
                    const double len = start.inSeconds() - secs0;
                    beat = ts.toBeats (secs[i - 1]->getPosition().getStart())
                         + te::BeatDuration::fromBeats (len * (cur.bpm - prev.bpm) / (60.0 * std::log (cur.bpm / prev.bpm)) * prev.den / 4.0);
                }

                point = ts.insertTempo (beat, cur.bpm, curveOf (i));

                if (point != nullptr && prev.ramps())
                    settle (*point, start.inSeconds(), cur.bpm, prev.den, curveOf (i));
            }

            if (cur.num != prev.num || cur.den != prev.den)
                if (auto sig = ts.insertTimeSig (start))
                {
                    sig->numerator = cur.num;
                    sig->denominator = cur.den;

                    // A time signature change just before the end point shifts the
                    // engine's ramp a little: adjust
                    if (point != nullptr && prev.ramps())
                        settle (*point, start.inSeconds(), cur.bpm, prev.den, curveOf (i));
                }
        }

        for (auto* p : te::getAllPlugins (edit, true))
            if (auto* m = dynamic_cast<ModularPlugin*> (p))
                m->sectionsMoved();
    }

    std::vector<SongStretch> songStretches (te::Edit& edit)
    {
        std::vector<SongStretch> out;
        const auto secs = sortedSections (edit);
        const auto tempos = sectionTempos (edit);
        auto position = te::createPosition (edit.tempoSequence);
        double place = 0.0, before = 0.0;

        for (size_t i = 0; i < secs.size(); ++i)
        {
            const auto start = secs[i]->getPosition().getStart();
            position.set (start);
            const double quarters = position.getPPQTime();

            if (i == 0)
                place = quarters;
            else   // a hundredth of a bar too long is rounding, not another bar
                place += tempos[i - 1].beatsPerBar() * std::ceil ((quarters - before) / tempos[i - 1].beatsPerBar() - 0.01);

            out.push_back ({ start.inSeconds(), place - quarters });
            before = quarters;
        }

        return out;
    }

    std::vector<OffsetBeats> followTempoOffsets (te::Edit& edit)
    {
        std::vector<OffsetBeats> out;

        for (auto* track : userTracks (edit))
            for (auto* clip : track->getClips())
                if (auto* ac = dynamic_cast<te::AudioClipBase*> (clip); ac != nullptr && ac->getAutoTempo())
                    out.push_back ({ ac->itemID, ac->getPosition().getOffset().inSeconds(), ac->getOffsetInBeats().inBeats() });

        return out;
    }

    void keepOffsetBeats (te::Edit& edit, const std::vector<OffsetBeats>& before)
    {
        for (auto& o : before)
        {
            auto* ac = dynamic_cast<te::AudioClipBase*> (te::findClipForID (edit, o.id));

            if (ac == nullptr || ! ac->getAutoTempo())
                continue;

            auto pos = ac->getPosition();

            if (std::abs (pos.getOffset().inSeconds() - o.seconds) > 1.0e-9)
                continue;

            const double secs = o.beats / edit.tempoSequence.getBeatsPerSecondAt (pos.getStart());

            if (std::abs (secs - o.seconds) > 1.0e-9)
                ac->setPosition ({ pos.time, te::TimeDuration::fromSeconds (secs) });
        }
    }

    te::MarkerClip* insertSection (te::Edit& edit, const juce::String& name, double start, double end,
                                   juce::Colour colour)
    {
        edit.ensureMarkerTrack();
        auto* item = edit.getMarkerTrack()->insertNewClip (te::TrackItem::Type::marker, name,
                                                           { te::TimePosition::fromSeconds (start),
                                                             te::TimePosition::fromSeconds (end) }, nullptr);

        if (auto* mc = dynamic_cast<te::MarkerClip*> (item))
        {
            mc->setColour (colour);
            return mc;
        }

        return nullptr;
    }

    juce::String nextSectionName (te::Edit& edit)
    {
        int maxN = 0;

        for (auto* sec : sortedSections (edit))
            if (sec->getName().trim().startsWith ("Section "))
                maxN = juce::jmax (maxN,
                                   sec->getName().fromFirstOccurrenceOf ("Section ", false, false).getIntValue());

        return "Section " + juce::String (maxN + 1);
    }

    juce::Colour nextSectionColour (te::Edit& edit)
    {
        // Clearly distinct base colors (readable on a dark background)
        static const juce::Colour palette[] = {
            juce::Colour::fromString ("ff3fb950"),
            juce::Colour::fromString ("ff58a6ff"),
            juce::Colour::fromString ("ffbc8cff"),
            juce::Colour::fromString ("ffe3b341"),
            juce::Colour::fromString ("fff0883e"),
            juce::Colour::fromString ("fff85149"),
            juce::Colour::fromString ("ff39c5cf"),
            juce::Colour::fromString ("ffdb61a2"),
        };
        constexpr int num = (int) std::size (palette);
        auto sections = sortedSections (edit);

        for (auto& c : palette)
        {
            bool used = false;

            for (auto* sec : sections)
                if (sec->getColour() == c)
                    { used = true; break; }

            if (! used)
                return c;
        }

        return palette[sections.size() % num];
    }

    juce::var autoSection (te::Edit& edit)
    {
        auto secs = sortedSections (edit);

        if (secs.empty())
            return {};

        const double lastEnd = secs.back()->getPosition().getEnd().inSeconds();
        double materialEnd = 0.0;

        for (auto* track : userTracks (edit))
            for (auto* clip : track->getClips())
                materialEnd = juce::jmax (materialEnd, clip->getPosition().getEnd().inSeconds());

        if (materialEnd <= lastEnd + 0.001)
            return {};

        const auto tempo = tempoBefore (edit, lastEnd);
        const int bars = juce::jmax (1, (int) std::ceil ((materialEnd - lastEnd) / tempo.barSeconds() - 1.0e-6));
        const double end = lastEnd + bars * tempo.barSeconds();
        const auto name = nextSectionName (edit);

        auto* sec = insertSection (edit, name, lastEnd, end, nextSectionColour (edit));

        if (sec == nullptr)
            return {};

        sec->state.setProperty (autoSectionProp, true, nullptr);
        applySectionTempos (edit);

        auto o = new juce::DynamicObject();
        o->setProperty ("name", name);
        o->setProperty ("start", lastEnd);
        o->setProperty ("end", end);
        o->setProperty ("bars", bars);
        return juce::var (o);
    }

    const juce::Identifier autoSectionProp ("dawdAutoSection");

    juce::var retractAutoSection (te::Edit& edit, const juce::StringArray& names)
    {
        auto secs = sortedSections (edit);

        if (secs.size() < 2)
            return {};

        auto* last = secs.back();

        if (! (bool) last->state.getProperty (autoSectionProp, false) || ! names.contains (last->getName()))
            return {};

        const double start = last->getPosition().getStart().inSeconds();
        const double end = last->getPosition().getEnd().inSeconds();
        double materialEnd = 0.0;

        for (auto* track : userTracks (edit))
            for (auto* clip : track->getClips())
                materialEnd = juce::jmax (materialEnd, clip->getPosition().getEnd().inSeconds());

        auto o = new juce::DynamicObject();
        o->setProperty ("name", last->getName());

        if (materialEnd <= start + 0.001)
        {
            last->removeFromParent();
            applySectionTempos (edit);
            o->setProperty ("removed", true);
            return juce::var (o);
        }

        const auto tempo = tempoBefore (edit, start);
        const int bars = juce::jmax (1, (int) std::ceil ((materialEnd - start) / tempo.barSeconds() - 1.0e-6));
        const double newEnd = start + bars * tempo.barSeconds();

        if (newEnd >= end - 0.001)
            return {};

        last->setEnd (te::TimePosition::fromSeconds (newEnd), true);
        applySectionTempos (edit);
        o->setProperty ("end", newEnd);
        o->setProperty ("bars", bars);
        return juce::var (o);
    }

    namespace
    {
        const juce::Identifier markersType ("DAWDMARKERS"), markerType ("MARKER"), timeProp ("time");

        // Markers follow the section ops like clips (recommendation,
        // 2026-10-25); false = they stay at their song time
        constexpr bool markersFollowTime = true;
        constexpr double edgeTolMarkers = 0.001;

        juce::ValueTree markerList (te::Edit& edit, bool create)
        {
            return create ? edit.state.getOrCreateChildWithName (markersType, nullptr)
                          : edit.state.getChildWithName (markersType);
        }
    }

    std::vector<Marker> sortedMarkers (te::Edit& edit)
    {
        std::vector<Marker> out;

        for (auto m : markerList (edit, false))
            if (m.hasType (markerType))
                out.push_back ({ m.getProperty (te::IDs::name).toString(), (double) m.getProperty (timeProp, 0.0) });

        std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.time < b.time; });
        return out;
    }

    juce::ValueTree findMarker (te::Edit& edit, const juce::String& name)
    {
        for (auto m : markerList (edit, false))
            if (m.hasType (markerType) && m.getProperty (te::IDs::name).toString() == name)
                return m;

        return {};
    }

    void setMarker (juce::ValueTree& marker, const juce::String& name, double time)
    {
        marker.setProperty (te::IDs::name, name, nullptr);
        marker.setProperty (timeProp, std::round (juce::jmax (0.0, time) * 1.0e6) / 1.0e6, nullptr);
    }

    void addMarker (te::Edit& edit, const juce::String& name, double time)
    {
        juce::ValueTree m (markerType);
        setMarker (m, name, time);
        markerList (edit, true).appendChild (m, nullptr);
    }

    void removeMarker (te::Edit& edit, const juce::String& name)
    {
        if (auto m = findMarker (edit, name); m.isValid())
            m.getParent().removeChild (m, nullptr);
    }

    juce::var describeMarker (te::Edit& edit, const Marker& m)
    {
        juce::String section;

        for (auto* sec : sortedSections (edit))
            if (sec->getPosition().getStart().inSeconds() <= m.time + edgeTolMarkers)
                section = sec->getName();

        auto bb = edit.tempoSequence.toBarsAndBeats (te::TimePosition::fromSeconds (m.time));
        auto o = new juce::DynamicObject();
        o->setProperty ("name", m.name);
        o->setProperty ("time", m.time);
        o->setProperty ("section", section);
        o->setProperty ("bar", bb.bars + 1);
        o->setProperty ("beat", std::round ((bb.beats.inBeats() + 1.0) * 1000.0) / 1000.0);
        return juce::var (o);
    }

    juce::String nextMarkerName (te::Edit& edit)
    {
        int maxN = 0;

        for (auto& m : sortedMarkers (edit))
            if (m.name.startsWith ("Marker "))
                maxN = juce::jmax (maxN, m.name.fromFirstOccurrenceOf ("Marker ", false, false).getIntValue());

        return "Marker " + juce::String (maxN + 1);
    }

    // ---- Song version (2026-12-23): which state of the song this is ----

    static const juce::Identifier songVersionProp ("dawdSongVersion");

    juce::String songVersionOf (te::Edit& edit)   { return edit.state.getProperty (songVersionProp).toString(); }

    void renewSongVersion (te::Edit& edit)
    {
        edit.state.setProperty (songVersionProp, juce::Uuid().toString().substring (0, 12), nullptr);
    }

    // ---- Song marks (2026-12-11): time range + tracks + note in the edit ----

    namespace
    {
        const juce::Identifier songMarksType ("DAWDSONGMARKS"), songMarkType ("SONGMARK"), nextProp ("next"),
                               startProp ("start"), endProp ("end"), tracksProp ("tracks"), noteProp ("note"),
                               kindProp ("kind"), createdProp ("created");

        juce::ValueTree songMarkList (te::Edit& edit, bool create)
        {
            return create ? edit.state.getOrCreateChildWithName (songMarksType, nullptr)
                          : edit.state.getChildWithName (songMarksType);
        }

        double roundUs (double t) { return std::round (juce::jmax (0.0, t) * 1.0e6) / 1.0e6; }

        void setSongMarkRange (juce::ValueTree& m, double start, double end)
        {
            m.setProperty (startProp, roundUs (start), nullptr);
            m.setProperty (endProp, roundUs (end), nullptr);
        }
    }

    SongMark songMarkOf (const juce::ValueTree& m)
    {
        SongMark s;
        s.id = m.getProperty (te::IDs::id).toString();
        s.start = (double) m.getProperty (startProp, 0.0);
        s.end = (double) m.getProperty (endProp, 0.0);

        const auto tracks = juce::JSON::parse (m.getProperty (tracksProp, "[]").toString());

        if (auto* a = tracks.getArray())
            for (auto& t : *a)
                s.tracks.add (t.toString());

        s.note = m.getProperty (noteProp).toString();
        s.kind = m.getProperty (kindProp, "note").toString();
        s.created = m.getProperty (createdProp).toString();
        return s;
    }

    std::vector<SongMark> sortedSongMarks (te::Edit& edit)
    {
        std::vector<SongMark> out;

        for (auto m : songMarkList (edit, false))
            if (m.hasType (songMarkType))
                out.push_back (songMarkOf (m));

        std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.start < b.start; });
        return out;
    }

    juce::ValueTree findSongMark (te::Edit& edit, const juce::String& id)
    {
        for (auto m : songMarkList (edit, false))
            if (m.hasType (songMarkType) && m.getProperty (te::IDs::id).toString() == id)
                return m;

        return {};
    }

    void setSongMark (juce::ValueTree& m, const SongMark& s)
    {
        setSongMarkRange (m, s.start, s.end);
        juce::Array<juce::var> tracks;

        for (auto& t : s.tracks)
            tracks.add (t);

        m.setProperty (tracksProp, juce::JSON::toString (juce::var (tracks), true), nullptr);
        m.setProperty (noteProp, s.note, nullptr);
        m.setProperty (kindProp, s.kind, nullptr);
        m.setProperty (createdProp, s.created, nullptr);
    }

    juce::String addSongMark (te::Edit& edit, const SongMark& s)
    {
        auto list = songMarkList (edit, true);
        const int n = juce::jmax (1, (int) list.getProperty (nextProp, 1));
        const auto id = "sm" + juce::String (n);
        list.setProperty (nextProp, n + 1, nullptr);

        juce::ValueTree m (songMarkType);
        m.setProperty (te::IDs::id, id, nullptr);
        setSongMark (m, s);
        list.appendChild (m, nullptr);
        return id;
    }

    void removeSongMark (te::Edit& edit, const juce::String& id)
    {
        if (auto m = findSongMark (edit, id); m.isValid())
            m.getParent().removeChild (m, nullptr);
    }

    void renameSongMarkTrack (te::Edit& edit, const juce::String& from, const juce::String& to)
    {
        for (auto m : songMarkList (edit, false))
            if (m.hasType (songMarkType))
            {
                auto s = songMarkOf (m);

                if (const int i = s.tracks.indexOf (from); i >= 0)
                {
                    s.tracks.set (i, to);
                    setSongMark (m, s);
                }
            }
    }

    void removeSongMarkTrack (te::Edit& edit, const juce::String& name)
    {
        for (auto m : songMarkList (edit, false))
            if (m.hasType (songMarkType))
            {
                auto s = songMarkOf (m);

                if (s.tracks.contains (name))
                {
                    s.tracks.removeString (name);
                    setSongMark (m, s);
                }
            }
    }

    juce::var describeSongMark (te::Edit& edit, const SongMark& s)
    {
        juce::Array<juce::var> sections;

        for (auto* sec : sortedSections (edit))
        {
            auto p = sec->getPosition();

            if (p.getStart().inSeconds() < s.end - edgeTolMarkers && p.getEnd().inSeconds() > s.start + edgeTolMarkers)
                sections.add (sec->getName());
        }

        // (a hair later: an edge on a bar line counts as that bar, not as the
        // last beat of the one before)
        auto bb = edit.tempoSequence.toBarsAndBeats (te::TimePosition::fromSeconds (s.start + 1.0e-4));
        auto be = edit.tempoSequence.toBarsAndBeats (te::TimePosition::fromSeconds (s.end + 1.0e-4));
        juce::Array<juce::var> tracks;

        for (auto& t : s.tracks)
            tracks.add (t);

        auto o = new juce::DynamicObject();
        o->setProperty ("id", s.id);
        o->setProperty ("start", s.start);
        o->setProperty ("end", s.end);
        o->setProperty ("length", std::round ((s.end - s.start) * 1.0e6) / 1.0e6);
        o->setProperty ("tracks", tracks);
        o->setProperty ("note", s.note);
        o->setProperty ("kind", s.kind);
        o->setProperty ("sections", sections);
        o->setProperty ("bar", bb.bars + 1);
        o->setProperty ("beat", std::floor ((bb.beats.inBeats() + 1.0) * 1000.0) / 1000.0);
        o->setProperty ("endBar", be.bars + 1);
        o->setProperty ("endBeat", std::floor ((be.beats.inBeats() + 1.0) * 1000.0) / 1000.0);

        if (s.created.isNotEmpty())
            o->setProperty ("created", s.created);

        return juce::var (o);
    }

    // ---- Subsections (2026-12-20): named ranges inside a section, up to 3 levels ----

    namespace
    {
        const juce::Identifier subsectionsType ("DAWDSUBSECTIONS"), subsectionType ("SUBSECTION");

        juce::ValueTree subsectionList (te::Edit& edit, bool create)
        {
            return create ? edit.state.getOrCreateChildWithName (subsectionsType, nullptr)
                          : edit.state.getChildWithName (subsectionsType);
        }
    }

    std::vector<Subsection> sortedSubsections (te::Edit& edit)
    {
        struct Item { Subsection s; int order; };
        std::vector<Item> items;
        int order = 0;

        for (auto m : subsectionList (edit, false))
            if (m.hasType (subsectionType))
            {
                Subsection s;
                s.name = m.getProperty (te::IDs::name).toString();
                s.start = (double) m.getProperty (startProp, 0.0);
                s.end = (double) m.getProperty (endProp, 0.0);
                items.push_back ({ s, order++ });
            }

        // By start, the longer (outer) one first, equal ranges: the older one outer
        std::sort (items.begin(), items.end(), [] (auto& a, auto& b)
        {
            if (std::abs (a.s.start - b.s.start) > edgeTolMarkers) return a.s.start < b.s.start;
            if (std::abs (a.s.end - b.s.end) > edgeTolMarkers) return a.s.end > b.s.end;
            return a.order < b.order;
        });

        // Containment by a stack of the open outer ones
        std::vector<Subsection> out;
        std::vector<size_t> open;

        for (auto& it : items)
        {
            auto s = it.s;

            while (! open.empty() && ! (s.start >= out[open.back()].start - edgeTolMarkers && s.end <= out[open.back()].end + edgeTolMarkers))
                open.pop_back();

            s.level = (int) open.size() + 1;
            s.parent = open.empty() ? juce::String() : out[open.back()].name;

            for (auto* sec : sortedSections (edit))
                if (sec->getPosition().getStart().inSeconds() <= s.start + edgeTolMarkers
                    && sec->getPosition().getEnd().inSeconds() > s.start + edgeTolMarkers)
                    s.section = sec->getName();

            out.push_back (s);
            open.push_back (out.size() - 1);
        }

        return out;
    }

    juce::ValueTree findSubsection (te::Edit& edit, const juce::String& name)
    {
        for (auto m : subsectionList (edit, false))
            if (m.hasType (subsectionType) && m.getProperty (te::IDs::name).toString() == name)
                return m;

        return {};
    }

    void setSubsection (juce::ValueTree& m, const juce::String& name, double start, double end)
    {
        m.setProperty (te::IDs::name, name, nullptr);
        setSongMarkRange (m, start, end);
    }

    void addSubsection (te::Edit& edit, const juce::String& name, double start, double end)
    {
        juce::ValueTree m (subsectionType);
        setSubsection (m, name, start, end);
        subsectionList (edit, true).appendChild (m, nullptr);
    }

    void removeSubsection (te::Edit& edit, const juce::String& name)
    {
        if (auto m = findSubsection (edit, name); m.isValid())
            m.getParent().removeChild (m, nullptr);
    }

    juce::var describeSubsection (te::Edit& edit, const Subsection& s)
    {
        auto bb = edit.tempoSequence.toBarsAndBeats (te::TimePosition::fromSeconds (s.start + 1.0e-4));
        auto be = edit.tempoSequence.toBarsAndBeats (te::TimePosition::fromSeconds (s.end + 1.0e-4));

        auto o = new juce::DynamicObject();
        o->setProperty ("name", s.name);
        o->setProperty ("start", s.start);
        o->setProperty ("end", s.end);
        o->setProperty ("length", std::round ((s.end - s.start) * 1.0e6) / 1.0e6);
        o->setProperty ("level", s.level);
        o->setProperty ("parent", s.parent);
        o->setProperty ("section", s.section);
        o->setProperty ("bar", bb.bars + 1);
        o->setProperty ("beat", std::floor ((bb.beats.inBeats() + 1.0) * 1000.0) / 1000.0);
        o->setProperty ("endBar", be.bars + 1);
        o->setProperty ("endBeat", std::floor ((be.beats.inBeats() + 1.0) * 1000.0) / 1000.0);
        return juce::var (o);
    }

    bool namedRange (te::Edit& edit, const juce::String& name, double& start, double& end)
    {
        if (auto* sec = findSection (edit, name))
        {
            start = sec->getPosition().getStart().inSeconds();
            end = sec->getPosition().getEnd().inSeconds();
            return true;
        }

        if (auto m = findSubsection (edit, name); m.isValid())
        {
            start = (double) m.getProperty (startProp, 0.0);
            end = (double) m.getProperty (endProp, 0.0);
            return true;
        }

        return false;
    }

    namespace
    {
        constexpr double edgeTol = 0.001;   // clip/section boundaries (like sectionAt)

        // Ranges with start/end (song marks, subsections) before removeTime
        // of [start, end): inside = gone, over an edge trimmed to it —
        // shiftItemsFrom then moves or shortens the rest
        void trimRangesForRemoval (juce::ValueTree list, double start, double end)
        {
            for (int i = list.getNumChildren(); --i >= 0;)
            {
                auto m = list.getChild (i);
                const auto s = (double) m.getProperty (startProp, 0.0), e = (double) m.getProperty (endProp, 0.0);

                if (e <= start + edgeTol || s >= end - edgeTol)
                    continue;

                if (s >= start - edgeTol && e <= end + edgeTol)
                    list.removeChild (i, nullptr);
                else if (s < start - edgeTol)
                {
                    if (e <= end + edgeTol)
                        setSongMarkRange (m, s, start);   // its end lies in the range
                }
                else
                {
                    setSongMarkRange (m, start, e);       // its start lies in the range
                }
            }
        }

        // Move markers from t on by delta (time helpers, markersFollowTime);
        // song marks that start from t on move, one that reaches over t
        // grows or shrinks at its end (removeTime trims them before)
        void shiftMarkersFrom (te::Edit& edit, double t, double delta)
        {
            if (! markersFollowTime)
                return;

            for (auto m : markerList (edit, false))
                if (auto time = (double) m.getProperty (timeProp, 0.0); time >= t - edgeTol)
                    setMarker (m, m.getProperty (te::IDs::name).toString(), time + delta);

            for (auto list : { songMarkList (edit, false), subsectionList (edit, false) })
                for (auto m : list)
                {
                    const auto s = (double) m.getProperty (startProp, 0.0), e = (double) m.getProperty (endProp, 0.0);

                    if (s >= t - edgeTol)
                        setSongMarkRange (m, s + delta, e + delta);
                    else if (e > t + edgeTol)
                        setSongMarkRange (m, s, e + delta);
                }
        }

        // Move clips and sections that start from t on by delta —
        // preserveSync=false: the clip keeps playing the same spot of the
        // source, keepLength=true
        void shiftItemsFrom (te::Edit& edit, double t, double delta)
        {
            auto shift = [t, delta] (te::Clip* c)
            {
                if (c->getPosition().getStart().inSeconds() >= t - edgeTol)
                    c->setStart (c->getPosition().getStart() + te::TimeDuration::fromSeconds (delta), false, true);
            };

            if (auto* mt = edit.getMarkerTrack())
                for (auto* clip : mt->getClips())
                    shift (clip);

            for (auto* track : clipTracks (edit))
                for (auto* clip : track->getClips())
                    shift (clip);

            shiftMarkersFrom (edit, t, delta);
        }

        // Clear away notes that the clip only hides (outside its bounds)
        // — each piece has only what sounds in it
        void dropHiddenNotes (te::Clip& clip)
        {
            if (auto* mc = dynamic_cast<te::MidiClip*> (&clip))
            {
                auto p = mc->getPosition();
                juce::Array<te::MidiNote*> hidden;

                for (auto* n : mc->getSequence().getNotes())
                {
                    auto s = n->getEditTimeRange (*mc).getStart().inSeconds();

                    if (s < p.getStart().inSeconds() - 0.0005 || s >= p.getEnd().inSeconds() - 0.0005)
                        hidden.add (n);
                }

                for (auto* n : hidden)
                    mc->getSequence().removeNote (*n, nullptr);
            }
        }

        // Trim the clip to [from, to), the material stays at its
        // song time (preserveSync: the offset grows, never below 0)
        void cutClipTo (te::Clip& clip, double from, double to)
        {
            if (clip.getPosition().getStart().inSeconds() < from - edgeTol)
                clip.setStart (te::TimePosition::fromSeconds (from), true, false);

            if (clip.getPosition().getEnd().inSeconds() > to + edgeTol)
                clip.setEnd (te::TimePosition::fromSeconds (to), true);

            unlinkClip (clip);   // a piece no longer has the whole content (ClipAlias.h)

            dropHiddenNotes (clip);
        }

        // Relay automation piece by piece: each piece [from, to) of the old
        // time lands shifted by delta (pieces may overlap in the old
        // time — a copy). At the piece boundaries one point each holds the
        // value of the old curve, so the shape stays in each piece;
        // boundary points that change nothing are dropped again (an
        // untouched curve keeps exactly its points).
        struct Piece { double from, to, delta; };

        void remapAutomation (te::Edit& edit, const std::vector<Piece>& pieces)
        {
            struct Pt { double time; float value, curve; bool added; int order; };

            for (auto* prm : edit.getAllAutomatableParams (true))
            {
                auto& curve = prm->getCurve();
                const int n = curve.getNumPoints();

                // Curves of clip plugins move with their clip (syncClipChains)
                if (n == 0 || (prm->getPlugin() != nullptr && isClipPlugin (*prm->getPlugin())))
                    continue;

                std::vector<Pt> src;

                for (int i = 0; i < n; ++i)
                    src.push_back ({ curve.getPointTime (i).inSeconds(), curve.getPointValue (i), curve.getPointCurve (i), false, 1 });

                const double eps = 1.0e-9;

                // Value inside the segment a..a+1 (a bezier segment: the engine's curve)
                auto lerp = [&] (size_t a, double t)
                {
                    auto& p = src[a];
                    auto& q = src[a + 1];

                    if (q.time - p.time >= eps && p.curve != 0.0f)
                        return curve.getValueAt (te::TimePosition::fromSeconds (t), p.value);

                    return q.time - p.time < eps ? q.value
                                                 : (float) (p.value + (q.value - p.value) * (t - p.time) / (q.time - p.time));
                };

                // Value just before t (at a jump: the left one)
                auto leftValue = [&] (double t)
                {
                    size_t i = 0;

                    while (i < src.size() && src[i].time < t - eps)
                        ++i;

                    if (i == 0) return src.front().value;
                    if (i == src.size()) return src.back().value;
                    if (src[i].time <= t + eps) return src[i].value;
                    return lerp (i - 1, t);
                };

                // Value from t on (at a jump: the right one)
                auto rightValue = [&] (double t)
                {
                    int j = (int) src.size() - 1;

                    while (j >= 0 && src[(size_t) j].time > t + eps)
                        --j;

                    if (j < 0) return src.front().value;
                    if (j == (int) src.size() - 1) return src.back().value;
                    if (src[(size_t) j].time >= t - eps) return src[(size_t) j].value;
                    return lerp ((size_t) j, t);
                };

                std::vector<Pt> out;

                for (auto& pc : pieces)
                {
                    if (pc.to <= pc.from + eps)
                        continue;

                    out.push_back ({ pc.from + pc.delta, rightValue (pc.from), 0.0f, true, 1 });

                    for (auto& p : src)
                        if (p.time >= pc.from - 1.0e-6 && p.time < pc.to - 1.0e-6)
                            out.push_back ({ p.time + pc.delta, p.value, p.curve, false, 1 });

                    if (std::isfinite (pc.to))
                        out.push_back ({ pc.to + pc.delta, leftValue (pc.to), 0.0f, true, 0 });
                }

                // A piece ends before the next one starts at the same place
                std::stable_sort (out.begin(), out.end(), [eps] (const Pt& a, const Pt& b)
                                  { return a.time < b.time - eps || (std::abs (a.time - b.time) <= eps && a.order < b.order); });

                auto same = [eps] (const Pt& a, const Pt& b)
                {
                    return std::abs (a.time - b.time) <= eps && std::abs (a.value - b.value) <= 1.0e-6f;
                };

                for (bool changed = true; changed;)
                {
                    changed = false;

                    for (size_t i = 0; i < out.size(); ++i)
                    {
                        if (! out[i].added)
                            continue;

                        const bool hasPrev = i > 0, hasNext = i + 1 < out.size();
                        auto& p = out[i];
                        bool drop = (hasPrev && same (out[i - 1], p)) || (hasNext && same (out[i + 1], p))
                                 || (! hasPrev && hasNext && std::abs (out[i + 1].value - p.value) <= 1.0e-6f)
                                 || (hasPrev && ! hasNext && std::abs (out[i - 1].value - p.value) <= 1.0e-6f);

                        if (! drop && hasPrev && hasNext)
                        {
                            auto& a = out[i - 1];
                            auto& b = out[i + 1];

                            if (p.time - a.time > eps && b.time - p.time > eps && a.curve == 0.0f
                                && std::abs (a.value + (b.value - a.value) * (p.time - a.time) / (b.time - a.time) - p.value) <= 1.0e-5f)
                                drop = true;
                        }

                        if (drop)
                        {
                            out.erase (out.begin() + (long) i);
                            changed = true;
                            break;
                        }
                    }
                }

                bool unchanged = out.size() == src.size();

                for (size_t i = 0; unchanged && i < out.size(); ++i)
                    unchanged = std::abs (out[i].time - src[i].time) <= eps && out[i].value == src[i].value;

                if (unchanged)
                    continue;

                curve.clear (nullptr);

                for (auto& p : out)
                    curve.addPoint (te::TimePosition::fromSeconds (juce::jmax (0.0, p.time)), p.value, p.curve, nullptr);
            }
        }
    }

    juce::String fadeCurveName (te::AudioFadeCurve::Type t)
    {
        switch (t)
        {
            case te::AudioFadeCurve::convex:  return "convex";
            case te::AudioFadeCurve::concave: return "concave";
            case te::AudioFadeCurve::sCurve:  return "sCurve";
            default:                          return "linear";
        }
    }

    namespace
    {
        const juce::Identifier autoCurveProp ("dawdAutoCurve");
    }

    bool isFadeCurveAuto (const te::AudioClipBase& ac)
    {
        return (bool) ac.state.getProperty (autoCurveProp, false);
    }

    // Explicitly stored as false: setClip sets a curve equal to
    // the engine default (linear) without a property in the Edit
    void setFadeCurveAuto (te::AudioClipBase& ac, bool on)
    {
        ac.state.setProperty (autoCurveProp, on, nullptr);
    }

    const juce::Identifier warpTreeId ("DAWDWARP");

    namespace
    {
        // Warp points (source, warp) of a warped clip: user markers
        // from DAWDWARP, plus the anchors at the file start and end
        std::vector<std::pair<double, double>> warpPoints (const te::AudioClipBase& ac)
        {
            std::vector<std::pair<double, double>> out;
            auto warp = ac.state.getChildWithName (warpTreeId);
            auto len = (double) warp.getProperty ("length", 0.0);

            for (auto m : warp)
                out.push_back ({ (double) m.getProperty ("source", 0.0), (double) m.getProperty ("warp", 0.0) });

            if (out.empty() || out.front().first > 1.0e-6)
                out.insert (out.begin(), { 0.0, 0.0 });

            if (out.back().first < len - 1.0e-6)
                out.push_back ({ len, len });

            return out;
        }

        // Linear between the points (a -> b), slope 1 outside
        double mapPoints (const std::vector<std::pair<double, double>>& pts, double x, bool sourceToWarp)
        {
            auto from = [&] (size_t i) { return sourceToWarp ? pts[i].first : pts[i].second; };
            auto to = [&] (size_t i) { return sourceToWarp ? pts[i].second : pts[i].first; };

            if (pts.empty())
                return x;

            if (x <= from (0))
                return to (0) + (x - from (0));

            for (size_t i = 1; i < pts.size(); ++i)
                if (x <= from (i))
                {
                    auto span = from (i) - from (i - 1);
                    return span <= 0.0 ? to (i) : to (i - 1) + (x - from (i - 1)) / span * (to (i) - to (i - 1));
                }

            return to (pts.size() - 1) + (x - from (pts.size() - 1));
        }

        double fileBpmOf (te::AudioClipBase& ac)
        {
            return ac.getLoopInfo().getBpm (te::AudioFile (ac.edit.engine, ac.getOriginalFile()).getInfo());
        }
    }

    bool isWarped (const te::AudioClipBase& ac)
    {
        return ac.state.getChildWithName (warpTreeId).isValid();
    }

    juce::File unwarpedFile (const te::AudioClipBase& ac)
    {
        // Real-time warp: the clip plays the original file itself (its reference
        // follows a moved project folder, source does not)
        auto warp = ac.state.getChildWithName (warpTreeId);
        return warp.isValid() && ! (bool) warp.getProperty ("realtime", false) ? juce::File (warp.getProperty ("source", {}).toString())
                                                                               : ac.getOriginalFile();
    }

    std::vector<std::pair<te::TimePosition, te::TimePosition>> realtimeWarpPoints (const te::AudioClipBase& ac)
    {
        std::vector<std::pair<te::TimePosition, te::TimePosition>> out;
        auto warp = ac.state.getChildWithName (warpTreeId);

        if (! warp.isValid() || ! (bool) warp.getProperty ("realtime", false))
            return out;

        for (auto m : warp)
            out.push_back ({ te::TimePosition::fromSeconds ((double) m.getProperty ("source", 0.0)),
                             te::TimePosition::fromSeconds ((double) m.getProperty ("warp", 0.0)) });

        return out;
    }

    void playWarpSources (te::Edit& edit)
    {
        for (auto* track : clipTracks (edit))
            for (auto* c : track->getClips())
                if (auto* ac = dynamic_cast<te::AudioClipBase*> (c))
                    if (auto warp = ac->state.getChildWithName (warpTreeId); warp.isValid() && ! (bool) warp.getProperty ("realtime", false))
                    {
                        // Same length as the rendered file: LoopInfo,
                        // offset and loop still apply
                        juce::File source (warp.getProperty ("source", {}).toString());
                        ac->getSourceFileReference().setToFile (source, te::SourceFileReference::PathStyle::chooseBest, true);
                        warp.setProperty ("realtime", true, nullptr);
                    }
    }

    void renderReversedCopies (te::Edit& edit)
    {
        for (auto* track : clipTracks (edit))
            for (auto* c : track->getClips())
                if (auto* ac = dynamic_cast<te::AudioClipBase*> (c))
                    if (ac->getIsReversed() && ! ac->canUseProxy())
                        ac->updateSourceFile();
    }

    double warpToSource (const te::AudioClipBase& ac, double warpSeconds)
    {
        return isWarped (ac) ? mapPoints (warpPoints (ac), warpSeconds, false) : warpSeconds;
    }

    double sourceToWarp (const te::AudioClipBase& ac, double sourceSeconds)
    {
        return isWarped (ac) ? mapPoints (warpPoints (ac), sourceSeconds, true) : sourceSeconds;
    }

    double clipSourceTime (te::AudioClipBase& ac, double t)
    {
        auto& edit = ac.edit;
        auto pos = ac.getPosition();

        if (! ac.getAutoTempo())
        {
            // Engine (time path): file position (offset + t) * speed, in the loop
            // from its start modulo its length (the length times speed)
            auto x = (pos.getOffset().inSeconds() + t) * ac.getSpeedRatio();

            if (ac.isLooping() && ac.getLoopLength().inSeconds() > 0.0)
            {
                auto len = ac.getLoopLength().inSeconds() * ac.getSpeedRatio();
                x = ac.getLoopStart().inSeconds() + std::fmod (juce::jmax (0.0, x), len);
            }

            return x;
        }

        // Beat path: beats of the material (song beats from the clip start plus
        // offset), in the loop modulo, then seconds at the tempo of the file
        auto beat = ac.getOffsetInBeats().inBeats() + secondsToBeats (edit, pos.getStart().inSeconds(), t);

        if (ac.isLooping() && ac.getLoopLengthBeats().inBeats() > 0.0)
            beat = ac.getLoopStartBeats().inBeats() + std::fmod (juce::jmax (0.0, beat), ac.getLoopLengthBeats().inBeats());

        auto bpm = fileBpmOf (ac);
        return warpToSource (ac, bpm > 0.0 ? beat * 60.0 / bpm : 0.0);
    }

    juce::String clipContentId (te::Clip& clip)
    {
        juce::uint64 h = 14695981039346656037ull;   // FNV-1a
        auto add = [&h] (juce::int64 v)
        {
            for (int i = 0; i < 8; ++i)
                h = (h ^ (juce::uint64) ((v >> (8 * i)) & 0xff)) * 1099511628211ull;
        };
        auto real = [&add] (double v) { add ((juce::int64) std::llround (v * 1.0e5)); };   // without the noise of a move or a reload

        const auto pos = clip.getPosition();
        const auto start = pos.getStart().inSeconds(), len = pos.getLength().inSeconds();
        constexpr int steps = 16;
        real (len);

        if (auto* mc = dynamic_cast<te::MidiClip*> (&clip))
        {
            // Notes in beats and the tempo under the clip: together their seconds
            for (int i = 1; i <= steps; ++i)
                real (secondsToBeats (clip.edit, start, len * i / steps));

            real ((mc->getContentStartBeat() - clip.edit.tempoSequence.toBeats (pos.getStart())).inBeats() - mc->getLoopStartBeats().inBeats());

            for (auto* n : mc->getSequence().getNotes())
            {
                add (n->getNoteNumber());
                real (n->getStartBeat().inBeats());
                real (n->getLengthBeats().inBeats());
                add (n->getVelocity());

                for (auto child : n->state)   // bend, pressure, slide
                {
                    add (child.getType().toString().hashCode64());
                    real (child[te::IDs::b]);
                    real (child[te::IDs::v]);
                }
            }

            for (auto* e : mc->getSequence().getControllerEvents())
            {
                add (e->getType());
                add (e->getControllerValue());
                add (e->getMetadata());
                real (e->getBeatPosition().inBeats());
            }
        }
        else if (auto* ac = dynamic_cast<te::AudioClipBase*> (&clip))
        {
            const auto file = unwarpedFile (*ac);
            add (file.getFullPathName().hashCode64());
            add (file.getLastModificationTime().toMilliseconds());
            add (ac->getIsReversed() ? 1 : 0);

            // Which second of the file plays where: tempo, speed, offset; between
            // the steps it only bends at a loop end or a warp marker
            for (int i = 0; i <= steps; ++i)
                real (clipSourceTime (*ac, len * i / steps));

            if (ac->isLooping())
            {
                real (ac->getLoopStart().inSeconds());
                real (ac->getLoopLength().inSeconds());
                real (ac->getLoopStartBeats().inBeats());
                real (ac->getLoopLengthBeats().inBeats());
            }

            if (isWarped (*ac))
                for (auto& [source, warp] : warpPoints (*ac))
                {
                    real (source);
                    real (warp);
                }
        }

        return juce::String::toHexString ((juce::int64) h);
    }

    juce::Array<juce::var> warpMarkersOf (te::AudioClipBase& ac)
    {
        juce::Array<juce::var> out;

        if (! isWarped (ac))
            return out;

        auto bpm = fileBpmOf (ac);
        auto start = ac.getPosition().getStart().inSeconds();
        auto offsetBeats = ac.getOffsetInBeats().inBeats();
        auto r3 = [] (double v) { return std::round (v * 1000.0) / 1000.0; };

        for (auto m : ac.state.getChildWithName (warpTreeId))
        {
            auto beat = (double) m.getProperty ("warp", 0.0) * bpm / 60.0 - offsetBeats;
            out.add (juce::var (new juce::DynamicObject()));
            auto* o = out.getReference (out.size() - 1).getDynamicObject();
            o->setProperty ("source", r3 ((double) m.getProperty ("source", 0.0)));
            o->setProperty ("beat", r3 (beat));
            // before the clip start (material before the edge): tempo at the start
            auto bps = ac.edit.tempoSequence.getBeatsPerSecondAt (te::TimePosition::fromSeconds (start));
            o->setProperty ("time", r3 (beat >= 0.0 ? beatsToSeconds (ac.edit, start, beat) : beat / bps));
        }

        return out;
    }

    juce::var clipLoopOf (te::AudioClipBase& ac)
    {
        if (! ac.isLooping())
            return {};

        auto r3 = [] (double v) { return std::round (v * 1000.0) / 1000.0; };
        auto pos = ac.getPosition();
        auto start = pos.getStart().inSeconds();
        auto length = pos.getLength().inSeconds();
        auto* o = new juce::DynamicObject();
        juce::Array<juce::var> restarts;

        if (ac.getAutoTempo())
        {
            auto bpm = fileBpmOf (ac);
            auto ls = ac.getLoopStartBeats().inBeats();
            auto ll = ac.getLoopLengthBeats().inBeats();
            auto off = ac.getOffsetInBeats().inBeats();
            auto toSource = [&] (double beat) { return warpToSource (ac, bpm > 0.0 ? beat * 60.0 / bpm : 0.0); };
            o->setProperty ("start", r3 (toSource (ls)));
            o->setProperty ("length", r3 (toSource (ls + ll) - toSource (ls)));
            o->setProperty ("offset", r3 (toSource (ls + off) - toSource (ls)));
            o->setProperty ("startBeat", r3 (ls));
            o->setProperty ("lengthBeats", r3 (ll));
            o->setProperty ("offsetBeats", r3 (off));

            for (auto b = ll - std::fmod (off, ll); ll > 0.0 && restarts.size() < 64; b += ll)
            {
                auto s = beatsToSeconds (ac.edit, start, b);

                if (s >= length - 1.0e-6)
                    break;

                restarts.add (r3 (s));
            }
        }
        else
        {
            // Time path (only speed 1, see loopClip): seconds of the file
            auto ll = ac.getLoopLength().inSeconds();
            auto off = pos.getOffset().inSeconds();
            o->setProperty ("start", r3 (ac.getLoopStart().inSeconds()));
            o->setProperty ("length", r3 (ll));
            o->setProperty ("offset", r3 (off));

            for (auto s = ll - std::fmod (off, ll); ll > 0.0 && s < length - 1.0e-6 && restarts.size() < 64; s += ll)
                restarts.add (r3 (s));
        }

        o->setProperty ("restarts", restarts);
        return juce::var (o);
    }

    void unityMasterVolume (te::Edit& edit)
    {
        static const juce::Identifier unityProp ("dawdMasterUnity");
        auto mv = edit.getMasterVolumePlugin();

        if (mv == nullptr || mv->state.hasProperty (unityProp))
            return;

        if (std::abs (mv->getVolumeDb() - (-3.0f)) < 0.01f)
            mv->setVolumeDb (0.0f);

        mv->state.setProperty (unityProp, true, nullptr);
    }

    void refreshAutoCrossfades (te::Edit& edit)
    {
        std::vector<te::AudioClipBase*> audio;

        for (auto* track : clipTracks (edit))
            for (auto* c : track->getClips())
                if (auto* ac = dynamic_cast<te::AudioClipBase*> (c))
                {
                    // Never set = on (decision 2026-10-25-crossfade-standard)
                    if (! ac->state.hasProperty (te::IDs::autoCrossfade))
                        ac->setAutoCrossfade (true);

                    // Curve never set: dawd controls it (older projects with
                    // a curve set via fadeCurve keep it)
                    if (! ac->state.hasProperty (autoCurveProp))
                        setFadeCurveAuto (*ac, ! ac->state.hasProperty (te::IDs::fadeInType)
                                                && ! ac->state.hasProperty (te::IDs::fadeOutType));

                    if (ac->getAutoCrossfade())
                        ac->updateAutoCrossfadesAsync (false);

                    audio.push_back (ac);
                }

        // Controlled curve: convex (equal power) on the side that
        // crossfades, otherwise linear — only after all flags are in place
        using Dir = te::AudioClipBase::ClipDirection;

        for (auto* ac : audio)
            if (isFadeCurveAuto (*ac))
            {
                auto type = [ac] (Dir d)
                {
                    return ac->getAutoCrossfade() && ac->getOverlappingClip (d) != nullptr
                         ? te::AudioFadeCurve::convex : te::AudioFadeCurve::linear;
                };

                if (auto t = type (Dir::previous); ac->getFadeInType() != t)
                    ac->setFadeInType (t);

                if (auto t = type (Dir::next); ac->getFadeOutType() != t)
                    ac->setFadeOutType (t);
            }
    }

    te::Clip* splitClipAt (te::Clip& clip, double at)
    {
        auto pos = clip.getPosition();

        if (at <= pos.getStart().inSeconds() + edgeTol || at >= pos.getEnd().inSeconds() - edgeTol)
            return nullptr;

        keepAraEditsForCopy (clip);
        auto* ct = clip.getClipTrack();
        auto* right = ct != nullptr ? ct->splitClip (clip, te::TimePosition::fromSeconds (at)) : nullptr;

        if (right == nullptr)
            return nullptr;

        if (auto* track = dynamic_cast<te::AudioTrack*> (ct))
            right->setName (uniqueClipName (*track, clip.getName()));

        right->state.removeProperty ("dawdPattern", nullptr);   // the right half is not a copy
        unlinkClip (clip);   // both pieces leave the link (ClipAlias.h)
        unlinkClip (*right);
        dropHiddenNotes (clip);
        dropHiddenNotes (*right);
        return right;
    }

    // The time helpers also cut the frozen audio (clipTracks: user
    // and freeze tracks) — it stays aligned with its material
    void splitClipsAt (te::Edit& edit, double t)
    {
        for (auto* track : clipTracks (edit))
        {
            juce::Array<te::Clip*> over;

            for (auto* c : track->getClips())
                if (c->getPosition().getStart().inSeconds() < t - edgeTol && c->getPosition().getEnd().inSeconds() > t + edgeTol)
                    over.add (c);

            for (auto* c : over)
                splitClipAt (*c, t);
        }
    }

    void insertTime (te::Edit& edit, double t, double length)
    {
        splitClipsAt (edit, t);
        shiftItemsFrom (edit, t, length);
        remapAutomation (edit, { { 0.0, t, 0.0 }, { t, HUGE_VAL, length } });
    }

    namespace
    {
        // Seconds <-> beats inside a section of `beats` beats, with a ramp in
        // the steps of the engine (see rampSeconds)
        struct SectionClock
        {
            SectionTempo tempo;
            double beats = 0.0;

            int steps() const                { return tempo.ramps() ? (int) juce::jlimit (1.0, 100.0, 4.0 * beats) : 1; }
            double beatsPerSecond (int step) const
            {
                return tempo.den * (tempo.bpm + (tempo.bpmEnd - tempo.bpm) * (tempo.ramps() ? step : 0) / steps()) / 240.0;
            }

            // The step at a place and the beats/seconds up to its start
            struct Place { int step = 0; double beat = 0.0, second = 0.0; };

            template <typename Reached>
            Place find (Reached&& reached) const
            {
                Place p;
                const double stepBeats = beats / steps();

                while (p.step + 1 < steps())
                {
                    Place next { p.step + 1, p.beat + stepBeats, p.second + stepBeats / beatsPerSecond (p.step) };

                    if (! reached (next))
                        break;

                    p = next;
                }

                return p;
            }

            Place atSecond (double second) const { return find ([second] (const Place& p) { return p.second <= second + 1.0e-9; }); }

            double toBeats (double second) const
            {
                auto p = atSecond (second);
                return p.beat + (second - p.second) * beatsPerSecond (p.step);
            }

            double toSeconds (double beat) const
            {
                auto p = find ([beat] (const Place& q) { return q.beat <= beat + 1.0e-9; });
                return p.second + (beat - p.beat) / beatsPerSecond (p.step);
            }
        };

        SectionClock clockOf (const SectionSlice& s) { return { s.tempo, s.beats }; }

        // A stretch of the song in settleTempos: where it lies, its old and new
        // tempo over the same beats, and where it lies once it has become
        // longer. A section is one part; with a moved border each of its slices
        // is one (so time goes in where the slower part ends, not at the end of
        // the section) - except under a ramp, which runs over the whole section
        struct TempoPart
        {
            te::MarkerClip* section = nullptr;
            double start = 0.0, end = 0.0, newStart = 0.0, newEnd = 0.0;
            std::vector<SectionSlice> before;
            SectionClock after;
            bool longer = false;

            // The slice at a second of the part; moves `second` into the slice
            // and adds the beats before it
            const SectionSlice& sliceAt (double& second, double& beat) const
            {
                size_t i = 0;

                for (; i + 1 < before.size() && second >= before[i].to - before[i].from - 1.0e-9; ++i)
                {
                    beat += clockOf (before[i]).toBeats (before[i].to) - clockOf (before[i]).toBeats (before[i].from);
                    second -= before[i].to - before[i].from;
                }

                second += before[i].from;
                return before[i];
            }

            double oldBeats (double second) const
            {
                double beat = 0.0;
                auto& s = sliceAt (second, beat);
                return beat + clockOf (s).toBeats (second) - clockOf (s).toBeats (s.from);
            }

            // In quarters: as the engine counts the offset of an audio clip
            // that follows the tempo; notes lie in beats of the time signature
            double oldBeatsPerSecond (double second, bool quarters) const
            {
                double beat = 0.0;
                const auto clock = clockOf (sliceAt (second, beat));
                return clock.beatsPerSecond (clock.atSecond (second).step) * (quarters ? 4.0 / clock.tempo.den : 1.0);
            }

            double place (double t) const
            {
                return longer ? juce::jmin (newEnd, newStart + after.toSeconds (oldBeats (t - start))) : newStart + t - start;
            }
        };
    }

    SongBeats sectionBeats (te::Edit& edit)
    {
        SongBeats out;
        const auto secs = sortedSections (edit);
        const auto tempos = sectionTempos (edit);

        for (size_t i = 0; i < secs.size(); ++i)
            out.sections.push_back ({ secs[i]->itemID, { { tempos[i], sectionBars (edit, *secs[i], tempos[i]) * tempos[i].num,
                                                           0.0, secs[i]->getPosition().getLength().inSeconds() } } });

        for (auto* track : userTracks (edit))
            for (auto* clip : track->getClips())
                if (auto* mc = dynamic_cast<te::MidiClip*> (clip))
                    out.midiOffsets.push_back ({ mc->itemID, mc->getPosition().getOffset().inSeconds(),
                                                 (mc->getStartBeat() - mc->getContentStartBeat()).inBeats() });

        return out;
    }

    void moveSectionBorder (te::MarkerClip& previous, te::MarkerClip& section, double t, SongBeats& beats)
    {
        const double old = section.getPosition().getStart().inSeconds();
        SectionBeats *left = nullptr, *right = nullptr;

        for (auto& b : beats.sections)
        {
            if (b.id == previous.itemID) left = &b;
            if (b.id == section.itemID)  right = &b;
        }

        if (left != nullptr && right != nullptr && std::abs (t - old) > 1.0e-9)
        {
            // What changes hands keeps the tempo it had
            const bool toLeft = t < old;
            auto& giver = (toLeft ? left : right)->slices.front();
            auto taken = giver;

            if (toLeft)
            {
                giver.to = taken.from = t - previous.getPosition().getStart().inSeconds();
                right->slices.insert (right->slices.begin(), taken);
            }
            else
            {
                giver.from = taken.to = t - old;
                left->slices.push_back (taken);
            }
        }

        previous.setEnd (te::TimePosition::fromSeconds (t), false);
        section.setStart (te::TimePosition::fromSeconds (t), false, false);
    }

    juce::StringArray settleTempos (te::Edit& edit, const SongBeats& before, const te::MarkerClip* fixedLength)
    {
        applySectionTempos (edit);

        std::vector<TempoPart> parts;
        const auto secs = sortedSections (edit);
        const auto tempos = sectionTempos (edit);

        for (size_t i = 0; i < secs.size(); ++i)
        {
            const auto pos = secs[i]->getPosition();
            const double now = sectionBars (edit, *secs[i], tempos[i]) * tempos[i].num;
            TempoPart p;
            p.section = secs[i];
            p.start = pos.getStart().inSeconds();
            p.end = pos.getEnd().inSeconds();
            p.before = { { tempos[i], now, 0.0, p.end - p.start } };   // new section: nothing before

            for (auto& b : before.sections)
                if (b.id == secs[i]->itemID)
                    p.before = b.slices;

            if (tempos[i].ramps())
            {
                // With more beats than before the section keeps its seconds,
                // the ramp runs over all of them. Time added at its end
                // (updateSection {length}) had no beats before
                double had = 0.0;

                for (auto& s : p.before)
                    had += s.to - s.from;

                p.after = { tempos[i], secs[i] == fixedLength ? now : juce::jmax (now, p.oldBeats (juce::jmin (had, p.end - p.start))) };
                parts.push_back (p);
                continue;
            }

            const auto slices = p.before;

            for (size_t s = 0; s < slices.size(); ++s)
            {
                p.before = { slices[s] };
                p.end = s + 1 < slices.size() ? p.start + slices[s].to - slices[s].from : pos.getEnd().inSeconds();
                p.after = { tempos[i], p.oldBeats (p.end - p.start) };
                parts.push_back (p);
                p.start = p.end;
            }
        }

        if (parts.empty())
            return {};

        // The section of a song time; an end belongs to the section before
        auto partAt = [&parts] (double t, bool isEnd) -> const TempoPart&
        {
            for (size_t i = parts.size(); --i > 0;)
                if (isEnd ? t > parts[i].start + edgeTol : t >= parts[i].start - edgeTol)
                    return parts[i];

            return parts.front();
        };

        // Clips whose material lies in beats, with their beats before the change
        struct Follower { te::Clip* clip; double start, end, offsetBeats; bool moves; };
        std::vector<Follower> followers;
        bool longer = false;

        for (auto* track : userTracks (edit))
            for (auto* clip : track->getClips())
            {
                auto* midi = dynamic_cast<te::MidiClip*> (clip);
                auto* audio = dynamic_cast<te::AudioClipBase*> (clip);

                if (midi == nullptr && (audio == nullptr || ! audio->getAutoTempo()))
                    continue;

                const auto pos = clip->getPosition();
                const double start = pos.getStart().inSeconds(), end = pos.getEnd().inSeconds();
                auto& first = partAt (start, false);
                const double bps = first.oldBeatsPerSecond (start - first.start, midi == nullptr);
                double offset = pos.getOffset().inSeconds() * bps;

                // Exact where the op left the clip as it was (not split, cut or new)
                for (auto& o : before.midiOffsets)
                    if (o.id == clip->itemID && std::abs (o.seconds - pos.getOffset().inSeconds()) < 1.0e-9)
                        offset = o.beats;

                followers.push_back ({ clip, start, end, offset, false });

                if (midi == nullptr || midi->isLooping())
                    continue;

                // Beats of the clip before and now: is a note cut off?
                double had = 0.0;
                std::vector<TempoPart*> fewer;   // the parts that hold fewer beats of it now

                for (auto& p : parts)
                    if (const double s = juce::jmax (start, p.start), e = juce::jmin (end, &p == &parts.back() ? end : p.end); e > s)
                    {
                        const double beats = p.oldBeats (e - p.start) - p.oldBeats (s - p.start);
                        had += beats;

                        if (secondsToBeats (edit, s, e - s) < beats - 1.0e-6 && s < p.end - edgeTol && e > p.start + edgeTol)
                            fewer.push_back (&p);
                    }

                const double has = secondsToBeats (edit, start, end - start);
                constexpr double tol = 0.001;
                bool cut = false;

                if (has < had - tol)
                    for (auto* n : midi->getSequence().getNotes())
                    {
                        const double from = n->getStartBeat().inBeats() - offset, to = n->getEndBeat().inBeats() - offset;
                        cut = cut || (from > -tol && from < had - tol && juce::jmin (to, had) > has + tol);
                    }

                if (cut)
                    for (auto* p : fewer)
                        p->longer = longer = true;
            }

        juce::StringArray names;

        if (longer)
        {
            double at = 0.0;

            for (auto& p : parts)
            {
                p.newStart = at;
                at += p.longer && p.section != fixedLength ? p.after.toSeconds (p.after.beats) : p.end - p.start;
                p.newEnd = at;

                if (p.newEnd - p.newStart > p.end - p.start + 1.0e-6)
                    names.addIfNotAlreadyThere (p.section->getName());
            }

            // Out of the way of insertTime (it would split them); their place
            // comes below
            for (auto& f : followers)
                for (auto& p : parts)
                    if (p.longer && ! f.moves && f.start < p.end - edgeTol && f.end > p.start + edgeTol)
                    {
                        f.moves = true;
                        f.clip->setPosition ({ { te::TimePosition::fromSeconds (f.start),
                                                 te::TimePosition::fromSeconds (f.start + edgeTol / 2) },
                                               f.clip->getPosition().getOffset() });
                    }

            for (size_t i = parts.size(); i-- > 0;)
                if (auto& p = parts[i]; p.longer)
                {
                    const double more = (p.newEnd - p.newStart) - (p.end - p.start);

                    if (more <= 1.0e-6)
                        continue;   // a ramp that holds all beats: only the clips move onto them

                    const auto end = p.section->getPosition().getEnd();   // behind p.end if a later part follows
                    insertTime (edit, p.end, more);
                    p.section->setEnd (end + te::TimeDuration::fromSeconds (more), true);
                }

            applySectionTempos (edit);
        }

        for (auto& f : followers)
        {
            auto range = f.clip->getPosition().time;
            const bool isMidi = dynamic_cast<te::MidiClip*> (f.clip) != nullptr;

            if (f.moves)
            {
                const double start = partAt (f.start, false).place (f.start), end = partAt (f.end, true).place (f.end);

                if (end - start < edgeTol)
                {
                    f.clip->removeFromParent();   // behind the beats a fixed length leaves
                    continue;
                }

                range = { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) };
            }
            else if (! isMidi)
                continue;   // audio: keepOffsetBeats

            // The offset stays in beats (the engine keeps it in seconds)
            // - for notes back from the clip start, also into a section before it
            auto& ts = edit.tempoSequence;
            const double offset = isMidi ? (range.getStart() - ts.toTime (ts.toBeats (range.getStart()) - te::BeatDuration::fromBeats (f.offsetBeats))).inSeconds()
                                         : f.offsetBeats / ts.getBeatsPerSecondAt (range.getStart());

            if (f.moves || std::abs (offset - f.clip->getPosition().getOffset().inSeconds()) > 1.0e-9)
                f.clip->setPosition ({ range, te::TimeDuration::fromSeconds (offset) });
        }

        return names;
    }

    int removeTime (te::Edit& edit, double start, double end, int* cutOut)
    {
        int removed = 0, cut = 0;

        for (auto* track : clipTracks (edit))
        {
            juce::Array<te::Clip*> clips;

            for (auto* c : track->getClips())
                clips.add (c);

            for (auto* c : clips)
            {
                auto cs = c->getPosition().getStart().inSeconds(), ce = c->getPosition().getEnd().inSeconds();

                if (ce <= start + edgeTol || cs >= end - edgeTol)
                    continue;

                if (cs >= start - edgeTol && ce <= end + edgeTol)
                {
                    c->removeFromParent();
                    ++removed;
                    continue;
                }

                // Over the whole range: two parts, otherwise shorten one side
                if (cs < start - edgeTol && ce > end + edgeTol)
                    splitClipAt (*c, end);

                if (cs < start - edgeTol)
                    cutClipTo (*c, cs, start);
                else
                    cutClipTo (*c, end, ce);

                ++cut;
            }
        }

        // Markers in the removed range are dropped
        if (markersFollowTime)
            for (auto& m : sortedMarkers (edit))
                if (m.time >= start - edgeTol && m.time < end - edgeTol)
                    removeMarker (edit, m.name);

        // Song marks and subsections: inside the range gone, over an edge
        // trimmed to it — shiftItemsFrom then moves or shortens the rest
        if (markersFollowTime)
        {
            trimRangesForRemoval (songMarkList (edit, false), start, end);
            trimRangesForRemoval (subsectionList (edit, false), start, end);
        }

        shiftItemsFrom (edit, end, start - end);
        remapAutomation (edit, { { 0.0, start, 0.0 }, { end, HUGE_VAL, start - end } });

        if (cutOut != nullptr)
            *cutOut = cut;

        return removed;
    }

    void shortenSection (te::Edit& edit, te::MarkerClip& section, double end)
    {
        const double oldEnd = section.getPosition().getEnd().inSeconds();

        // Clips over the old end first, as removeTime would cut them: the part
        // behind it counts with its own beats
        for (auto* track : clipTracks (edit))
        {
            juce::Array<te::Clip*> over;

            for (auto* c : track->getClips())
                if (c->getPosition().getStart().inSeconds() < oldEnd - edgeTol && c->getPosition().getEnd().inSeconds() > oldEnd + edgeTol)
                    over.add (c);

            for (auto* c : over)
                if (c->getPosition().getStart().inSeconds() < end - edgeTol)
                    splitClipAt (*c, oldEnd);
                else
                    cutClipTo (*c, oldEnd, c->getPosition().getEnd().inSeconds());
        }

        const auto beats = sectionBeats (edit);
        removeTime (edit, end, oldEnd);
        section.setEnd (te::TimePosition::fromSeconds (end), false);
        settleTempos (edit, beats, &section);
    }

    int duplicateTime (te::Edit& edit, double start, double end, double at, juce::StringArray* markersOut)
    {
        const double len = end - start;
        splitClipsAt (edit, at);
        shiftItemsFrom (edit, at, len);

        // The source moves along if it lies after the insertion point
        const double s = at <= start + edgeTol ? start + len : start;
        const double e = s + len;
        int copied = 0;

        for (auto* track : clipTracks (edit))
        {
            juce::Array<te::Clip*> clips;

            for (auto* c : track->getClips())
                if (c->getPosition().getStart().inSeconds() < e - edgeTol && c->getPosition().getEnd().inSeconds() > s + edgeTol)
                    clips.add (c);

            for (auto* c : clips)
            {
                // A link id left over from deleted clips must not link the copy
                if (aliasIdOf (*c).isEmpty())
                    unlinkClip (*c);

                if (auto copy = (keepAraEditsForCopy (*c), te::duplicateClip (*c)))
                {
                    copy->setName (uniqueClipName (*track, c->getName()));

                    if (c->getPosition().getStart().inSeconds() < s - edgeTol || c->getPosition().getEnd().inSeconds() > e + edgeTol)
                    {
                        cutClipTo (*copy, s, e);
                        copy->state.removeProperty ("dawdPattern", nullptr);   // a piece is not a copy
                    }

                    copy->setStart (te::TimePosition::fromSeconds (at + copy->getPosition().getStart().inSeconds() - s), false, true);
                    ++copied;
                }
            }
        }

        // Markers of the range: copy at the same place in the copy, name with
        // suffix as in duplicateSection ("Drop" -> "Drop 2")
        for (auto& m : sortedMarkers (edit))
            if (m.time >= s - edgeTol && m.time < e - edgeTol)
            {
                juce::String name;

                for (int n = 2; name.isEmpty() || findMarker (edit, name).isValid(); ++n)
                    name = m.name + " " + juce::String (n);

                addMarker (edit, name, at + m.time - s);

                if (markersOut != nullptr)
                    markersOut->add (name);
            }

        // Song marks wholly inside the range: a copy with a new id at the
        // same place in the copy
        if (markersFollowTime)
            for (auto sm : sortedSongMarks (edit))
                if (sm.start >= s - edgeTol && sm.end <= e + edgeTol)
                {
                    sm.start = at + sm.start - s;
                    sm.end = at + sm.end - s;
                    addSongMark (edit, sm);
                }

        // Subsections wholly inside the range: a copy at the same place, name
        // with a suffix like the markers ("Fill" -> "Fill 2")
        if (markersFollowTime)
            for (auto& ss : sortedSubsections (edit))
                if (ss.start >= s - edgeTol && ss.end <= e + edgeTol)
                {
                    juce::String name;

                    for (int n = 2; name.isEmpty() || findSubsection (edit, name).isValid() || findSection (edit, name) != nullptr; ++n)
                        name = ss.name + " " + juce::String (n);

                    addSubsection (edit, name, at + ss.start - s, at + ss.end - s);
                }

        remapAutomation (edit, { { 0.0, at, 0.0 }, { start, end, at - start }, { at, HUGE_VAL, len } });
        return copied;
    }

    void reorderTime (te::Edit& edit, const std::vector<TimeShift>& shifts)
    {
        auto sorted = shifts;
        std::sort (sorted.begin(), sorted.end(), [] (auto& a, auto& b) { return a.from < b.from; });

        // Split clips over a boundary where the shift changes
        for (size_t i = 0; i + 1 < sorted.size(); ++i)
            if (std::abs (sorted[i].delta - sorted[i + 1].delta) > 1.0e-9)
                splitClipsAt (edit, sorted[i].to);

        // Measure first, then move — otherwise a clip slips into the range
        // of the next piece and moves twice
        std::vector<std::pair<te::Clip*, double>> moves;

        for (auto* track : clipTracks (edit))
            for (auto* c : track->getClips())
            {
                auto cs = c->getPosition().getStart().inSeconds();

                for (auto& sh : sorted)
                    if (cs >= sh.from - edgeTol && cs < sh.to - edgeTol)
                    {
                        if (std::abs (sh.delta) > 1.0e-9)
                            moves.push_back ({ c, sh.delta });

                        break;
                    }
            }

        for (auto& [c, delta] : moves)
            c->setStart (c->getPosition().getStart() + te::TimeDuration::fromSeconds (delta), false, true);

        // Markers move with their piece
        if (markersFollowTime)
            for (auto m : markerList (edit, false))
            {
                auto time = (double) m.getProperty (timeProp, 0.0);

                for (auto& sh : sorted)
                    if (time >= sh.from - edgeTol && time < sh.to - edgeTol)
                    {
                        setMarker (m, m.getProperty (te::IDs::name).toString(), time + sh.delta);
                        break;
                    }
            }

        // Song marks and subsections move with the piece of their start
        if (markersFollowTime)
            for (auto list : { songMarkList (edit, false), subsectionList (edit, false) })
                for (auto m : list)
                {
                    const auto s = (double) m.getProperty (startProp, 0.0), e = (double) m.getProperty (endProp, 0.0);

                    for (auto& sh : sorted)
                        if (s >= sh.from - edgeTol && s < sh.to - edgeTol)
                        {
                            setSongMarkRange (m, s + sh.delta, e + sh.delta);
                            break;
                        }
                }

        std::vector<Piece> pieces;

        for (auto& sh : sorted)
            pieces.push_back ({ sh.from, sh.to, sh.delta });

        remapAutomation (edit, pieces);
    }

    namespace
    {
        const juce::Identifier compProp ("dawdComp"), compFromProp ("dawdCompFrom");

        // Fade at a cut edge (audio), fitted into the clip
        void setCutFade (te::Clip& c, bool in, double fade)
        {
            if (auto* ac = dynamic_cast<te::AudioClipBase*> (&c))
            {
                auto len = c.getPosition().getLength().inSeconds();
                auto other = (in ? ac->getFadeOut() : ac->getFadeIn()).inSeconds();
                auto f = te::TimeDuration::fromSeconds (juce::jlimit (0.0, juce::jmax (0.0, len - other), fade));

                if (in)
                    ac->setFadeIn (f);
                else
                    ac->setFadeOut (f);
            }
        }

        // Clear [from, to) of the comp lane; clips over the boundaries are
        // cut off there and fade at the cut edge
        void clearCompRange (te::AudioTrack& comp, double from, double to, double fade)
        {
            juce::Array<te::Clip*> clips;

            for (auto* c : comp.getClips())
                clips.add (c);

            for (auto* c : clips)
            {
                auto cs = c->getPosition().getStart().inSeconds(), ce = c->getPosition().getEnd().inSeconds();

                if (ce <= from + edgeTol || cs >= to - edgeTol)
                    continue;

                if (cs >= from - edgeTol && ce <= to + edgeTol)
                {
                    c->removeFromParent();
                    continue;
                }

                if (cs < from - edgeTol && ce > to + edgeTol)
                    if (auto* right = splitClipAt (*c, to))
                        setCutFade (*right, true, fade);

                if (cs < from - edgeTol)
                {
                    cutClipTo (*c, cs, from);
                    setCutFade (*c, false, fade);
                }
                else
                {
                    cutClipTo (*c, to, ce);
                    setCutFade (*c, true, fade);
                }
            }
        }

        // Copy clip parts of the lane in [from, to) as comp parts onto the comp lane
        // (material at its song time, cut edges fade)
        void copyToComp (te::AudioTrack& take, te::AudioTrack& comp, double from, double to, double fade)
        {
            juce::Array<te::Clip*> clips;

            for (auto* c : take.getClips())
                if (c->getPosition().getStart().inSeconds() < to - edgeTol && c->getPosition().getEnd().inSeconds() > from + edgeTol)
                    clips.add (c);

            for (auto* c : clips)
            {
                const auto name = uniqueClipName (comp, c->getName());
                auto copy = (keepAraEditsForCopy (*c), te::duplicateClip (*c));

                if (copy == nullptr)
                    continue;

                if (! copy->moveTo (comp))
                {
                    copy->removeFromParent();
                    continue;
                }

                const auto cs = c->getPosition().getStart().inSeconds(), ce = c->getPosition().getEnd().inSeconds();
                cutClipTo (*copy, from, to);
                copy->setName (name);
                copy->state.removeProperty ("dawdPattern", nullptr);
                unlinkClip (*copy);
                copy->state.setProperty (compFromProp, take.itemID.toString(), nullptr);

                if (cs < from - edgeTol)
                    setCutFade (*copy, true, fade);

                if (ce > to + edgeTol)
                    setCutFade (*copy, false, fade);
            }
        }
    }

    bool isCompLane (const te::AudioTrack& t)
    {
        return (bool) t.state.getProperty (compProp, false);
    }

    te::AudioTrack* compLaneOf (te::Edit& edit, const te::AudioTrack& group)
    {
        for (auto* t : userTracks (edit))
            if (laneGroupOf (*t) == &group && isCompLane (*t))
                return t;

        return nullptr;
    }

    te::AudioTrack* compSourceOf (te::Edit& edit, const te::Clip& clip)
    {
        auto id = clip.state.getProperty (compFromProp).toString();

        if (id.isNotEmpty())
            for (auto* t : userTracks (edit))
                if (t->itemID.toString() == id)
                    return t;

        return nullptr;
    }

    te::AudioTrack* compRange (te::Edit& edit, te::AudioTrack& take, double start, double end, double fade)
    {
        auto* group = laneGroupOf (take);

        if (group == nullptr || isCompLane (take))
            return nullptr;

        auto* comp = compLaneOf (edit, *group);

        // The comp starts with what is playing now
        if (comp == nullptr)
        {
            auto* playing = activeLaneOf (edit, *group);
            comp = makeLaneTrack (edit, *group);

            if (comp == nullptr)
                return nullptr;

            comp->state.setProperty (compProp, true, nullptr);
            comp->setName (group->getName() + ".comp");

            if (playing != nullptr)
                copyToComp (*playing, *comp, 0.0, HUGE_VAL, 0.0);
        }

        // The fade lies centered on the boundary: the old part runs half a
        // fade into it, the new one starts half a fade before
        const double h = fade / 2.0;
        clearCompRange (*comp, start + h, end - h, fade);
        copyToComp (take, *comp, juce::jmax (0.0, start - h), end + h, fade);
        return comp;
    }

    juce::Array<juce::var> compRanges (te::Edit& edit, te::AudioTrack& comp)
    {
        struct Part { double start, end; te::AudioTrack* from; };
        std::vector<Part> parts;

        for (auto* c : comp.getClips())
            parts.push_back ({ c->getPosition().getStart().inSeconds(), c->getPosition().getEnd().inSeconds(), compSourceOf (edit, *c) });

        std::sort (parts.begin(), parts.end(), [] (auto& a, auto& b) { return a.start < b.start; });

        // Overlap = fade: the boundary lies in its middle
        for (size_t i = 1; i < parts.size(); ++i)
            if (parts[i].start < parts[i - 1].end - edgeTol)
            {
                auto mid = (parts[i].start + parts[i - 1].end) / 2.0;
                parts[i - 1].end = mid;
                parts[i].start = mid;
            }

        auto tracks = userTracks (edit);
        auto r3 = [] (double v) { return std::round (v * 1000.0) / 1000.0; };
        juce::Array<juce::var> out;
        Part cur {};
        bool open = false;

        auto flush = [&]
        {
            if (! open)
                return;

            auto* o = new juce::DynamicObject();
            o->setProperty ("lane", tracks.indexOf (cur.from));
            o->setProperty ("name", cur.from != nullptr ? cur.from->getName() : juce::String());
            o->setProperty ("start", r3 (cur.start));
            o->setProperty ("end", r3 (cur.end));
            out.add (juce::var (o));
        };

        for (auto& p : parts)
        {
            if (open && p.from == cur.from && p.start <= cur.end + edgeTol)
            {
                cur.end = juce::jmax (cur.end, p.end);
                continue;
            }

            flush();
            cur = p;
            open = true;
        }

        flush();
        return out;
    }

    juce::String monoModeOf (te::Plugin& p)
    {
        for (auto* prm : p.getAutomatableParameters())
        {
            auto name = prm->getParameterName();
            auto lower = name.toLowerCase();

            if (! (lower.contains ("play mode") || lower.contains ("voice mode") || lower == "mono" || lower == "polyphony"))
                continue;

            auto text = prm->getCurrentValueAsString().trim();
            auto t = text.toLowerCase();

            // "Polyphony" as the voice count: 1 = monophonic
            if (lower == "polyphony" ? t == "1" : ((t.contains ("mono") || t.contains ("legato")) && ! t.contains ("poly")))
                return name + ": " + text;

            if (lower == "mono" && (t == "on" || t == "1"))
                return name + ": " + text;
        }

        // Settings without automation parameters (4OSC: Voice Mode)
        for (auto& st : pluginSettings (p))
            if (st.name.equalsIgnoreCase ("Voice Mode") && st.get)
                if (auto v = st.get().toString(); v == "mono" || v == "legato")
                    return st.name + ": " + v;

        return {};
    }

    bool hasChords (const juce::MidiMessageSequence& seq)
    {
        std::vector<std::pair<double, double>> notes;

        for (int i = 0; i < seq.getNumEvents(); ++i)
            if (auto* e = seq.getEventPointer (i); e->message.isNoteOn() && e->noteOffObject != nullptr)
                notes.push_back ({ e->message.getTimeStamp(), e->noteOffObject->message.getTimeStamp() });

        std::sort (notes.begin(), notes.end());

        for (size_t i = 1; i < notes.size(); ++i)
            for (size_t j = i; j-- > 0;)
                if (notes[j].second - notes[i].first > 0.03)
                    return true;

        return false;
    }

    int relinkKitSamples (te::Edit& edit)
    {
        const auto kits = kitsDirectory();
        int n = 0;

        for (auto* p : te::getAllPlugins (edit, true))
        {
            auto* grains = dynamic_cast<ScreePlugin*> (p);

            if (grains != nullptr || dynamic_cast<te::SamplerPlugin*> (p) != nullptr)
                for (int i = 0; i < p->state.getNumChildren(); ++i)
                {
                    auto v = p->state.getChild (i);

                    if (! v.hasType (grains != nullptr ? juce::Identifier ("SAMPLE") : te::IDs::SOUND))
                        continue;

                    const auto src = v[te::IDs::source].toString();

                    if (! juce::File::isAbsolutePath (src) || juce::File (src).existsAsFile())
                        continue;

                    // last "/kits/" in the path: after it <kit>/<datei>
                    const auto path = src.replaceCharacter ('\\', '/');
                    const auto at = path.lastIndexOf ("/kits/");

                    if (at < 0)
                        continue;

                    const auto rest = path.substring (at + 6);
                    const auto kit = rest.upToFirstOccurrenceOf ("/", false, false);
                    const auto now = kits.getChildFile (rest);

                    if (kit.isEmpty() || ! kits.getChildFile (kit).getChildFile ("kit.json").existsAsFile()
                        || ! now.existsAsFile() || ! now.isAChildOf (kits))
                        continue;

                    v.setProperty (te::IDs::source, now.getFullPathName(), nullptr);
                    ++n;

                    if (grains != nullptr)
                        grains->loadSample();
                }
        }

        if (n > 0)
            std::cerr << "[kit] " << n << " sampler sound(s) relinked to " << kits.getFullPathName() << "\n";

        return n;
    }

    void settlePlugins (te::Edit& edit)
    {
        for (auto* p : te::getAllPlugins (edit, true))
            if (auto* sp = dynamic_cast<te::SamplerPlugin*> (p))
                sp->flushPendingUpdates();
    }

    void silencePlugins (te::Edit& edit)
    {
        for (auto* p : te::getAllPlugins (edit, true))
        {
            p->reset();

            auto* ep = dynamic_cast<te::ExternalPlugin*> (p);
            auto* pi = ep != nullptr ? ep->getAudioPluginInstance() : nullptr;

            if (pi == nullptr || pi->getSampleRate() <= 0.0 || pi->getBlockSize() <= 0)
                continue;

            const auto rate = pi->getSampleRate();
            const int block = pi->getBlockSize();
            const bool wasNonRealtime = pi->isNonRealtime();
            pi->setNonRealtime (true);   // sandbox: real-time blocks, not the message-thread path

            juce::AudioBuffer<float> buf (juce::jmax (1, pi->getTotalNumInputChannels(), pi->getTotalNumOutputChannels()), block);
            juce::MidiBuffer midi;
            int quiet = 0;

            for (int done = 0; done < (int) (rate * 10.0) && quiet < (int) (rate * 0.1); done += block)
            {
                if (done == 0)
                    for (int c = 1; c <= 16; ++c)
                    {
                        midi.addEvent (juce::MidiMessage::controllerEvent (c, 64, 0), 0);   // sustain pedal up
                        midi.addEvent (juce::MidiMessage::allNotesOff (c), 0);
                        midi.addEvent (juce::MidiMessage::allSoundOff (c), 0);
                    }

                buf.clear();
                pi->processBlock (buf, midi);
                midi.clear();
                quiet = buf.getMagnitude (0, block) < 1.0e-5f ? quiet + block : 0;   // -100 dB
            }

            pi->setNonRealtime (wasNonRealtime);
        }
    }

    namespace
    {
        // Instances that already got blocks (those of the last call), and
        // the ones among them whose names are still pending. Weak reference to the
        // plugin: a new plugin at the address of a deleted one (treeClose
        // + treeOpen, auto-node) does not count as already settled
        struct SettledPlugin
        {
            juce::WeakReference<te::Selectable> plugin;
            juce::AudioPluginInstance* instance = nullptr;
        };

        std::vector<SettledPlugin> settledPlugins;
        std::vector<juce::WeakReference<te::Selectable>> namesPending;
    }

    bool syncPluginParameters (te::Plugin& p)
    {
        auto* ep = dynamic_cast<te::ExternalPlugin*> (&p);
        auto* pi = ep != nullptr ? ep->getAudioPluginInstance() : nullptr;

        if (pi == nullptr)
            return false;

        bool synced = false;

        if (isSandboxed (pi))
            synced = syncSandboxedController (p);
        else if (auto* vst3 = pi->getVST3Client())
            synced = vst3->syncControllerWithComponent();

        if (synced)
            ep->refreshParameterValues();

        return synced;
    }

    namespace
    {
        void passSilentBlocks (te::ExternalPlugin& ep)
        {
            // Per block 32 samples of silence via the engine's path (only without
            // graph, only when enabled, prepared once before; in the
            // sandbox a round trip to the host). Surge XT reported the new names
            // from the 12th block on (16 x 1 sample were enough, 11 x 256 were not)
            for (int i = 0; i < 32; ++i)
            {
                ep.markValuesPending();
                ep.passPendingValuesToPlugin();
            }
        }
    }

    void settlePluginNow (te::Plugin& p)
    {
        if (auto* ep = dynamic_cast<te::ExternalPlugin*> (&p); ep != nullptr && ep->getAudioPluginInstance() != nullptr)
        {
            passSilentBlocks (*ep);
            syncPluginParameters (p);
        }
    }

    void settleParameterNames (te::Edit& edit, te::Plugin* touched)
    {
        std::vector<SettledPlugin> now;

        for (auto* p : te::getAllPlugins (edit, true))
        {
            auto* ep = dynamic_cast<te::ExternalPlugin*> (p);
            auto* pi = ep != nullptr ? ep->getAudioPluginInstance() : nullptr;

            if (pi == nullptr)
                continue;

            now.push_back ({ p, pi });
            const bool known = std::any_of (settledPlugins.begin(), settledPlugins.end(),
                                            [&] (const SettledPlugin& s) { return s.plugin.get() == p && s.instance == pi; });

            if (known && p != touched)
                continue;

            passSilentBlocks (*ep);

            if (syncPluginParameters (*p))
                rememberParameterNames (*p);

            namesPending.push_back (p);
        }

        settledPlugins = std::move (now);
    }

    void rememberSettledNames()
    {
        for (auto& w : namesPending)
            if (auto* p = dynamic_cast<te::Plugin*> (w.get()))
            {
                syncPluginParameters (*p);
                rememberParameterNames (*p);
            }

        namesPending.clear();
    }

    bool anyTrackSolo (te::Edit& edit)
    {
        for (auto* t : te::getAllTracks (edit))
            if (t->isSolo (false))
                return true;

        return false;
    }

    void applySavedListening (juce::ValueTree& v, const std::map<juce::String, bool>& savedMute)
    {
        if (te::TrackList::isTrack (v))
        {
            v.removeProperty (te::IDs::solo, nullptr);

            if (auto it = savedMute.find (v[te::IDs::id].toString()); it != savedMute.end())
                v.setProperty (te::IDs::mute, it->second, nullptr);
        }

        for (auto child : v)
            applySavedListening (child, savedMute);
    }

    int trackIndexFor (te::Edit& edit, const juce::String& ref)
    {
        auto r = ref.trim();
        auto tracks = userTracks (edit);

        if (r.isEmpty())
            return -1;

        if (r.containsOnly ("-0123456789"))
            return r.getIntValue();

        for (int i = 0; i < tracks.size(); ++i)
            if (tracks[i]->getName().equalsIgnoreCase (r))
                return i;

        return -1;
    }

    juce::String checkTrackName (te::Edit& edit, int index, const juce::String& name)
    {
        auto n = name.trim();
        auto tracks = userTracks (edit);

        if (n.isEmpty())
            return "name must not be empty";

        if (n.length() > 40)
            return "name too long (max 40 characters)";

        if (n.containsOnly ("-0123456789") || n.equalsIgnoreCase ("main") || n.containsChar ('.'))
            return "name must not be a number, main or contain a dot (lanes are <name>.<n>)";

        for (int i = 0; i < tracks.size(); ++i)
            if (i != index && laneGroupOf (*tracks[i]) == nullptr && tracks[i]->getName().equalsIgnoreCase (n))
                return "name already used by track " + juce::String (i);

        return {};
    }

    void renameTrack (te::Edit& edit, int index, const juce::String& name)
    {
        auto tracks = userTracks (edit);

        if (index < 0 || index >= tracks.size())
            return;

        auto* group = laneGroupOf (*tracks[index]) != nullptr ? laneGroupOf (*tracks[index]) : tracks[index];
        renameSongMarkTrack (edit, group->getName(), name.trim());   // marks name their tracks
        group->setName (name.trim());

        // Lanes: "<Name>.<n>" with their previous number
        for (auto* t : tracks)
            if (laneGroupOf (*t) == group)
                t->setName (name.trim() + "." + t->getName().fromLastOccurrenceOf (".", false, false));
    }
}
