#include "Dawd.h"
#include "EngineHelpers.h"

// End of recording: collect the take (file or MIDI render), mark the node as
// acted, store take data for the + button at the node. The recording
// runs until stop (since 2026-10-24 no auto-stop at the section end);
// if a take reaches past the last section, an auto section grows with it.
namespace dawd
{
    juce::var stopRecordingCollect (DawdContext& ctx)
    {
        auto takes = std::move (ctx.armedTakes);
        ctx.armedTakes.clear();
        auto takeSection = ctx.pendingTakeSection;
        ctx.pendingTakeSection = {};

        ctx.edit->getTransport().stop (false, true);
        disarmRecording (ctx);

        // The recording monitors live (monitorOn during the take) — afterwards
        // what the monitor switch set applies again: on if a
        // device is set to MonitorMode::on, else off
        {
            auto& dm = ctx.engine->getDeviceManager();
            bool on = false;

            for (auto* wi : dm.getWaveInputDevices())
                on = on || wi->getMonitorMode() == te::InputDevice::MonitorMode::on;

            for (auto mi : dm.getMidiInDevices())
                on = on || mi->getMonitorMode() == te::InputDevice::MonitorMode::on;

            ctx.monitorOn = on;
        }

        auto tracks = userTracks (*ctx.edit);

        // Assignment back to the target track — the take lives in the lane,
        // the assignment (assignInput) stays on the track. Add the first assignment
        // (move=false), then remove the lane targets: a device
        // that fed several lanes threads all target tracks again.
        for (auto& take : takes)
            if (take.targetIndex >= 0 && take.targetIndex < tracks.size()
                && take.laneIndex >= 0 && take.laneIndex < tracks.size())
                for (auto in : ctx.edit->getAllInputDevices())
                    if (in->getTargets().contains (tracks[take.laneIndex]->itemID))
                    {
                        [[maybe_unused]] auto res = in->setTarget (
                            tracks[take.targetIndex]->itemID, false, nullptr, 0);
                        [[maybe_unused]] auto rm = in->removeTarget (
                            tracks[take.laneIndex]->itemID, nullptr);
                        break;
                    }

        auto newSection = autoSection (*ctx.edit);
        saveCurrentEdit (ctx);

        juce::Array<juce::var> files;
        juce::Array<juce::var> takeList;
        int notes = 0;

        for (auto& take : takes)
        {
            if (take.laneIndex < 0 || take.laneIndex >= tracks.size())
                continue;

            juce::Array<juce::var> takeFiles;
            std::vector<te::EditItemID> takeClipIDs;
            juce::Array<te::MidiClip*> midiTakes;
            int takeNotes = 0;

            for (auto* clip : tracks[take.laneIndex]->getClips())
                if (auto* mc = dynamic_cast<te::MidiClip*> (clip))
                {
                    takeClipIDs.push_back (mc->itemID);
                    midiTakes.add (mc);
                    takeNotes += mc->getSequence().getNumNotes();
                }
                else if (auto* wc = dynamic_cast<te::WaveAudioClip*> (clip))
                {
                    takeFiles.add (wc->getCurrentSourceFile().getFullPathName());
                    takeClipIDs.push_back (wc->itemID);

                    // Validate the take file synchronously — the cache scans asynchronously,
                    // otherwise the take stays silent until the next scan.
                    ctx.engine->getAudioFileManager().validateFile (
                        te::AudioFile (*ctx.engine, wc->getCurrentSourceFile()), true);
                }

            // MIDI takes have no file — render the take as WAV
            // (clip range, through the track's routing) so that listen-to-take sounds.
            // Direct task pattern as in the render op: renderToFile with
            // useThread goes via the progress bar UI (dead when headless) and
            // overwrites the sample rate with the DeviceManager.
            for (auto* mc : midiTakes)
            {
                // Store the take WAV with the edit, not in the CWD — audio takes land
                // next to the edit file anyway (project folder).
                auto editDir = te::EditFileOperations (*ctx.edit).getEditFile().getParentDirectory();
                auto dir = editDir.isDirectory() ? editDir : juce::File::getCurrentWorkingDirectory();
                auto f = dir.getChildFile (juce::File::createLegalFileName (mc->getName()) + ".wav")
                             .getNonexistentSibling();

                te::Renderer::Parameters r (*ctx.edit);
                r.destFile = f;
                r.audioFormat = ctx.engine->getAudioFileFormatManager().getDefaultFormat();
                r.bitDepth = 24;
                r.sampleRateForAudio = 44100.0;
                r.blockSizeForAudio = 512;
                r.time = mc->getPosition().time;
                r.usePlugins = true;
                r.useMasterPlugins = true;
                r.allowedClips.add (mc);

                // All tracks in the render graph: the lane runs into its group,
                // which runs via the routing (modules, void track) to Main — allowedClips
                // lets only the take sound. Without an instrument in the routing
                // the take stays silent ("Didn't find any audio to render").
                r.tracksToDo.setRange (0, (int) te::getAllTracks (*ctx.edit).size(), true);

                juce::String error;

                // ScopedRenderStatus as in renderToFile: releases the playback
                // context (otherwise "Rendering whilst attached to audio
                // device" — the render deinitializes the plugins under the
                // running graph, the device stays silent) and brings it
                // back afterwards so that monitoring keeps running.
                const te::Edit::ScopedRenderStatus srs (*ctx.edit, true);
                const ScopedListeningOff noListening (ctx, *ctx.edit);   // otherwise the take is silent when another track is soloed

                if (auto task = te::render_utils::createRenderTask (r, "MIDI take", nullptr, nullptr))
                {
                    while (task->runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
                    {}

                    error = task->errorMessage;
                }

                if (error.isEmpty() && f.existsAsFile())
                    takeFiles.add (f.getFullPathName());
                else
                    std::cout << "midi take render failed: " << error << std::endl;
            }

            ctx.recordedTakes.push_back (std::move (takeClipIDs));

            // Action at the node per lane (kind collect): take type, section,
            // target track (for the + button) and the take file for listening
            // — acted and the take fields in treeState derive from it.
            if (! takeFiles.isEmpty() || ! midiTakes.isEmpty())
            {
                auto params = new juce::DynamicObject();
                params->setProperty ("type", take.midi ? "midi" : "audio");
                params->setProperty ("section", takeSection);
                params->setProperty ("track", take.targetIndex);
                recordNodeAction (ctx, "collect", "record", juce::var (params),
                                  takeFiles.isEmpty() ? juce::String() : takeFiles[0].toString());
            }

            takeList.add (resultObj (true, {
                { "track", take.laneIndex }, { "laneOf", take.targetIndex },
                { "type", take.midi ? "midi" : "audio" },
                { "files", takeFiles }, { "notes", takeNotes } }));

            for (auto& f : takeFiles)
                files.add (f);

            notes += takeNotes;
        }

        recordAutoSection (ctx, newSection);

        // Single take compatible: first take on top, all lanes in the takes array
        auto res = resultObj (true, { { "track", takes.empty() ? -1 : takes[0].laneIndex },
                                  { "laneOf", takes.empty() ? -1 : takes[0].targetIndex },
                                  { "type", takes.empty() ? juce::String()
                                                          : (takes[0].midi ? "midi" : "audio") },
                                  { "files", files },
                                  { "notes", notes },
                                  { "takes", takeList } });

        if (! newSection.isVoid())
            res.getDynamicObject()->setProperty ("autoSection", newSection);

        return res;
    }
}
