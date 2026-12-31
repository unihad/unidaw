#include "../RecordedExpression.h"
#include "Ops.h"
#include "../ExternalMidi.h"
#include "../Modular.h"
#include "../Ara.h"
#include "../ClipAlias.h"
#include "../Push2.h"
#include "../Origins.h"
#include "../ClipLevel.h"
#include "../EngineHelpers.h"
#include "../EditLimits.h"
#include "../Undo.h"
#include "../LiveLoudness.h"
#include "../MusicAnalysis.h"


// Audio and MIDI: recording into sections, inserts as lanes, monitoring,
// clip editing (kind process).
namespace dawd
{
    namespace
    {
        // copies is a switch (all copies of the pattern), not a count —
        // field test remix-1: setMidiNotes {copies: 16} was meant to repeat 16 times
        juce::String copiesError (const juce::var& cmd)
        {
            if (cmd.hasProperty ("copies") && ! cmd.getProperty ("copies", {}).isBool())
                return juce::String::fromUTF8 ("copies must be true or false — it writes into the clip's duplicateClip copies, it is not a repeat count (duplicateClip {count} repeats a clip)");

            return {};
        }

        // Transposition of a MIDI clip (setClip), absolute: the notes are
        // shifted by this value; setMidiNotes writes absolute notes -> 0
        const juce::Identifier transposeProp ("dawdTranspose");

        // Normalize (setClip normalize): target level without targetDb.
        // Default
        constexpr double normalizePeakDefaultDb = -1.0, normalizeRmsDefaultDb = -20.0;

        // Level of the audible range of an audio clip in dBFS, measured in
        // the source file — without clip gain and fades (peak: highest
        // |value| of all channels; RMS: over all channels). Stretched and
        // followTempo via the engine's mapping (clipTimeToSourceFileTime),
        // reversed mirrored. Error text or "".
        juce::String measureClipLevel (DawdContext& ctx, te::AudioClipBase& clip, bool rms, bool reversed, double& db)
        {
            std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFor (*ctx.engine, clip.getOriginalFile()));

            if (reader == nullptr || reader->sampleRate <= 0.0)
                return "cannot read the clip's audio";

            auto pos = clip.getPosition();
            auto toSource = [&] (double t)
            {
                if (clip.getAutoTempo())
                    return (clip.getBeatOfRelativeTime (te::TimeDuration::fromSeconds (t)) - clip.getStartBeat() + clip.getOffsetInBeats()).inBeats()
                           / clip.getLoopInfo().getBeatsPerSecond (te::AudioFile (*ctx.engine, clip.getOriginalFile()).getInfo());

                return (t + pos.getOffset().inSeconds()) * clip.getSpeedRatio();
            };

            const double fileLen = (double) reader->lengthInSamples / reader->sampleRate;
            double s0 = juce::jlimit (0.0, fileLen, toSource (0.0));
            double s1 = juce::jlimit (0.0, fileLen, toSource (pos.getLength().inSeconds()));

            if (reversed)
                std::tie (s0, s1) = std::make_pair (fileLen - s1, fileLen - s0);

            auto from = (juce::int64) (s0 * reader->sampleRate), to = (juce::int64) (s1 * reader->sampleRate);
            const int ch = (int) juce::jmax (1u, reader->numChannels);
            juce::AudioBuffer<float> buf (ch, 65536);
            double peak = 0.0, sum = 0.0;
            juce::int64 count = 0;

            for (auto at = from; at < to; at += buf.getNumSamples())
            {
                const int n = (int) juce::jmin ((juce::int64) buf.getNumSamples(), to - at);
                reader->read (&buf, 0, n, at, true, true);

                for (int c = 0; c < ch; ++c)
                {
                    auto* d = buf.getReadPointer (c);

                    for (int i = 0; i < n; ++i)
                    {
                        peak = juce::jmax (peak, (double) std::abs (d[i]));
                        sum += (double) d[i] * d[i];
                    }
                }

                count += (juce::int64) n * ch;
            }

            const double level = rms ? (count > 0 ? std::sqrt (sum / (double) count) : 0.0) : peak;

            if (level < 1.0e-6)
                return juce::String::fromUTF8 ("the clip is silent — nothing to normalize");

            db = juce::Decibels::gainToDecibels (level);
            return {};
        }

        // Chords into a monophonic instrument: warning for the response ("" = fits)
        juce::String monoWarning (te::Edit& edit, te::AudioTrack& track, const juce::MidiMessageSequence& seq)
        {
            juce::String inst;
            auto* group = laneGroupOf (track) != nullptr ? laneGroupOf (track) : &track;

            if (! hasChords (seq) || faderTrackOf (edit, *group, nullptr, &inst) == nullptr || inst.isEmpty())
                return {};

            auto* mt = findModuleTrack (edit, inst);
            auto* plugin = mt != nullptr ? modulePlugin (*mt) : nullptr;
            auto mode = plugin != nullptr ? monoModeOf (*plugin) : juce::String();

            return mode.isEmpty() ? juce::String()
                                  : juce::String::fromUTF8 ("notes overlap (chords) but the instrument plays one note at a time (")
                                        + mode + juce::String::fromUTF8 (") — only one note of each chord sounds; set it to Poly");
        }

        // Notes with MPE expression into an instrument that does not read
        // MPE: the bends arrive with the MPE range (48 semitones) and sound
        // wrong. Only 4OSC and the modular synths tell ("MPE"); other plugins need MPE
        // switched on in the plugin itself. The Flow UI shows this text as it
        // is, so it names the switch; the op for agents is in the MCP docs.
        juce::String mpeWarning (te::Edit& edit, te::AudioTrack& track, te::MidiClip& clip)
        {
            juce::String inst;
            auto* group = laneGroupOf (track) != nullptr ? laneGroupOf (track) : &track;

            if (! clip.getMPEMode() || faderTrackOf (edit, *group, nullptr, &inst) == nullptr || inst.isEmpty())
                return {};

            auto* mt = findModuleTrack (edit, inst);
            auto* plugin = mt != nullptr ? modulePlugin (*mt) : nullptr;
            auto* fo = dynamic_cast<te::FourOscPlugin*> (plugin);
            auto* synth = dynamic_cast<ModularPlugin*> (plugin);

            if ((fo == nullptr && synth == nullptr) || (fo != nullptr && (bool) fo->state[te::IDs::mpe]) || (synth != nullptr && synth->isMpe()))
                return {};

            return juce::String::fromUTF8 ("the notes carry MPE expression but the ") + plugin->getName() + " (" + inst
                   + juce::String::fromUTF8 (") is not in MPE mode — bends sound wrong; switch MPE on in its card (click the track head, then the instrument)");
        }

        // trimClip to the left past the file start: the engine keeps the
        // offset at 0 and would shift the audio with the edge. A
        // copy of the file with silence before it (reversed: after it, playback
        // mirrors the file) lets the clip start at newStart with
        // offset 0 and keeps the audio at its song time ("" = ok)
        juce::String padAudioClipStart (DawdContext& ctx, te::AudioClipBase& clip, double newStart)
        {
            auto pos = clip.getPosition();
            auto file = clip.getOriginalFile();
            std::unique_ptr<juce::AudioFormatReader> reader (te::AudioFileUtils::createReaderFor (*ctx.engine, file));

            if (reader == nullptr)
                return "cannot read the clip's audio";

            // This much file is missing before the file start (seconds of the file):
            // stretched times speedRatio, followTempo in beats of the recording
            auto missing = pos.getStart().inSeconds() - pos.getOffset().inSeconds() - newStart;
            auto before = missing * clip.getSpeedRatio();

            if (clip.getAutoTempo())
                before = (clip.getContentStartBeat() - clip.edit.tempoSequence.toBeats (te::TimePosition::fromSeconds (newStart))).inBeats()
                         / clip.getLoopInfo().getBeatsPerSecond (te::AudioFile (*ctx.engine, file).getInfo());

            auto padSamples = (int) std::round (juce::jmax (0.0, before) * reader->sampleRate);

            auto editFile = ctx.edit->editFileRetriever ? ctx.edit->editFileRetriever() : juce::File();
            auto dir = editFile != juce::File() ? editFile.getSiblingFile ("media")
                                                : juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("dawd-media");

            if (! dir.createDirectory().wasOk())
                return "cannot create " + dir.getFullPathName();

            auto padded = dir.getNonexistentChildFile (file.getFileNameWithoutExtension() + "-pad", ".wav", false);
            auto bits = reader->bitsPerSample == 16 || reader->bitsPerSample == 32 ? (int) reader->bitsPerSample : 24;
            std::unique_ptr<juce::AudioFormatWriter> writer (
                juce::WavAudioFormat().createWriterFor (new juce::FileOutputStream (padded), reader->sampleRate,
                                                        reader->numChannels, bits, {}, 0));

            juce::AudioBuffer<float> silence ((int) reader->numChannels, juce::jmax (1, padSamples));
            silence.clear();
            const bool reversed = clip.getIsReversed();

            if (writer == nullptr
                || (! reversed && ! writer->writeFromAudioSampleBuffer (silence, 0, padSamples))
                || ! writer->writeFromAudioReader (*reader, 0, -1)
                || (reversed && ! writer->writeFromAudioSampleBuffer (silence, 0, padSamples)))
            {
                writer.reset();
                padded.deleteFile();
                return "cannot write " + padded.getFullPathName();
            }

            writer.reset();
            recordOrigins (padded, { file.getFullPathName() });   // licence block
            clip.getSourceFileReference().setToFile (padded, te::SourceFileReference::PathStyle::chooseBest, true);
            ctx.engine->getAudioFileManager().validateFile (te::AudioFile (*ctx.engine, padded), true);
            clip.setPosition ({ { te::TimePosition::fromSeconds (newStart), pos.getEnd() }, {} });
            return {};
        }

        // Reversing a warped clip (setClip reverse): the engine then plays
        // the reversed copy of the file, and the warp markers count in the
        // file as it plays. Mirrored: source s -> L - s, warp w -> M - w with
        // M = L - s_last + w_last, so the first marker again has source =
        // warp (as warpClip sets it). The offset makes the clip play the same
        // material backwards: at beat b from the clip start what played
        // forwards at beat B - b. Takes the clip in its current direction;
        // the caller swaps the tree in and sets the offset (beats of the
        // material before the clip start) after setIsReversed. Error text or "".
        juce::String mirroredWarp (te::AudioClipBase& ac, juce::ValueTree& mirrored, double& offsetBeats)
        {
            auto warp = ac.state.getChildWithName (warpTreeId);
            const double len = warp.getProperty ("length", 0.0);
            const double bpm = ac.getLoopInfo().getBpm (te::AudioFile (ac.edit.engine, ac.getOriginalFile()).getInfo());

            if (warp.getNumChildren() == 0 || len <= 0.0 || bpm <= 0.0)
                return "cannot read the clip's warp markers";

            const auto pos = ac.getPosition();
            const auto last = warp.getChild (warp.getNumChildren() - 1);
            const double mirror = len - (double) last.getProperty ("source", 0.0) + (double) last.getProperty ("warp", 0.0);
            const double endWarp = (ac.getOffsetInBeats().inBeats() + secondsToBeats (ac.edit, pos.getStart().inSeconds(), pos.getLength().inSeconds()))
                                   * 60.0 / bpm;
            offsetBeats = (mirror - endWarp) * bpm / 60.0;

            if (offsetBeats < -1.0e-3)
                return "clip reaches past the end of its audio - trim it to the audio first (trimClip)";

            offsetBeats = juce::jmax (0.0, offsetBeats);
            mirrored = warp.createCopy();
            mirrored.removeAllChildren (nullptr);

            for (int i = warp.getNumChildren(); --i >= 0;)
            {
                auto m = warp.getChild (i).createCopy();
                m.setProperty ("source", len - (double) m.getProperty ("source", 0.0), nullptr);
                m.setProperty ("warp", mirror - (double) m.getProperty ("warp", 0.0), nullptr);
                mirrored.appendChild (m, nullptr);
            }

            return {};
        }
    }

    namespace
    {
        // Section whose range contains the time (tolerance as for the
        // delete range) — for the action params from which the
        // take data at the node are derived.
        juce::String sectionAt (te::Edit& edit, double t)
        {
            if (auto* mt = edit.getMarkerTrack())
                for (auto* clip : mt->getClips())
                    if (auto* mc = dynamic_cast<te::MarkerClip*> (clip))
                    {
                        auto pos = mc->getPosition();

                        if (t >= pos.getStart().inSeconds() - 0.001
                            && t < pos.getEnd().inSeconds() - 0.001)
                            return mc->getName();
                    }

            return {};
        }

        // Warning when a lane mutes the lanes that played so far
        // (field test 1d, 2 and 3: the bass line was silent, only a
        // warning at the edge) — says why, and how to go back. reason
        // empty = inserted into an existing lane that was muted so far
        juce::String lanesMutedWarning (const juce::String& lane, const juce::String& reason, const juce::StringArray& muted)
        {
            return (reason.isEmpty() ? juce::String ("lane ") : juce::String ("new lane ")) + lane
                   + juce::String::fromUTF8 (" now plays and MUTES ") + muted.joinIntoString (", ")
                   + (reason.isEmpty() ? juce::String() : " (" + reason + ")")
                   + juce::String::fromUTF8 (" — their clips are silent now; laneActive {track: \"")
                   + muted[0] + juce::String::fromUTF8 ("\"} plays them again (one lane plays at a time)");
        }

        // The clips a new clip would sound on top of: those of its lane and
        // those on the track itself (a bounce, seed audio), which play next to
        // every lane. except = the clip that moves there
        struct InTheWay
        {
            juce::StringArray clips, tracks;
            bool onGroup = false;

            juce::String text() const     { return "overlaps " + clips.joinIntoString (", "); }
            juce::String where() const    { return text() + " on " + tracks.joinIntoString (" and "); }
        };

        InTheWay clipsInTheWay (te::AudioTrack& group, te::AudioTrack* lane, double start, double end, const te::Clip* except = nullptr)
        {
            InTheWay w;

            for (auto* t : { lane, &group })
                if (t != nullptr)
                {
                    auto clips = clipsInRange (*t, start, end);

                    if (except != nullptr && except->getClipTrack() == t)
                        for (int i = clips.size(); --i >= 0;)
                            if (clips[i].startsWith ("'" + except->getName() + "' ("))   // names are unique on a track
                                clips.remove (i);

                    if (! clips.isEmpty())
                    {
                        w.clips.addArray (clips);
                        w.tracks.add (t->getName());
                        w.onGroup = w.onGroup || t == &group;
                    }
                }

            return w;
        }

        // Overlap is an error, not a silent new lane (decision
        // 2026-10-29-ueberlappung-fehler)
        juce::String overlapError (const InTheWay& w)
        {
            return w.where() + juce::String::fromUTF8 (" — delete/trim it first, or newLane: true for a new lane (a take; it mutes the other lanes)");
        }

        bool isMidiClip (te::Clip& c)    { return dynamic_cast<te::MidiClip*> (&c) != nullptr; }

        void favoriteFollows (DawdContext& ctx, int track, const juce::String& name, int newTrack, const juce::String& newName);

        // Before a take over a clip on the track itself: the track is the bus
        // of its lanes and cannot fall silent alone, so its clips go to a lane
        // that can — the playing one if there is room, else one of their own
        // (decision 2026-12-31-take-over-a-clip-on-the-track-itself).
        // False: no track possible
        bool groupClipsToLane (DawdContext& ctx, te::AudioTrack& group)
        {
            juce::ReferenceCountedArray<te::Clip> clips;

            for (auto* c : group.getClips())
                clips.add (c);

            auto* lane = activeLaneOf (*ctx.edit, group);

            if (lane != nullptr && isCompLane (*lane))
                lane = nullptr;

            for (auto* c : clips)
                if (auto pos = c->getPosition(); lane != nullptr
                    && (isMidiTrack (*lane) != isMidiClip (*c) || ! rangeIsFree (*lane, pos.getStart().inSeconds(), pos.getEnd().inSeconds())))
                    lane = nullptr;

            if (lane == nullptr)
            {
                lane = makeLaneTrack (*ctx.edit, group);

                if (lane == nullptr)
                    return false;

                if (const bool midi = isMidiClip (*clips.getFirst()); isMidiTrack (*lane) != midi)
                    setTrackType (*ctx.edit, *lane, midi);
            }

            const int from = userTracks (*ctx.edit).indexOf (&group), to = userTracks (*ctx.edit).indexOf (lane);

            for (auto* c : clips)
            {
                const auto name = c->getName();
                const auto free = findClipByName (*lane, name) == nullptr ? name : uniqueClipName (*lane, name);
                keepAraEditsForCopy (*c);

                if (! c->moveTo (*lane))
                    return false;

                c->setName (free);
                favoriteFollows (ctx, from, name, to, free);
            }

            return true;
        }

        // The other playing lanes with clips that activating
        // `lane` mutes
        juce::StringArray lanesMutedBy (te::Edit& edit, te::AudioTrack& group, te::AudioTrack* lane)
        {
            auto muted = playingLanesWithClips (edit, group);

            if (lane != nullptr)
                muted.removeString (lane->getName());

            return muted;
        }
    }

    juce::var opAddClip (DawdContext& ctx, const juce::var& cmd)
    {
        // An insert always goes into a section — section is required,
        // start is the offset from its start. The clip may run past the
        // section end; behind the last section an auto-section
        // grows with it (autoSection).
        auto trackIndex = (int) (double) cmd.getProperty ("track", 0.0);
        auto file = juce::File (cmd.getProperty ("file", {}).toString());
        auto sectionName = cmd.getProperty ("section", {}).toString();

        if (sectionName.isEmpty())
            return resultObj (false, { { "error", "no section" } });

        auto* section = findSection (*ctx.edit, sectionName);

        if (section == nullptr)
            return resultObj (false, { { "error", "no such section: " + sectionName } });

        auto offset = (double) cmd.getProperty ("start", 0.0);

        if (offset < 0.0)
            return resultObj (false, { { "error", "start must be >= 0" } });

        auto start = section->getPosition().getStart().inSeconds() + offset;
        double length = 0.0;

        // MIDI files (.mid/.midi) end up as MidiClip — otherwise WaveClip
        bool isMidi = file.hasFileExtension (".mid;.midi");

        // Check before the track artefacts — an error without side effects
        if (! file.existsAsFile())
            return resultObj (false, { { "error", isMidi ? "invalid midi file" : "invalid audio file" } });

        // Clip gain of the new clip (a chop keeps the level of its source clip)
        const auto gainDb = (double) cmd.getProperty ("gainDb", 0.0);

        if (cmd.hasProperty ("gainDb"))
        {
            if (isMidi)
                return resultObj (false, { { "error", juce::String::fromUTF8 ("gainDb is for audio files only — for the level of a MIDI clip use setClip") } });

            if (! (gainDb >= -48.0 && gainDb <= 24.0))
                return resultObj (false, { { "error", "gainDb must be -48..24 for audio clips" } });
        }

        // A range of the file (a chop): sourceStart/sourceLength in seconds
        // of the file, sourceLength left out = to the end of the file.
        const bool hasSourceStart = cmd.hasProperty ("sourceStart"), hasSourceLength = cmd.hasProperty ("sourceLength");
        const auto sourceStart = (double) cmd.getProperty ("sourceStart", 0.0);
        const auto sourceLength = (double) cmd.getProperty ("sourceLength", 0.0);

        if (isMidi && (hasSourceStart || hasSourceLength))
            return resultObj (false, { { "error", juce::String::fromUTF8 ("sourceStart/sourceLength cut audio files only — for MIDI use addMidiClip with the notes") } });

        if (sourceStart < 0.0)
            return resultObj (false, { { "error", "sourceStart must be >= 0" } });

        if (hasSourceLength && sourceLength <= 0.0)
            return resultObj (false, { { "error", "sourceLength must be > 0" } });

        // Read the file before the track artefacts — a file that cannot be
        // read leaves no track or lane
        juce::MidiMessageSequence midi;
        std::vector<NoteExpression> expression;

        if (isMidi)
        {
            if (auto midiError = readMidiFile (*ctx.edit, file, start, midi, length, expression); midiError.isNotEmpty())
                return resultObj (false, { { "error", midiError } });
        }
        else
        {
            juce::String decodeError;
            auto playable = playableAudioFile (ctx, file, decodeError);

            if (decodeError.isNotEmpty())
                return resultObj (false, { { "error", decodeError } });

            te::AudioFile audioFile (*ctx.engine, playable);

            if (! audioFile.isValid())
                return resultObj (false, { { "error", "invalid audio file" } });

            const double fileLength = audioFile.getLength();

            if (sourceStart >= fileLength - 1.0e-6)
                return resultObj (false, { { "error", "sourceStart " + juce::String (sourceStart, 3) + " s is past the end of the file ("
                                                          + juce::String (fileLength, 3) + " s)" } });

            if (hasSourceLength && sourceStart + sourceLength > fileLength + 1.0e-6)
                return resultObj (false, { { "error", "sourceStart + sourceLength = " + juce::String (sourceStart + sourceLength, 3)
                                                          + juce::String::fromUTF8 (" s is past the end of the file (") + juce::String (fileLength, 3)
                                                          + juce::String::fromUTF8 (" s) — leave sourceLength out for the rest of the file") } });

            length = hasSourceLength ? sourceLength : fileLength - sourceStart;
        }

        // The target track: track param (index), -1 = create a new track per type
        // (MIDI stays unwired until it is routed)
        auto tracks = userTracks (*ctx.edit);
        bool newTrack = trackIndex < 0;

        if (newTrack)
            trackIndex = (int) tracks.size();

        if (trackIndex < 0 || trackIndex > tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* track = getOrInsertAudioTrackAt (*ctx.edit, trackIndex);

        if (track == nullptr)
            return resultObj (false, { { "error", "cannot create track" } });

        te::AudioTrack* wantedLane = nullptr;

        // Target is a lane? The clip goes there, the group is the target track
        if (auto* dest = laneGroupOf (*track))
        {
            wantedLane = track;
            track = dest;
        }

        // Like addMidiClip (decision 2026-10-29-ueberlappung-fehler): into the
        // chosen or playing lane if there is room; a new lane
        // for the first clip, another type or with newLane: true
        // (a take). Overlap = error, without clip — with newLane: "overlap"
        // (inserts of the Flow UI, decision
        // 2026-12-30-insert-goes-next-to-the-clips-that-play) the clip goes
        // to a new lane then. Clips on the track itself count like those of
        // the lane.
        auto* laneTrack = wantedLane != nullptr ? wantedLane : activeLaneOf (*ctx.edit, *track);
        const auto inTheWay = clipsInTheWay (*track, laneTrack, start, start + length);
        const auto typeReason = juce::String (isMidi ? "MIDI file, the lane holds audio" : "audio file, the lane holds MIDI");
        juce::String newLaneReason;
        bool otherType = laneTrack != nullptr && isMidiTrack (*laneTrack) != isMidi;

        if (inTheWay.onGroup)
            for (auto* c : track->getClips())
                otherType = otherType || isMidiClip (*c) != isMidi;

        if (laneTrack == nullptr && inTheWay.clips.isEmpty())
            newLaneReason = "first clip";
        else if ((bool) cmd.getProperty ("newLane", false))
            newLaneReason = "newLane: true";
        else if (otherType)
            newLaneReason = typeReason;
        else if (! inTheWay.clips.isEmpty())
        {
            if (cmd.getProperty ("newLane", {}).toString() != "overlap")
                return resultObj (false, { { "error", overlapError (inTheWay) } });

            newLaneReason = inTheWay.text();
        }

        // A MIDI file turns the track into a MIDI track (edges that no longer
        // fit are dropped — Main then needs an instrument)
        if (isMidi && ! isMidiTrack (*track))
            setTrackType (*ctx.edit, *track, true);

        if (inTheWay.onGroup && ! groupClipsToLane (ctx, *track))
            return resultObj (false, { { "error", "cannot create track" } });

        const auto muted = lanesMutedBy (*ctx.edit, *track, newLaneReason.isEmpty() ? laneTrack : nullptr);

        if (newLaneReason.isNotEmpty())
            laneTrack = makeLaneTrack (*ctx.edit, *track);

        if (laneTrack == nullptr)
            return resultObj (false, { { "error", "cannot create track" } });

        juce::Array<te::Clip*> before;

        for (auto* c : laneTrack->getClips())
            before.add (c);

        int laneIndex = 0;

        for (auto* t : userTracks (*ctx.edit))
        {
            if (t == laneTrack)
                break;

            ++laneIndex;
        }

        auto error = isMidi ? insertMidiSequence (ctx, laneIndex, file.getFileNameWithoutExtension(), midi, start, length, &length)
                            : insertAudioClip (ctx, laneIndex, file, start, &length, sourceStart, sourceLength);

        if (error.isNotEmpty())
            return resultObj (false, { { "error", error } });

        te::Clip* added = nullptr;

        for (auto* c : laneTrack->getClips())
            if (! before.contains (c))
                added = c;

        // Second clip of the same file on the lane: unique name ("hit 2")
        if (added != nullptr)
            for (auto* c : before)
                if (c->getName() == added->getName())
                {
                    added->setName (juce::String());
                    added->setName (uniqueClipName (*laneTrack, c->getName()));
                    break;
                }

        if (auto* mc = dynamic_cast<te::MidiClip*> (added); mc != nullptr && ! expression.empty())
            attachNoteExpression (*mc, expression);

        // Name free to choose (a chop: "Pluck loop chop") — unique on the lane
        if (auto clipName = cmd.getProperty ("name", {}).toString().trim(); clipName.isNotEmpty() && added != nullptr)
        {
            added->setName (juce::String());
            added->setName (findClipByName (*laneTrack, clipName) != nullptr ? uniqueClipName (*laneTrack, clipName) : clipName);
        }

        if (auto* ac = dynamic_cast<te::AudioClipBase*> (added); ac != nullptr && cmd.hasProperty ("gainDb"))
            ac->setGainDB ((float) gainDb);

        // Only one lane plays — the target lane activates the group, the
        // siblings are muted (the response names them)
        activateLane (*ctx.edit, *laneTrack);
        forgetLaneListening (ctx, *laneTrack);

        auto newSection = autoSection (*ctx.edit);

        // Action at the node (kind collect): take type, section, target track (for
        // the + button) and the inserted file for listening.
        auto params = new juce::DynamicObject();
        params->setProperty ("type", isMidi ? "midi" : "audio");
        params->setProperty ("section", sectionName);
        params->setProperty ("track", (int) userTracks (*ctx.edit).indexOf (track));

        if (hasSourceStart || hasSourceLength)
        {
            params->setProperty ("sourceStart", sourceStart);
            params->setProperty ("sourceLength", length);
        }

        if (cmd.hasProperty ("gainDb"))
            params->setProperty ("gainDb", gainDb);

        recordNodeAction (ctx, "collect", "addClip", juce::var (params),
                          file.getFullPathName());
        recordAutoSection (ctx, newSection);

        auto res = resultObj (true, { { "track", laneIndex }, { "laneOf", (int) userTracks (*ctx.edit).indexOf (track) },
                                      { "section", sectionName }, { "name", added != nullptr ? added->getName() : juce::String() },
                                      { "lane", laneTrack->getName() }, { "newLane", newLaneReason.isNotEmpty() },
                                      { "newLaneReason", newLaneReason }, { "mutedLanes", juce::var (muted) },
                                      { "start", start }, { "length", length } });

        auto warning = muted.isEmpty() ? juce::String() : lanesMutedWarning (laneTrack->getName(), newLaneReason, muted);

        if (auto* mc = dynamic_cast<te::MidiClip*> (added); mc != nullptr && mc->getMPEMode())
        {
            res.getDynamicObject()->setProperty ("mpe", true);

            if (auto mpe = mpeWarning (*ctx.edit, *track, *mc); mpe.isNotEmpty())
                warning = (warning.isNotEmpty() ? warning + "; " : juce::String()) + mpe;
        }

        if (warning.isNotEmpty())
            res.getDynamicObject()->setProperty ("warning", warning);

        if (! newSection.isVoid())
            res.getDynamicObject()->setProperty ("autoSection", newSection);

        if (hasSourceStart || hasSourceLength)
            res.getDynamicObject()->setProperty ("sourceStart", sourceStart);

        return res;
    }

    juce::var opAddMidiClip (DawdContext& ctx, const juce::var& cmd)
    {
        // MIDI clip from notes — the way without keyboard and without file.
        // notes: [{pitch, start, length, velocity?}] in seconds or [{pitch,
        // beat, beats, velocity?}] in beats, each relative to the clip start;
        // the clip position via start/length (seconds) or startBeat/lengthBeats.
        // The clip starts like an insert in a section (and may run past its
        // end) and becomes a lane of the target track.
        auto trackIndex = (int) (double) cmd.getProperty ("track", 0.0);
        auto sectionName = cmd.getProperty ("section", {}).toString();

        if (sectionName.isEmpty())
            return resultObj (false, { { "error", "no section" } });

        auto* section = findSection (*ctx.edit, sectionName);

        if (section == nullptr)
            return resultObj (false, { { "error", "no such section: " + sectionName } });

        if (cmd.hasProperty ("start") && cmd.hasProperty ("startBeat"))
            return resultObj (false, { { "error", "use start (seconds) or startBeat, not both" } });

        if (cmd.hasProperty ("length") && cmd.hasProperty ("lengthBeats"))
            return resultObj (false, { { "error", "use length (seconds) or lengthBeats, not both" } });

        const auto sectionStart = section->getPosition().getStart().inSeconds();
        auto offset = cmd.hasProperty ("startBeat")
                          ? ((double) cmd.getProperty ("startBeat", 0.0) < 0.0 ? -1.0
                                 : beatsToSeconds (*ctx.edit, sectionStart, (double) cmd.getProperty ("startBeat", 0.0)))
                          : (double) cmd.getProperty ("start", 0.0);

        if (offset < 0.0)
            return resultObj (false, { { "error", cmd.hasProperty ("startBeat")
                                                      ? "start must be >= 0 (startBeat " + cmd.getProperty ("startBeat", {}).toString()
                                                            + " counts from the start of section '" + sectionName + "')"
                                                      : "start must be >= 0 (start " + cmd.getProperty ("start", {}).toString()
                                                            + " counts in seconds from the start of section '" + sectionName + "')" } });

        auto start = sectionStart + offset;

        // startBeat/start count from the start of the section — if the clip
        // lands behind its end, a song beat was almost always meant (field test
        // 3: {section: "Break", startBeat: 64} landed 64 beats behind Break)
        juce::String placeWarning;

        if (start >= section->getPosition().getEnd().inSeconds() - 1.0e-6)
        {
            const auto secBeats = secondsToBeats (*ctx.edit, sectionStart, section->getPosition().getLength().inSeconds());
            placeWarning = (cmd.hasProperty ("startBeat") ? "startBeat " + cmd.getProperty ("startBeat", {}).toString()
                                                          : "start " + cmd.getProperty ("start", {}).toString() + " s")
                         + " lies past the end of section '" + sectionName + "' (" + juce::String (std::round (secBeats * 1000.0) / 1000.0)
                         + juce::String::fromUTF8 (" beats long) — it counts from the section start, so the clip starts at ")
                         + juce::String (start, 2) + " s"
                         + (sectionAt (*ctx.edit, start).isNotEmpty() ? " in section '" + sectionAt (*ctx.edit, start) + "'" : juce::String());
        }

        // Check before the track artefacts — an error without side effects
        auto notesVar = cmd.getProperty ("notes", {});

        if (! notesVar.isArray() || notesVar.getArray()->isEmpty())
            return resultObj (false, { { "error", "no notes" } });

        juce::MidiMessageSequence seq;
        double notesEnd = 0.0;
        bool notesInBeats = false;
        std::vector<NoteExpression> expression;

        if (auto err = parseNotes (*ctx.edit, notesVar, start, seq, notesEnd, &notesInBeats, &expression); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        // Clip in beats, notes in seconds: almost always a mistake (field test
        // 1b — the notes sat on a 1 s grid instead of on the beats)
        if ((cmd.hasProperty ("startBeat") || cmd.hasProperty ("lengthBeats")) && ! notesInBeats)
            return resultObj (false, { { "error", juce::String::fromUTF8 ("clip is placed in beats (startBeat/lengthBeats) but notes use start/length (seconds) — give notes as {pitch, beat, beats}, or place the clip with start/length") } });

        // Length: the param beats the note end (clip may be longer)
        auto length = cmd.hasProperty ("lengthBeats")
                          ? ((double) cmd.getProperty ("lengthBeats", 0.0) <= 0.0 ? 0.0
                                 : beatsToSeconds (*ctx.edit, start, (double) cmd.getProperty ("lengthBeats", 0.0)))
                          : (double) cmd.getProperty ("length", notesEnd);

        if (length <= 0.0)
            return resultObj (false, { { "error", "length must be > 0" } });

        // Like addClip: resolve the target track, the clip becomes a lane of the
        // target track, the track becomes a MIDI track
        auto tracks = userTracks (*ctx.edit);
        bool newTrack = trackIndex < 0;

        if (newTrack)
            trackIndex = (int) tracks.size();

        if (trackIndex < 0 || trackIndex > tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* track = getOrInsertAudioTrackAt (*ctx.edit, trackIndex);

        if (track == nullptr)
            return resultObj (false, { { "error", "cannot create track" } });

        te::AudioTrack* wantedLane = nullptr;

        if (auto* dest = laneGroupOf (*track))
        {
            wantedLane = track;
            track = dest;
        }

        // Into the chosen or the playing lane if there is room —
        // patterns grow clip by clip on one lane. A new lane
        // (which mutes the previous one) only for the first clip or with
        // newLane: true; overlap is an error (decision
        // 2026-10-29-ueberlappung-fehler, field test 3: the bass line was silent),
        // also over a clip on the track itself
        auto* laneTrack = wantedLane != nullptr ? wantedLane : activeLaneOf (*ctx.edit, *track);
        const auto clipEnd = start + length;
        const bool forceNew = (bool) cmd.getProperty ("newLane", false);
        const auto inTheWay = clipsInTheWay (*track, laneTrack, start, clipEnd);
        juce::String newLaneReason;

        if (laneTrack == nullptr && inTheWay.clips.isEmpty())
            newLaneReason = "first clip";
        else if (forceNew)
            newLaneReason = "newLane: true";
        else if (! inTheWay.clips.isEmpty())
            return resultObj (false, { { "error", overlapError (inTheWay) } });

        if (! isMidiTrack (*track))
            setTrackType (*ctx.edit, *track, true);

        if (inTheWay.onGroup && ! groupClipsToLane (ctx, *track))
            return resultObj (false, { { "error", "cannot create track" } });

        const auto muted = lanesMutedBy (*ctx.edit, *track, newLaneReason.isEmpty() ? laneTrack : nullptr);

        if (newLaneReason.isNotEmpty())
            laneTrack = makeLaneTrack (*ctx.edit, *track);

        if (laneTrack == nullptr)
            return resultObj (false, { { "error", "cannot create track" } });

        activateLane (*ctx.edit, *laneTrack);

        forgetLaneListening (ctx, *laneTrack);

        int laneIndex = 0;

        for (auto* t : userTracks (*ctx.edit))
        {
            if (t == laneTrack)
                break;

            ++laneIndex;
        }

        int notes = 0;

        // Name free to choose ("Bass A"), else "Notes" — unique on the lane
        auto clipName = cmd.getProperty ("name", {}).toString().trim();
        if (clipName.isEmpty())
            clipName = "Notes";

        if (findClipByName (*laneTrack, clipName) != nullptr)
            clipName = uniqueClipName (*laneTrack, clipName);

        auto error = insertMidiSequence (ctx, laneIndex, clipName, seq, start, length,
                                         &length, &notes);

        if (error.isNotEmpty())
            return resultObj (false, { { "error", error } });

        auto* newClip = dynamic_cast<te::MidiClip*> (findClipByName (*laneTrack, clipName));

        if (newClip != nullptr && ! expression.empty())
            attachNoteExpression (*newClip, expression);

        auto newSection = autoSection (*ctx.edit);

        auto params = new juce::DynamicObject();
        params->setProperty ("type", "midi");
        params->setProperty ("section", sectionName);
        params->setProperty ("track", (int) userTracks (*ctx.edit).indexOf (track));
        recordNodeAction (ctx, "collect", "addMidiClip", juce::var (params));
        recordAutoSection (ctx, newSection);

        auto round3 = [] (double v) { return std::round (v * 1000.0) / 1000.0; };
        auto mono = monoWarning (*ctx.edit, *track, seq);

        // A new lane mutes the one that played so far — say it clearly
        // (field test 1d: the drum lane was silent without anyone noticing)
        if (! muted.isEmpty())
            mono = (mono.isNotEmpty() ? mono + "; " : juce::String())
                   + lanesMutedWarning (laneTrack->getName(), newLaneReason, muted);

        if (placeWarning.isNotEmpty())
            mono = (mono.isNotEmpty() ? mono + "; " : juce::String()) + placeWarning;

        if (auto mpe = newClip != nullptr ? mpeWarning (*ctx.edit, *track, *newClip) : juce::String(); mpe.isNotEmpty())
            mono = (mono.isNotEmpty() ? mono + "; " : juce::String()) + mpe;
        auto res = resultObj (true, { { "track", laneIndex }, { "laneOf", trackIndex },
                                  { "section", sectionName }, { "name", clipName },
                                  { "lane", laneTrack->getName() }, { "newLane", newLaneReason.isNotEmpty() },
                                  { "newLaneReason", newLaneReason }, { "mutedLanes", juce::var (muted) },
                                  { "notesIn", notesInBeats ? "beats" : "seconds" },
                                  { "start", start }, { "length", length },
                                  { "startBeat", round3 (secondsToBeats (*ctx.edit, sectionStart, start - sectionStart)) },
                                  { "lengthBeats", round3 (secondsToBeats (*ctx.edit, start, length)) },
                                  { "notes", notes } });

        if (mono.isNotEmpty())
            res.getDynamicObject()->setProperty ("warning", mono);

        if (! newSection.isVoid())
            res.getDynamicObject()->setProperty ("autoSection", newSection);

        return res;
    }

    namespace
    {
        // The engine applies a new target and its arm state in an async update.
        // If that ran after transport.record(), it stopped each running take
        // and punched it in again: with many tracks takes ended after a few
        // blocks, and every restart left empty files. So it runs before.
        void applyPendingArming (DawdContext& ctx)
        {
            ctx.edit->getTransport().ensureContextAllocated();

            for (auto* in : ctx.edit->getTransport().getCurrentPlaybackContext()->getAllInputs())
                in->flushPendingRecordingStatus();

            juce::Timer::callPendingTimersSynchronously();
        }

        // transport.record() reports recording even if the engine could not
        // create the files. Then: stop, give the inputs back to their tracks,
        // remove the new lanes and return the error (void = every take runs).
        juce::var checkRecordingStarted (DawdContext& ctx)
        {
            auto& transport = ctx.edit->getTransport();
            const auto tracks = userTracks (*ctx.edit);
            juce::StringArray missing;

            for (auto& take : ctx.armedTakes)
            {
                bool runs = false;

                if (transport.isRecording())
                    for (auto* in : ctx.edit->getAllInputDevices())
                        runs = runs || (in->getTargets().contains (tracks[take.laneIndex]->itemID)
                                        && in->isRecording (tracks[take.laneIndex]->itemID));

                if (! runs)
                    missing.add (tracks[take.targetIndex]->getName());
            }

            if (missing.isEmpty())
                return {};

            const bool recording = transport.isRecording();
            transport.stop (true, false);
            disarmRecording (ctx);

            for (auto& take : ctx.armedTakes)
                for (auto* in : ctx.edit->getAllInputDevices())
                    if (in->getTargets().contains (tracks[take.laneIndex]->itemID))
                    {
                        [[maybe_unused]] auto res = in->setTarget (tracks[take.targetIndex]->itemID, false, nullptr, 0);
                        [[maybe_unused]] auto rm = in->removeTarget (tracks[take.laneIndex]->itemID, nullptr);
                    }

            for (auto& take : ctx.armedTakes)
                ctx.edit->deleteTrack (tracks[take.laneIndex]);

            ctx.armedTakes.clear();

            return resultObj (false, { { "error", ! recording ? juce::String ("cannot start recording")
                                                               : "cannot start recording: no take file for " + missing.joinIntoString (", ")
                                                                     + " (is the project folder writable?)" } });
        }

        // Multi-track record: one lane per target track, all assigned
        // devices run into their lanes — the first target lane replaces the
        // assignment (move), more are added (one device can feed several
        // tracks). Each lane activates its group; start position
        // and start apply to all at once. One ArmedTake entry
        // per lane — stopRecordingCollect collects all takes from them.
        juce::var startMultiRecord (DawdContext& ctx, double from, const juce::String& sectionName,
                                    std::vector<std::pair<te::InputDevice*, std::vector<te::AudioTrack*>>>& assigned)
        {
            auto& transport = ctx.edit->getTransport();
            ctx.armedTakes.clear();
            size_t lanes = 0;

            for (auto& [dev, groups] : assigned)
                lanes += groups.size();

            if (! roomForTracks (*ctx.edit, (int) lanes))
                return resultObj (false, { { "error", limitError (LimitKind::tracks) } });

            for (auto& [dev, groups] : assigned)
            {
                auto midi = dev->isMidi();
                dev->setEnabled (true);

                if (midi)
                    if (auto* mi = dynamic_cast<te::MidiInputDevice*> (dev))
                        mi->mergeRecordings = false;

                for (size_t j = 0; j < groups.size(); ++j)
                {
                    auto* group = groups[j];
                    auto* laneTrack = makeLaneTrack (*ctx.edit, *group);

                    // updateOutput starts the playback rebuild async — finish
                    // it synchronously and get the instance in the fresh
                    // context (the old context would capture twice)
                    juce::Timer::callPendingTimersSynchronously();
                    auto* instance = inputInstanceFor (ctx, dev);

                    if (instance == nullptr)
                        return resultObj (false, { { "error", "no input instance" } });

                    // First target lane replaces the assignment, more are
                    // added — one device can feed several tracks
                    if (auto res = instance->setTarget (laneTrack->itemID, j == 0, nullptr, 0); ! res)
                        return resultObj (false, { { "error", res.error() } });

                    instance->setRecordingEnabled (laneTrack->itemID, true);
                    activateLane (*ctx.edit, *laneTrack);
                    forgetLaneListening (ctx, *laneTrack);

                    ctx.armedTakes.push_back ({ (int) userTracks (*ctx.edit).size() - 1,
                                                (int) userTracks (*ctx.edit).indexOf (group),
                                                midi });
                }
            }

            ctx.engine->getDeviceManager().dispatchPendingUpdates();

            // No punch (since 2026-10-24): the recording starts at `from` and
            // runs until stop, also past the section end. The transport is
            // stopped, so the position takes effect cleanly.
            ctx.edit->recordingPunchInOut = false;
            transport.setPosition (te::TimePosition::fromSeconds (from));

            applyPendingArming (ctx);
            ctx.recordFrom = from;
            beginRecordedExpression (ctx);
            transport.record (false, false);

            if (auto failed = checkRecordingStarted (ctx); failed.isObject())
                return failed;

            restartLiveLoudness (ctx);   // integrated since recording start, main and tracks

            ctx.monitorOn = true;
            ctx.pendingTakeSection = sectionName;

            juce::Array<juce::var> takeList;

            for (auto& t : ctx.armedTakes)
                takeList.add (resultObj (true, {
                    { "track", t.laneIndex }, { "laneOf", t.targetIndex },
                    { "input", inputDisplayName (ctx, *assigned[0].first) },
                    { "type", t.midi ? "midi" : "audio" } }));

            return resultObj (true, { { "track", ctx.armedTakes[0].laneIndex },
                                      { "laneOf", ctx.armedTakes[0].targetIndex },
                                      { "input", inputDisplayName (ctx, *assigned[0].first) },
                                      { "type", ctx.armedTakes[0].midi ? "midi" : "audio" },
                                      { "section", sectionName },
                                      { "start", from },
                                      { "looping", (bool) transport.looping },
                                      { "takes", takeList } });
        }
    }

    juce::var opRecord (DawdContext& ctx, const juce::var& cmd)
    {
        auto& transport = ctx.edit->getTransport();
        auto on = cmd.getProperty ("on", {});
        auto start = on.isVoid() ? ! transport.isRecording() : (bool) on;

        // Tracks are audio or MIDI tracks. The type only applies to the
        // fallback when no track has an input assigned
        // (assignInput) — a new track then becomes a MIDI or audio track.
        auto type = cmd.getProperty ("type", "audio").toString();
        auto midi = type == "midi";

        if (type != "audio" && type != "midi")
            return resultObj (false, { { "error", "type must be audio or midi" } });

        // Section is required: the recording starts at its start, or at
        // start (seconds) / startBeat counted from there, and runs until stop
        // (also past the section end; auto-section on stop).
        te::MarkerClip* section = nullptr;
        auto sectionName = cmd.getProperty ("section", {}).toString();

        if (start && sectionName.isEmpty())
            return resultObj (false, { { "error", "no section" } });

        if (sectionName.isNotEmpty())
        {
            section = findSection (*ctx.edit, sectionName);

            if (section == nullptr)
                return resultObj (false, { { "error", "no such section: " + sectionName } });
        }

        if (start)
        {
            if (transport.isRecording())
                return resultObj (false, { { "error", "already recording" } });

            if (cmd.hasProperty ("start") && cmd.hasProperty ("startBeat"))
                return resultObj (false, { { "error", "use start (seconds) or startBeat, not both" } });

            const auto* place = cmd.hasProperty ("startBeat") ? "startBeat" : "start";
            const auto offset = (double) cmd.getProperty (place, 0.0);

            if (offset < 0.0)
                return resultObj (false, { { "error", juce::String (place) + " must be >= 0 (it counts from the start of section '" + sectionName + "')" } });

            const auto sectionStart = section->getPosition().getStart().inSeconds();

            // With the loop on the engine records from the loop start,
            // whatever the position is: the reply names the real start
            const double from = transport.looping ? transport.getLoopRange().getStart().inSeconds()
                                                  : sectionStart + (cmd.hasProperty ("startBeat") ? beatsToSeconds (*ctx.edit, sectionStart, offset) : offset);

            // Transport rolling? Stop it — the recording starts cleanly
            // from its place. In the middle of a run, takes stayed empty or
            // started at the playhead position (the playback context does not
            // contain the new lane fresh).
            if (transport.isPlaying())
                transport.stop (false, false);

            // Collect assigned inputs (assignInput) — they determine
            // the armed tracks (multi-track record). Without assignment
            // the fallback applies: type/track param and the default devices.
            ctx.edit->getTransport().ensureContextAllocated();
            auto context = ctx.edit->getTransport().getCurrentPlaybackContext();
            auto tracks = userTracks (*ctx.edit);

            std::vector<std::pair<te::InputDevice*, std::vector<te::AudioTrack*>>> assigned;

            for (auto in : context->getAllInputs())
            {
                std::vector<te::AudioTrack*> groups;

                // Push 2 pads without a connected Push 2: no input
                if (push2PadsIdle (in->getInputDevice().getName()))
                    continue;

                for (auto id : in->getTargets())
                    for (auto* t : tracks)
                        if (t->itemID == id)
                        {
                            auto* group = t;

                            if (auto* dest = laneGroupOf (*t))
                                group = dest;

                            if (std::find (groups.begin(), groups.end(), group) == groups.end())
                                groups.push_back (group);

                            break;
                        }

                if (! groups.empty())
                    assigned.push_back ({ &in->getInputDevice(), std::move (groups) });
            }

            if (! assigned.empty())
                return startMultiRecord (ctx, from, sectionName, assigned);

            auto* instance = armInputInstance (ctx, midi);

            if (instance == nullptr)
                return resultObj (false, { { "error", midi ? "no midi input device"
                                                           : "no audio input device" } });

            // Takes stay single clips (never merge into the existing clip) —
            // every recording into an occupied range becomes its own lane.
            if (midi)
                if (auto* mi = dynamic_cast<te::MidiInputDevice*> (&instance->getInputDevice()))
                    mi->mergeRecordings = false;

            // track given (track click in the UI): the recording goes into this
            // track. Otherwise take the existing target of the instance (monitor has
            // armed the track), otherwise the first matching track: audio -> first
            // track, MIDI -> first MIDI track, otherwise a new track.
            int trackIndex = -1;

            if (cmd.hasProperty ("track"))
                trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
            else
            {
                for (int i = 0; i < tracks.size(); ++i)
                    if (instance->getTargets().contains (tracks[i]->itemID))
                        { trackIndex = i; break; }

                if (trackIndex < 0 && ! tracks.isEmpty())
                {
                    if (! midi)
                        trackIndex = 0;
                    else
                        for (int i = 0; i < tracks.size(); ++i)
                            if (isMidiTrack (*tracks[i]))
                                { trackIndex = i; break; }
                }
            }

            bool newTrack = trackIndex < 0;

            if (newTrack)
                trackIndex = (int) tracks.size();

            if (trackIndex < 0 || trackIndex > tracks.size())
                return resultObj (false, { { "error", "no such track" } });

            // Before any change: the lane of the take, and the track if it is new
            if (! roomForTracks (*ctx.edit, trackIndex == tracks.size() ? 2 : 1))
                return resultObj (false, { { "error", limitError (LimitKind::tracks) } });

            auto* track = getOrInsertAudioTrackAt (*ctx.edit, trackIndex);

            if (track == nullptr)
                return resultObj (false, { { "error", "cannot create track" } });

            // New track from the recording: the type comes from the action choice
            // (a new MIDI track is unwired until it is routed)
            if (midi && newTrack)
                setTrackType (*ctx.edit, *track, true);

            // Target is a lane? The recording goes into the group (the
            // target track of the lane), not into a nesting.
            if (auto* dest = laneGroupOf (*track))
                track = dest;

            int targetIndex = trackIndex;

            // Every recording becomes its own lane: its own track whose
            // output runs into the target track — it sounds through its
            // processing (plugins, volume), which always applies later. The
            // track group track stays an empty bus (its content — e.g.
            // seed audio — keeps playing), the takes live in the lanes.
            {
                auto* laneTrack = makeLaneTrack (*ctx.edit, *track);

                // updateOutput starts the playback rebuild async — finish it
                // synchronously and get the instance of the new context,
                // otherwise the old context captures the recording twice
                juce::Timer::callPendingTimersSynchronously();
                instance = armInputInstance (ctx, midi);

                if (instance == nullptr)
                    return resultObj (false, { { "error", "no input device" } });

                track = laneTrack;
                trackIndex = (int) userTracks (*ctx.edit).size() - 1;
            }

            // Only one lane plays — the new lane activates the group,
            // the siblings are muted
            activateLane (*ctx.edit, *track);
            forgetLaneListening (ctx, *track);

            if (auto res = instance->setTarget (track->itemID, true, nullptr, 0); ! res)
                return resultObj (false, { { "error", res.error() } });

            // No punch (since 2026-10-24): start at `from`, the recording runs
            // until stop. The transport is stopped (above), so the position
            // takes effect cleanly.
            ctx.edit->recordingPunchInOut = false;
            transport.setPosition (te::TimePosition::fromSeconds (from));

            instance->setRecordingEnabled (track->itemID, true);
            ctx.armedTakes = { { trackIndex, targetIndex, midi } };   // before the timers in there run (Push2Control::retarget)
            applyPendingArming (ctx);
            ctx.recordFrom = from;
            beginRecordedExpression (ctx);
            transport.record (false, false);

            if (auto failed = checkRecordingStarted (ctx); failed.isObject())
                return failed;

            restartLiveLoudness (ctx);   // integrated since recording start, main and tracks

            ctx.pendingTakeSection = sectionName;
            ctx.monitorOn = true;

            return resultObj (true, { { "track", trackIndex },
                                      { "laneOf", targetIndex },
                                      { "input", inputDisplayName (ctx, instance->getInputDevice()) },
                                      { "type", midi ? "midi" : "audio" },
                                      { "section", sectionName },
                                      { "start", from },
                                      { "looping", (bool) transport.looping } });
        }

        if (! transport.isRecording())
        {
            // Diagnosis: if a
            // recording ended without record off, this shows where the transport is
            if (! ctx.armedTakes.empty())
                std::cerr << "[record] stop: not recording, " << ctx.armedTakes.size()
                          << " armed take(s), position " << transport.getPosition().inSeconds()
                          << " s, playing " << (int) transport.isPlaying() << "\n";

            // The engine stops the transport when a file cannot be written;
            // what it wrote until then is in the lanes: collect it, as an error
            if (! ctx.armedTakes.empty())
                return stopRecordingCollect (ctx);

            return resultObj (false, { { "error", "not recording" } });
        }

        // The play start only lands as playPending in the next audio block
        // at the playhead. If you stop before that, the following block still starts the
        // transport — then it keeps running without recording.
        if (auto* context = transport.getCurrentPlaybackContext())
            for (int i = 0; i < 50 && context->isPlayPending(); ++i)
                juce::Thread::sleep (10);

        auto res = stopRecordingCollect (ctx);

        // Nothing came in (a MIDI take without notes): the child node the
        // record start opened by auto-branch has no action — it goes again,
        // back to the parent node, together with the empty lane (track -1)
        if (auto removed = removeEmptyAutoNode (ctx); removed > 0)
        {
            res.getDynamicObject()->setProperty ("removedNode", removed);
            res.getDynamicObject()->setProperty ("track", -1);

            if (auto* list = res.getProperty ("takes", {}).getArray())
                for (auto& take : *list)
                    if (auto* o = take.getDynamicObject())
                        o->setProperty ("track", -1);

            return res;
        }

        // A 4OSC without MPE plays the recorded bends wrong
        if (auto* list = res.getProperty ("takes", {}).getArray())
            for (auto& take : *list)
                if (auto* lane = userTracks (*ctx.edit)[(int) take.getProperty ("track", -1)]; lane != nullptr && take.hasProperty ("expressionNotes"))
                    for (auto* clip : lane->getClips())
                        if (auto* mc = dynamic_cast<te::MidiClip*> (clip))
                            if (auto warning = mpeWarning (*ctx.edit, *lane, *mc); warning.isNotEmpty())
                                res.getDynamicObject()->setProperty ("warning", warning);

        scheduleTakeCheck (ctx, res);
        return res;
    }

    juce::var opArmTrack (DawdContext& ctx, const juce::var& cmd)
    {
        // Arm switch per track: armed = an input is assigned to the
        // track — record records all armed tracks at once
        // (audio and MIDI in parallel). on: the given device, otherwise the
        // existing assignment, otherwise the default device of the track type; a
        // new device replaces the previous one. off: remove the assignment.
        // A lane arms its group. No node action (like assignInput).
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto on = (bool) cmd.getProperty ("on", true);
        auto inputName = cmd.getProperty ("input", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* track = tracks[trackIndex];

        if (auto* dest = laneGroupOf (*track))
        {
            track = dest;
            trackIndex = tracks.indexOf (track);
        }

        bool midiTrack = isMidiTrack (*track);

        auto& dm = ctx.engine->getDeviceManager();
        ctx.edit->getTransport().ensureContextAllocated();
        auto context = ctx.edit->getTransport().getCurrentPlaybackContext();

        // Existing assignments of the track
        juce::StringArray current;

        for (auto in : context->getAllInputs())
            if (in->getTargets().contains (track->itemID))
                current.add (inputDisplayName (ctx, in->getInputDevice()));

        auto clear = [&]
        {
            for (auto in : context->getAllInputs())
                if (in->getTargets().contains (track->itemID))
                    [[maybe_unused]] auto res = in->removeTarget (track->itemID, nullptr);
        };

        if (! on)
        {
            clear();
            saveCurrentEdit (ctx);
            return resultObj (true, { { "track", trackIndex }, { "armed", false } });
        }

        if (inputName.isEmpty() && ! current.isEmpty())
            return resultObj (true, { { "track", trackIndex }, { "armed", true },
                                      { "input", current[0] },
                                      { "type", midiTrack ? "midi" : "audio" } });

        // Resolve the device: name or default of the track type
        te::InputDevice* dev = nullptr;

        if (inputName.isNotEmpty())
        {
            dev = findInputByName (ctx, inputName);

            if (dev == nullptr)
                return resultObj (false, { { "error", "no such input: " + inputName } });
        }
        else if (auto* inst = armInputInstance (ctx, midiTrack))
            dev = &inst->getInputDevice();

        if (dev == nullptr)
            return resultObj (false, { { "error", midiTrack ? "no midi input device"
                                                            : "no audio input device" } });

        dev->setEnabled (true);
        dm.dispatchPendingUpdates();
        clear();

        auto* instance = inputInstanceFor (ctx, dev);

        if (instance == nullptr)
            return resultObj (false, { { "error", "no input instance" } });

        if (auto res = instance->setTarget (track->itemID, false, nullptr, 0); ! res)
            return resultObj (false, { { "error", res.error() } });

        // If monitoring runs, the freshly armed track is heard right away
        if (ctx.monitorOn)
            dev->setMonitorMode (te::InputDevice::MonitorMode::on);

        saveCurrentEdit (ctx);
        return resultObj (true, { { "track", trackIndex }, { "armed", true },
                                  { "input", inputDisplayName (ctx, *dev) },
                                  { "type", dev->isMidi() ? "midi" : "audio" } });
    }

    juce::var opMonitor (DawdContext& ctx, const juce::var& cmd)
    {
        auto on = (bool) cmd.getProperty ("on", false);

        if (! on)
        {
            // Monitoring off: stop recording if active, clear
            // record-enabled, MonitorMode to automatic. Targets stay —
            // monitor on finds them again (otherwise a new track per toggle).
            auto& transport = ctx.edit->getTransport();

            if (transport.isRecording())
            {
                transport.stop (false, true);
                ctx.armedTakes.clear();
                ctx.pendingTakeSection = {};
            }

            auto& dm = ctx.engine->getDeviceManager();

            for (auto* wi : dm.getWaveInputDevices())
                if (wi->getMonitorMode() == te::InputDevice::MonitorMode::on)
                    wi->setMonitorMode (te::InputDevice::MonitorMode::automatic);

            for (auto mi : dm.getMidiInDevices())
                if (mi->getMonitorMode() == te::InputDevice::MonitorMode::on)
                    mi->setMonitorMode (te::InputDevice::MonitorMode::automatic);

            disarmRecording (ctx);
            ctx.monitorOn = false;
            return resultObj (true, { { "monitor", false } });
        }

        // armed: hear all armed tracks (both types) — the path of the
        // single monitor button; the assignments stay as they are
        if ((bool) cmd.getProperty ("armed", false))
        {
            ctx.edit->getTransport().ensureContextAllocated();
            auto context = ctx.edit->getTransport().getCurrentPlaybackContext();
            juce::StringArray devices;

            for (auto in : context->getAllInputs())
                if (! in->getTargets().isEmpty())
                {
                    in->getInputDevice().setMonitorMode (te::InputDevice::MonitorMode::on);
                    devices.addIfNotAlreadyThere (inputDisplayName (ctx, in->getInputDevice()));
                }

            if (devices.isEmpty())
                return resultObj (false, { { "error", "no armed track" } });

            juce::Array<juce::var> list;

            for (auto& d : devices)
                list.add (d);

            ctx.monitorOn = true;
            return resultObj (true, { { "monitor", true }, { "inputs", list } });
        }

        auto type = cmd.getProperty ("type", "midi").toString();
        auto midi = type == "midi";

        if (type != "audio" && type != "midi")
            return resultObj (false, { { "error", "type must be audio or midi" } });

        auto* instance = armInputInstance (ctx, midi);

        if (instance == nullptr)
            return resultObj (false, { { "error", midi ? "no midi input device"
                                                       : "no audio input device" } });

        auto tracks = userTracks (*ctx.edit);

        // Take the existing target of the instance (monitor/record set it),
        // otherwise create a new track (MIDI unwired until it is routed).
        int trackIndex = -1;

        for (int i = 0; i < tracks.size(); ++i)
            if (instance->getTargets().contains (tracks[i]->itemID))
                { trackIndex = i; break; }

        if (trackIndex < 0)
            trackIndex = (int) tracks.size();

        if (trackIndex < 0 || trackIndex > tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* track = getOrInsertAudioTrackAt (*ctx.edit, trackIndex);

        if (track == nullptr)
            return resultObj (false, { { "error", "cannot create track" } });

        if (midi && trackIndex == (int) tracks.size())
            setTrackType (*ctx.edit, *track, true);

        if (auto res = instance->setTarget (track->itemID, true, nullptr, 0); ! res)
            return resultObj (false, { { "error", res.error() } });

        instance->getInputDevice().setMonitorMode (te::InputDevice::MonitorMode::on);

        ctx.monitorOn = true;
        saveCurrentEdit (ctx);
        return resultObj (true, { { "monitor", true }, { "track", trackIndex },
                                  { "input", inputDisplayName (ctx, instance->getInputDevice()) } });
    }

    juce::var opInputGain (DawdContext& ctx, const juce::var& cmd)
    {
        // Input gain of the wave input in dB — level before monitor and recording.
        auto db = (double) cmd.getProperty ("db", 0.0);

        if (auto* dev = ctx.engine->getDeviceManager().getDefaultWaveInDevice())
            dev->setInputGainDb ((float) db);

        return resultObj (true, { { "inputGain", db } });
    }

    juce::var opListInputs (DawdContext& ctx, const juce::var&)
    {
        // Available inputs (wave + midi) and their track assignments —
        // the collect choice for it (assignInput, multi-track record).
        return resultObj (true, { { "inputs", enumerateInputs (ctx) } });
    }

    juce::var opAssignInput (DawdContext& ctx, const juce::var& cmd)
    {
        // Assign an input device (name from listInputs) to a track — the
        // recording then takes all tracks with an assignment at once
        // (multi-track record). One device can feed several tracks.
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto inputName = cmd.getProperty ("input", {}).toString();

        // From the routing matrix (connect {from: "in:<name>", to}): the
        // target must be a track, not a lane, not frozen; twice = error
        if (cmd.hasProperty ("targetError"))
            return resultObj (false, { { "error", cmd.getProperty ("targetError", {}).toString() } });

        if (inputName.isEmpty())
            return resultObj (false, { { "error", "no input name" } });

        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        if ((bool) cmd.getProperty ("edge", false))
        {
            auto node = findRouteNode (*ctx.edit, "t" + juce::String (trackIndex));

            if (node.error.isNotEmpty())
                return resultObj (false, { { "error", node.error } });

            if (findInputByName (ctx, inputName) == nullptr)
                return resultObj (false, { { "error", "no such input: " + inputName } });

            for (auto& in : enumerateInputs (ctx))
                if (in.getProperty ("name", {}).toString() == inputName)
                    if (auto* idx = in.getProperty ("tracks", {}).getArray(); idx != nullptr && idx->contains (trackIndex))
                        return resultObj (false, { { "error", "already connected" } });
        }

        auto& dm = ctx.engine->getDeviceManager();
        te::InputDevice* dev = nullptr;

        dev = findInputByName (ctx, inputName);

        if (dev == nullptr)
            return resultObj (false, { { "error", "no such input: " + inputName } });

        dev->setEnabled (true);
        dm.dispatchPendingUpdates();

        auto* instance = inputInstanceFor (ctx, dev);

        if (instance == nullptr)
            return resultObj (false, { { "error", "no input instance" } });

        // move=false: add, a device keeps its other targets
        if (auto res = instance->setTarget (tracks[trackIndex]->itemID, false, nullptr, 0); ! res)
            return resultObj (false, { { "error", res.error() } });

        saveCurrentEdit (ctx);
        return resultObj (true, { { "track", trackIndex }, { "input", inputName },
                                  { "type", dev->isMidi() ? "midi" : "audio" } });
    }

    juce::var opClearInput (DawdContext& ctx, const juce::var& cmd)
    {
        // Remove all assignments of a track — it is no longer
        // armed by the recording.
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto tracks = userTracks (*ctx.edit);

        if (cmd.hasProperty ("targetError"))
            return resultObj (false, { { "error", cmd.getProperty ("targetError", {}).toString() } });

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        // input: only this one (the cell of the routing matrix), else all
        const auto only = cmd.getProperty ("input", {}).toString();
        te::InputDevice* onlyDevice = nullptr;

        if (only.isNotEmpty() && (onlyDevice = findInputByName (ctx, only)) == nullptr)
            return resultObj (false, { { "error", "no such input: " + only } });

        ctx.edit->getTransport().ensureContextAllocated();
        auto context = ctx.edit->getTransport().getCurrentPlaybackContext();

        juce::Array<juce::var> cleared;

        for (auto in : context->getAllInputs())
            if (in->getTargets().contains (tracks[trackIndex]->itemID)
                && (onlyDevice == nullptr || &in->getInputDevice() == onlyDevice))
            {
                if (auto res = in->removeTarget (tracks[trackIndex]->itemID, nullptr); res.failed())
                    return resultObj (false, { { "error", res.getErrorMessage() } });

                cleared.add (inputDisplayName (ctx, in->getInputDevice()));
            }

        if (onlyDevice != nullptr && cleared.isEmpty())
            return resultObj (false, { { "error", "not connected" } });

        saveCurrentEdit (ctx);
        return resultObj (true, { { "track", trackIndex }, { "cleared", cleared } });
    }

    namespace
    {
        // Active system input: dawd opens ALSA "default" — which microphone
        // is behind it (internal mic, USB interface) only PipeWire knows.
        // wpctl description instead of an own PipeWire binding; if wpctl is missing,
        // the name stays empty (the UI then shows only dawd's device name).
        juce::String querySystemSource()
        {
            juce::ChildProcess proc;

            if (! proc.start ({ "wpctl", "inspect", "@DEFAULT_AUDIO_SOURCE@" }))
                return {};

            auto output = proc.readAllProcessOutput();
            proc.waitForProcessToFinish (2000);

            // wpctl lines carry escape dots/spaces before the key —
            // contains instead of startsWith; priority: description, nick, name
            for (auto key : { "node.description", "node.nick", "node.name" })
                for (auto& line : juce::StringArray::fromLines (output))
                    if (line.contains (key))
                        return line.fromFirstOccurrenceOf ("=", false, false).trim().unquoted();

            return {};
        }
    }

    juce::var opInputLevel (DawdContext& ctx, const juce::var&)
    {
        // Live level of the input for the audio node display (display poll,
        // not in the event log). The LevelMeasurer is fed by the audio callback of the
        // wave input — also without monitoring.
        auto* device = ctx.engine->getDeviceManager().getDefaultWaveInDevice();

        if (device != nullptr && device != ctx.inputMeterDevice)
        {
            device->levelMeasurer.addClient (ctx.inputMeter);
            ctx.inputMeterDevice = device;
        }

        float level = -100.0f;

        if (device != nullptr)
            for (int chan = 0; chan < 2; ++chan)
                level = juce::jmax (level, ctx.inputMeter.getAndClearAudioLevel (chan).dB);

        auto now = juce::Time::currentTimeMillis();

        if (now - ctx.systemSourceTime > 3000)
        {
            ctx.systemSource = querySystemSource();
            ctx.systemSourceTime = now;
        }

        return resultObj (true, { { "device", device != nullptr ? inputDisplayName (ctx, *device) : juce::String() },
                                  { "system", ctx.systemSource },
                                  { "level", (double) level },
                                  { "monitoring", ctx.monitorOn },
                                  { "recording", isRecording (ctx) } });
    }

    juce::var opLastTake (DawdContext& ctx, const juce::var&)
    {
        for (auto it = ctx.recordedTakes.rbegin(); it != ctx.recordedTakes.rend(); ++it)
        {
            juce::Array<juce::var> files;
            int notes = 0;

            for (auto id : *it)
                for (auto* track : userTracks (*ctx.edit))
                    if (auto* clip = track->findClipForID (id))
                    {
                        if (auto* mc = dynamic_cast<te::MidiClip*> (clip))
                        {
                            notes += mc->getSequence().getNumNotes();
                        }
                        else if (auto f = clip->getCurrentSourceFile(); f.existsAsFile())
                        {
                            files.add (f.getFullPathName());
                        }

                        break;
                    }

            if (! files.isEmpty() || notes > 0)
                return resultObj (true, { { "files", files }, { "notes", notes } });
        }

        return resultObj (false, { { "error", "no recorded take" } });
    }

    namespace
    {
        // Add the auto-section to the response (void = none was created)
        juce::var withAutoSection (juce::var res, const juce::var& newSection)
        {
            if (! newSection.isVoid())
                res.getDynamicObject()->setProperty ("autoSection", newSection);

            return res;
        }
    }

    juce::var opDeleteClip (DawdContext& ctx, const juce::var& cmd)
    {
        // Delete a clip at the current node — the way without treeReset (that
        // throws away all actions at the node). Addressing: track + name from
        // state.trackList.
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();

        if (name.isEmpty())
            return resultObj (false, { { "error", "no clip name" } });

        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* clip = findClipByName (*tracks[trackIndex], name);

        if (clip == nullptr)
            return resultObj (false, { { "error", "no such clip: " + name } });

        auto clipStart = clip->getPosition().getStart().inSeconds();
        auto clipState = clip->state.createCopy();
        auto trackId = tracks[trackIndex]->itemID;
        clip->removeFromParent();
        saveCurrentEdit (ctx);

        // Action at the node — the take data (section, track) derive from
        // the params, the plus stays preselected on the section.
        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);
        params->setProperty ("section", sectionAt (*ctx.edit, clipStart));
        auto actionId = recordNodeAction (ctx, "process", "deleteClip", juce::var (params));

        // For undoDelete: remember the clip state, the action id is the token
        // (a few steps are enough — the UI offers undo only briefly)
        ctx.deletedClips.push_back ({ actionId, trackId, clipState });

        if (ctx.deletedClips.size() > 20)
            ctx.deletedClips.erase (ctx.deletedClips.begin());

        return resultObj (true, { { "track", trackIndex }, { "name", name }, { "undo", actionId } });
    }

    juce::var opUndoDelete (DawdContext& ctx, const juce::var& cmd)
    {
        // Bring back a deleted clip: token = action id of deleteClip.
        // Only valid in the loaded edit at the current node and as long as the
        // action is still there — otherwise there is nothing to take back.
        auto token = (int) (double) cmd.getProperty ("undo", 0.0);
        auto it = std::find_if (ctx.deletedClips.begin(), ctx.deletedClips.end(),
                                [token] (const DeletedClip& d) { return d.actionId == token; });

        if (token <= 0 || it == ctx.deletedClips.end())
            return resultObj (false, { { "error", "nothing to undo" } });

        te::AudioTrack* track = nullptr;
        int trackIndex = 0;

        for (auto* t : userTracks (*ctx.edit))
        {
            if (t->itemID == it->trackId) { track = t; break; }
            ++trackIndex;
        }

        if (track == nullptr)
            return resultObj (false, { { "error", "track is gone" } });

        if (! removeNodeAction (ctx, token))
            return resultObj (false, { { "error", "nothing to undo" } });

        auto name = it->state.getProperty (te::IDs::name).toString();
        track->state.addChild (it->state, -1, nullptr);
        ctx.deletedClips.erase (it);

        // A linked clip comes back with what the others play now
        if (auto* back = findClipByName (*track, name))
            if (auto linked = linkedClips (*back); ! linked.isEmpty())
                AliasEdit (*linked[0]).apply();

        saveCurrentEdit (ctx);

        // If the delete created a node via auto-branch and it is now
        // empty again, it disappears — back to the parent node
        auto r = resultObj (true, { { "track", trackIndex }, { "name", name } });

        if (auto removed = removeEmptyAutoNode (ctx); removed > 0)
            r.getDynamicObject()->setProperty ("removedNode", removed);

        return r;
    }

    namespace
    {
        // Copies from duplicateClip share a pattern, but not the notes:
        // an edit on one clip leaves the others as they are (field test 3) —
        // hint with the names of the siblings, empty without pattern
        juce::String patternHint (te::AudioTrack& track, te::MidiClip& clip, const juce::String& how)
        {
            auto pattern = clip.state.getProperty ("dawdPattern").toString();

            if (pattern.isEmpty())
                return {};

            juce::StringArray others;
            const auto linked = linkedClips (clip);

            for (auto* c : track.getClips())
                if (c != &clip && c->state.getProperty ("dawdPattern").toString() == pattern
                    && ! linked.contains (c))   // linked copies follow
                    others.add (c->getName());

            if (others.isEmpty())
                return {};

            return juce::String (others.size()) + " other clip(s) of pattern '" + pattern + "' keep their old notes ("
                   + others.joinIntoString (", ") + juce::String::fromUTF8 (") — copies are independent; ") + how;
        }
    }

    juce::var opSetMidiNotes (DawdContext& ctx, const juce::var& cmd)
    {
        // Replace the notes of a MIDI clip (piano roll): notes as for
        // addMidiClip — seconds or beats relative to the clip start. The clip
        // grows with them when notes reach past its end (never past the
        // next clip of the lane, but past section boundaries —
        // behind the last one an auto-section grows), but does not
        // shrink. copies: true = all clips of the same
        // pattern (original and copies from duplicateClip) on the track.
        // Consecutive calls on the same clip are one action.
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* mc = dynamic_cast<te::MidiClip*> (findClipByName (*tracks[trackIndex], name));

        if (mc == nullptr)
            return resultObj (false, { { "error", "no such MIDI clip: " + name } });

        auto notesVar = cmd.getProperty ("notes", {});

        if (! notesVar.isArray())
            return resultObj (false, { { "error", "no notes" } });

        juce::Array<te::MidiClip*> targets { mc };
        if (auto e = copiesError (cmd); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        const bool copies = (bool) cmd.getProperty ("copies", false);

        if (copies)
        {
            auto pattern = mc->state.getProperty ("dawdPattern").toString();

            if (pattern.isEmpty())
                return resultObj (false, { { "error", "clip has no copies (copies: true needs a clip from duplicateClip or its original)" } });

            for (auto* c : tracks[trackIndex]->getClips())
                if (auto* other = dynamic_cast<te::MidiClip*> (c); other != nullptr && other != mc
                    && other->state.getProperty ("dawdPattern").toString() == pattern)
                    targets.add (other);

            dropLinkedTargets (targets);
        }

        // Replace only a range (fromBeat/toBeat, beats from clip start):
        // notes that start there are dropped, the new ones must start
        // there, the rest stays (field test 1c: 136 notes for one
        // change in one bar)
        const bool ranged = cmd.hasProperty ("fromBeat") || cmd.hasProperty ("toBeat");
        const double fromBeat = (double) cmd.getProperty ("fromBeat", 0.0);
        const double toBeat = (double) cmd.getProperty ("toBeat", 1.0e9);

        if (ranged && (fromBeat < 0.0 || toBeat <= fromBeat))
            return resultObj (false, { { "error", "need 0 <= fromBeat < toBeat" } });

        auto checkRange = [&] (const juce::MidiMessageSequence& seq, double clipStart) -> juce::String
        {
            if (! ranged)
                return {};

            const double rs = beatsToSeconds (*ctx.edit, clipStart, fromBeat) - 1.0e-6;
            const double re = toBeat >= 1.0e8 ? 1.0e12 : beatsToSeconds (*ctx.edit, clipStart, toBeat) - 1.0e-6;
            int n = 0;

            for (int i = 0; i < seq.getNumEvents(); ++i)
                if (auto& m = seq.getEventPointer (i)->message; m.isNoteOn())
                {
                    ++n;

                    if (m.getTimeStamp() < rs || m.getTimeStamp() >= re)
                        return "note " + juce::String (n) + " starts outside fromBeat..toBeat";
                }

            return {};
        };

        // Convert beats per clip (the tempo can change between the copies)
        struct Applied { int beyondEnd = 0, replaced = 0; juce::String limitedBy; bool grew = false; };

        auto apply = [&] (te::MidiClip& clip, Applied& out) -> juce::String
        {
            auto pos = clip.getPosition();
            auto start = pos.getStart().inSeconds();
            juce::MidiMessageSequence seq;
            double notesEnd = 0.0;
            std::vector<NoteExpression> expression;

            if (auto err = parseNotes (*ctx.edit, notesVar, start, seq, notesEnd, nullptr, &expression); err.isNotEmpty())
                return err;

            if (auto err = checkRange (seq, start); err.isNotEmpty())
                return err;

            // Grow only up to the next clip of the lane (never past it,
            // field test 1b: the clip overlapped its successor)
            const auto oldLength = pos.getLength().inSeconds();

            if (start + notesEnd > pos.getEnd().inSeconds() + 0.001)
            {
                auto end = start + notesEnd;

                if (auto* ct = dynamic_cast<te::ClipTrack*> (clip.getTrack()))
                    for (auto* c : ct->getClips())
                        if (c != &clip && c->getPosition().getStart().inSeconds() > start + 1.0e-6
                            && c->getPosition().getStart().inSeconds() < end)
                        {
                            end = c->getPosition().getStart().inSeconds();
                            out.limitedBy = "next clip " + c->getName();
                        }

                if (end > pos.getEnd().inSeconds())
                    clip.setEnd (te::TimePosition::fromSeconds (end), true);   // offset stays
            }

            out.grew = clip.getPosition().getLength().inSeconds() > oldLength + 1.0e-6;

            for (int i = 0; i < seq.getNumEvents(); ++i)
                if (auto* e = seq.getEventPointer (i); e->message.isNoteOn()
                    && e->message.getTimeStamp() >= clip.getPosition().getLength().inSeconds() - 1.0e-6)
                    ++out.beyondEnd;

            if (ranged)
            {
                juce::Array<te::MidiNote*> drop;

                for (auto* n : clip.getSequence().getNotes())
                {
                    auto b = secondsToBeats (*ctx.edit, start, n->getEditStartTime (clip).inSeconds() - start);

                    if (b >= fromBeat - 1.0e-6 && b < toBeat - 1.0e-6)
                        drop.add (n);
                }

                for (auto* n : drop)
                    clip.getSequence().removeNote (*n, nullptr);

                out.replaced = drop.size();
            }
            else if (aliasIdOf (clip).isNotEmpty())
            {
                // Linked: notes this clip hides (before its start, behind its
                // end) may sound in a longer copy - they stay. Behind the end
                // only if the new notes do not reach there themselves
                const auto clipEnd = clip.getPosition().getLength().inSeconds();
                juce::Array<te::MidiNote*> drop;

                for (auto* n : clip.getSequence().getNotes())
                    if (auto t = n->getEditStartTime (clip).inSeconds() - start;
                        t >= -0.0005 && (t < clipEnd - 0.0005 || out.beyondEnd > 0))
                        drop.add (n);

                for (auto* n : drop)
                    clip.getSequence().removeNote (*n, nullptr);
            }
            else
                clip.getSequence().removeAllNotes (nullptr);   // controllers and pitch bend stay

            mergeNotesRelative (clip, seq);
            attachNoteExpression (clip, expression);
            clip.state.removeProperty (transposeProp, nullptr);   // new notes are absolute
            return {};
        };

        // First check all (same notes, only errors in the list) — the
        // first error aborts before any change
        juce::MidiMessageSequence probe;
        {
            double probeEnd = 0.0;

            if (auto err = parseNotes (*ctx.edit, notesVar, mc->getPosition().getStart().inSeconds(), probe, probeEnd); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            if (auto err = checkRange (probe, mc->getPosition().getStart().inSeconds()); err.isNotEmpty())
                return resultObj (false, { { "error", err } });
        }

        Applied first;
        int beyondTotal = 0;
        juce::StringArray updated, linked;

        for (auto* clip : targets)
        {
            Applied a;
            AliasEdit alias (*clip);

            if (auto err = apply (*clip, a); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            if (clip == mc)
                first = a;

            beyondTotal += a.beyondEnd;
            updated.add (clip->getName());
            linked.addArray (alias.apply());
        }

        auto newSection = autoSection (*ctx.edit);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);
        params->setProperty ("notes", mc->getSequence().getNumNotes());

        if (copies)
            params->setProperty ("copies", updated.size() - 1);

        recordNodeAction (ctx, "process", "setMidiNotes", juce::var (params), {}, true);
        recordAutoSection (ctx, newSection);

        auto r = resultObj (true, { { "track", trackIndex }, { "name", name },
                                    { "notes", mc->getSequence().getNumNotes() },
                                    { "length", mc->getPosition().getLength().inSeconds() }, { "grew", first.grew },
                                    { "content", clipContentId (*mc) } });

        if (copies)
            r.getDynamicObject()->setProperty ("updated", juce::var (updated));

        addLinked (r, linked);

        if (ranged)
            r.getDynamicObject()->setProperty ("replaced", first.replaced);

        if (! newSection.isVoid())
            r.getDynamicObject()->setProperty ("autoSection", newSection);

        juce::StringArray warnings;

        if (beyondTotal > 0)
            warnings.add (juce::String (beyondTotal) + " note(s) start after the clip end and stay silent"
                          + (first.limitedBy.isNotEmpty() ? " (clip limited by " + first.limitedBy + ")" : juce::String()));

        if (auto mono = monoWarning (*ctx.edit, *tracks[trackIndex], probe); mono.isNotEmpty())
            warnings.add (mono);

        if (auto mpe = mpeWarning (*ctx.edit, *tracks[trackIndex], *mc); mpe.isNotEmpty())
            warnings.add (mpe);

        if (mc->getMPEMode())
            r.getDynamicObject()->setProperty ("mpe", true);

        if (! warnings.isEmpty())
            r.getDynamicObject()->setProperty ("warning", warnings.joinIntoString ("; "));

        if (! copies)
            if (auto hint = patternHint (*tracks[trackIndex], *mc, "setMidiNotes {..., copies: true} writes the notes into all of them"); hint.isNotEmpty())
                r.getDynamicObject()->setProperty ("hint", hint);

        return r;
    }

    // Change single notes without sending the list again (field test 1e:
    // 127 drum notes sent in full five times to make ghost snares
    // louder). edits: [{pitch, beat (beats from clip start, +-1/32) | beat
    // + toBeat (all of this pitch in the range), velocity?, beats?,
    // toPitch?, moveTo?, delete?}], add: notes as for setMidiNotes. First
    // check everything: an entry without a match changes nothing. toBeat is the
    // search range, moveTo the target (beat from clip start) of a single
    // note (field test 1f-1k: agents took toBeat for the target).
    juce::var opEditNotes (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* mc = dynamic_cast<te::MidiClip*> (findClipByName (*tracks[trackIndex], name));

        if (mc == nullptr)
            return resultObj (false, { { "error", "no such MIDI clip: " + name } });

        auto* edits = cmd.getProperty ("edits", {}).getArray();
        auto addVar = cmd.getProperty ("add", {});

        if ((edits == nullptr || edits->isEmpty()) && ! addVar.isArray())
            return resultObj (false, { { "error", "need edits: [{pitch, beat, velocity? | beats? | toPitch? | moveTo? | delete? | bend? | pressure? | slide?}] or add: [notes]" } });

        const double start = mc->getPosition().getStart().inSeconds();
        auto beatOf = [&] (te::MidiNote& n) { return secondsToBeats (*ctx.edit, start, n.getEditStartTime (*mc).inSeconds() - start); };
        const double clipBeats = secondsToBeats (*ctx.edit, start, mc->getPosition().getLength().inSeconds());
        std::vector<std::pair<te::MidiNote*, juce::var>> todo;

        if (edits != nullptr)
            for (int i = 0; i < edits->size(); ++i)
            {
                const auto& e = edits->getReference (i);
                const auto where = "edit " + juce::String (i + 1) + ": ";

                if (! e.hasProperty ("pitch") || ! e.hasProperty ("beat"))
                    return resultObj (false, { { "error", where + "needs pitch and beat" } });

                const int pitch = (int) e.getProperty ("pitch", -1);
                const double b0 = (double) e.getProperty ("beat", 0.0);
                const double b1 = e.hasProperty ("toBeat") ? (double) e.getProperty ("toBeat", 0.0) : b0;

                if (b1 < b0)
                    return resultObj (false, { { "error", where + juce::String::fromUTF8 ("toBeat must be >= beat (toBeat ends the search range — to move a note use moveTo)") } });

                if (e.hasProperty ("velocity") && ((int) e.getProperty ("velocity", 0) < 1 || (int) e.getProperty ("velocity", 0) > 127))
                    return resultObj (false, { { "error", where + "velocity must be 1..127" } });

                if (e.hasProperty ("beats") && (double) e.getProperty ("beats", 0.0) <= 0.0)
                    return resultObj (false, { { "error", where + "beats must be > 0" } });

                if (e.hasProperty ("toPitch") && ((int) e.getProperty ("toPitch", -1) < 0 || (int) e.getProperty ("toPitch", -1) > 127))
                    return resultObj (false, { { "error", where + "toPitch must be 0..127" } });

                if (e.hasProperty ("moveTo") && ((double) e.getProperty ("moveTo", 0.0) < 0.0 || (double) e.getProperty ("moveTo", 0.0) >= clipBeats))
                    return resultObj (false, { { "error", where + "moveTo must be 0.." + juce::String (clipBeats, 2) + " (beats from the clip start, inside the clip)" } });

                int found = 0;

                for (auto* n : mc->getSequence().getNotes())
                {
                    const double b = beatOf (*n);

                    if (n->getNoteNumber() == pitch && b >= b0 - 1.0 / 32.0 && b <= b1 + 1.0 / 32.0)
                    {
                        // MPE expression: points must lie inside the note (new length if beats is given)
                        ExpressionDims dims;
                        const double noteBeats = e.hasProperty ("beats") ? (double) e.getProperty ("beats", 1.0) : n->getLengthBeats().inBeats();

                        if (auto err = parseExpressionFields (e, noteBeats, dims); err.isNotEmpty())
                            return resultObj (false, { { "error", where + err } });

                        todo.push_back ({ n, e });
                        ++found;
                    }
                }

                if (found == 0)
                    return resultObj (false, { { "error", where + "no note " + juce::String (pitch) + " at beat " + juce::String (b0)
                                                              + (e.hasProperty ("toBeat") ? ".." + juce::String (b1) : juce::String()) } });

                if (found > 1 && e.hasProperty ("moveTo"))
                    return resultObj (false, { { "error", where + "moveTo needs exactly one note, found " + juce::String (found) + juce::String::fromUTF8 (" — give one beat, no toBeat range") } });
            }

        juce::MidiMessageSequence addSeq;
        double addEnd = 0.0;
        std::vector<NoteExpression> addExpression;

        if (addVar.isArray())
            if (auto err = parseNotes (*ctx.edit, addVar, start, addSeq, addEnd, nullptr, &addExpression); err.isNotEmpty())
                return resultObj (false, { { "error", "add: " + err } });

        AliasEdit alias (*mc);
        int changed = 0, deleted = 0;
        juce::Array<te::MidiNote*> drop;

        for (auto& [n, e] : todo)
        {
            if ((bool) e.getProperty ("delete", false))
            {
                drop.addIfNotAlreadyThere (n);
                continue;
            }

            if (e.hasProperty ("velocity"))
                n->setVelocity ((int) e.getProperty ("velocity", 100), nullptr);

            if (e.hasProperty ("beats"))
                n->setStartAndLength (n->getStartBeat(), te::BeatDuration::fromBeats ((double) e.getProperty ("beats", 1.0)), nullptr);

            if (e.hasProperty ("toPitch"))
                n->setNoteNumber ((int) e.getProperty ("toPitch", 60), nullptr);

            if (e.hasProperty ("moveTo"))
                n->setStartAndLength (n->getStartBeat() + te::BeatDuration::fromBeats ((double) e.getProperty ("moveTo", 0.0) - beatOf (*n)),
                                      n->getLengthBeats(), nullptr);

            ExpressionDims dims;
            parseExpressionFields (e, 1.0e9, dims);   // checked above
            setNoteExpression (*n, dims);

            ++changed;
        }

        for (auto* n : drop)
        {
            mc->getSequence().removeNote (*n, nullptr);
            ++deleted;
        }

        if (addSeq.getNumEvents() > 0)
            mergeNotesRelative (*mc, addSeq);

        attachNoteExpression (*mc, addExpression);   // also updates the MPE playback after edits
        const auto linked = alias.apply();
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);
        params->setProperty ("notes", mc->getSequence().getNumNotes());
        recordNodeAction (ctx, "process", "setMidiNotes", juce::var (params), {}, true);

        auto r = resultObj (true, { { "track", trackIndex }, { "name", name }, { "changed", changed }, { "deleted", deleted },
                                    { "added", addSeq.getNumEvents() / 2 }, { "notes", mc->getSequence().getNumNotes() } });

        addLinked (r, linked);

        if (mc->getMPEMode())
            r.getDynamicObject()->setProperty ("mpe", true);

        if (auto mpe = mpeWarning (*ctx.edit, *tracks[trackIndex], *mc); mpe.isNotEmpty())
            r.getDynamicObject()->setProperty ("warning", mpe);

        if (auto hint = patternHint (*tracks[trackIndex], *mc, "editNotes changes this clip only, setMidiNotes {..., copies: true} writes all of them"); hint.isNotEmpty())
            r.getDynamicObject()->setProperty ("hint", hint);

        return r;
    }

    // Set the controller curve of a MIDI clip (mod wheel, expression,
    // sustain, pitch bend): controller = CC number 0..127 or "pitchBend",
    // points [{beat (from clip start, inside the clip), value}] — CC 0..127,
    // pitchBend -8192..8191 (0 = centre). Replaces all events of this
    // controller in the clip, with fromBeat/toBeat only those in this range
    // (the new points must lie there); points [] deletes. One curve
    // per call like setAutomation; follow-up calls on the same clip are
    // one action. copies: true = all clips of the same pattern as with
    // setMidiNotes. Read: clipNotes (controllers).
    juce::var opSetControllers (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* mc = dynamic_cast<te::MidiClip*> (findClipByName (*tracks[trackIndex], name));

        if (mc == nullptr)
            return resultObj (false, { { "error", "no such MIDI clip: " + name } });

        auto cv = cmd.getProperty ("controller", {});
        int type = -1;

        if (cv.toString() == "pitchBend")
            type = te::MidiControllerEvent::pitchWheelType;
        else if ((cv.isInt() || cv.isInt64() || cv.isDouble()) && (double) cv == std::floor ((double) cv) && (double) cv >= 0.0 && (double) cv <= 127.0)
            type = (int) cv;
        else if (cv.isString())
        {
            // Name of the controller on the external device of the track
            auto* external = externalMidiOf (*ctx.edit, *tracks[trackIndex]);
            juce::StringArray known;

            if (external != nullptr)
                for (auto& [cc, ccName] : external->controllerNames())
                {
                    known.add (ccName);

                    if (ccName.equalsIgnoreCase (cv.toString().trim()))
                        type = cc;
                }

            if (type < 0 && ! known.isEmpty())
                return resultObj (false, { { "error", "no controller named \"" + cv.toString() + "\" on the device of this track (names: "
                                                      + known.joinIntoString (", ") + "; else a CC number 0..127 or \"pitchBend\")" } });

            if (type >= 0)
                cv = type;
        }

        if (type < 0)
            return resultObj (false, { { "error", juce::String::fromUTF8 ("controller must be a CC number 0..127 (1 mod wheel, 11 expression, 64 sustain …) or \"pitchBend\"") } });

        const bool bend = type == te::MidiControllerEvent::pitchWheelType;
        auto* points = cmd.getProperty ("points", {}).getArray();

        if (points == nullptr)
            return resultObj (false, { { "error", "need points: [{beat, value}] ([] clears the controller)" } });

        juce::Array<te::MidiClip*> targets { mc };
        if (auto e = copiesError (cmd); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        const bool copies = (bool) cmd.getProperty ("copies", false);

        if (copies)
        {
            auto pattern = mc->state.getProperty ("dawdPattern").toString();

            if (pattern.isEmpty())
                return resultObj (false, { { "error", "clip has no copies (copies: true needs a clip from duplicateClip or its original)" } });

            for (auto* c : tracks[trackIndex]->getClips())
                if (auto* other = dynamic_cast<te::MidiClip*> (c); other != nullptr && other != mc
                    && other->state.getProperty ("dawdPattern").toString() == pattern)
                    targets.add (other);

            dropLinkedTargets (targets);
        }

        const bool ranged = cmd.hasProperty ("fromBeat") || cmd.hasProperty ("toBeat");
        const double fromBeat = (double) cmd.getProperty ("fromBeat", 0.0);
        const double toBeat = (double) cmd.getProperty ("toBeat", 1.0e9);

        if (ranged && (fromBeat < 0.0 || toBeat <= fromBeat))
            return resultObj (false, { { "error", "need 0 <= fromBeat < toBeat" } });

        // The points must fit into every target clip (copies can be shorter)
        double clipBeats = 1.0e9;

        for (auto* clip : targets)
            clipBeats = juce::jmin (clipBeats, secondsToBeats (*ctx.edit, clip->getPosition().getStart().inSeconds(),
                                                               clip->getPosition().getLength().inSeconds()));

        const int lo = bend ? -8192 : 0, hi = bend ? 8191 : 127;
        std::vector<std::pair<double, int>> todo;

        // First check everything — an error changes nothing
        for (int i = 0; i < points->size(); ++i)
        {
            const auto& p = points->getReference (i);
            const auto where = "point " + juce::String (i + 1) + ": ";

            if (auto* o = p.getDynamicObject())
                for (auto& prop : o->getProperties())
                    if (prop.name.toString() != "beat" && prop.name.toString() != "value")
                        return resultObj (false, { { "error", where + "unknown field '" + prop.name.toString() + "' (points take beat and value)" } });

            const auto bv = p.getProperty ("beat", {}), vv = p.getProperty ("value", {});

            if (! (bv.isInt() || bv.isInt64() || bv.isDouble()) || ! (vv.isInt() || vv.isInt64() || vv.isDouble()))
                return resultObj (false, { { "error", where + "needs beat and value (numbers)" } });

            const double b = (double) bv;
            const int v = juce::roundToInt ((double) vv);

            if (b < 0.0 || b >= clipBeats - 1.0e-6)
                return resultObj (false, { { "error", where + "beat must be 0.." + juce::String (clipBeats, 2) + " (beats from the clip start, inside the clip)" } });

            if (ranged && (b < fromBeat - 1.0e-6 || b >= toBeat - 1.0e-6))
                return resultObj (false, { { "error", where + "beat is outside fromBeat..toBeat" } });

            if (v < lo || v > hi)
                return resultObj (false, { { "error", where + "value must be " + juce::String (lo) + ".." + juce::String (hi) + (bend ? " (0 = center)" : "") } });

            todo.push_back ({ b, v });
        }

        int removed = 0;
        juce::StringArray updated, linked;

        for (auto* clip : targets)
        {
            AliasEdit alias (*clip);
            auto& list = clip->getSequence();
            const auto clipStartBeat = clip->getStartBeat();
            juce::Array<te::MidiControllerEvent*> drop;

            for (auto* e : list.getControllerEvents())
            {
                const double b = (e->getEditBeats (*clip) - clipStartBeat).inBeats();

                if (e->getType() == type && (! ranged || (b >= fromBeat - 1.0e-6 && b < toBeat - 1.0e-6)))
                    drop.add (e);
            }

            for (auto* e : drop)
                list.removeControllerEvent (*e, nullptr);

            // The engine keeps CC values in 14 bit (value << 7), pitch bend 0..16383;
            // beats of the events count from the content start of the clip
            const auto contentOffset = clipStartBeat - clip->getContentStartBeat();

            for (auto& [b, v] : todo)
                list.addControllerEvent (te::BeatPosition::fromBeats (b) + contentOffset, type, bend ? v + 8192 : v << 7, nullptr);

            if (clip == mc)
                removed = drop.size();

            updated.add (clip->getName());
            linked.addArray (alias.apply());
        }

        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);
        params->setProperty ("controller", cv);
        params->setProperty ("points", (int) todo.size());

        if (copies)
            params->setProperty ("copies", updated.size() - 1);

        recordNodeAction (ctx, "process", "setControllers", juce::var (params), {}, true);

        auto r = resultObj (true, { { "track", trackIndex }, { "name", name }, { "controller", cv },
                                    { "points", (int) todo.size() }, { "removed", removed } });

        if (copies)
            r.getDynamicObject()->setProperty ("updated", juce::var (updated));

        addLinked (r, linked);
        return r;
    }

    namespace
    {
        // Controller event of the engine as a MIDI message (values in 14 bit);
        // false for types without a message (SysEx placeholder)
        bool controllerMessage (const te::MidiControllerEvent& e, int ch, juce::MidiMessage& m)
        {
            const auto type = e.getType(), v = e.getControllerValue();

            if (type >= 0 && type < 128)
                m = juce::MidiMessage::controllerEvent (ch, type, v >> 7);
            else if (type == te::MidiControllerEvent::pitchWheelType)
                m = juce::MidiMessage::pitchWheel (ch, v);
            else if (type == te::MidiControllerEvent::programChangeType)
                m = juce::MidiMessage::programChange (ch, v >> 7);
            else if (type == te::MidiControllerEvent::channelPressureType)
                m = juce::MidiMessage::channelPressureChange (ch, v >> 7);
            else if (type == te::MidiControllerEvent::aftertouchType)
                m = juce::MidiMessage::aftertouchChange (ch, e.getMetadata(), v >> 7);
            else
                return false;

            return true;
        }

        // A note of a clip with expression, waiting for its MPE channel
        struct MpeNote { te::MidiClip* clip; te::MidiNote* note; double start, end; };

        // MPE header of a file track: lower zone with the member channels
        // 2..16 (MPE configuration message, RPN 6 on channel 1), bend range 48
        // semitones on every member (RPN 0) — also for players that treat the
        // channels as plain ones. Each ends with the null RPN, so that a CC 6 of
        // a clip does not change the zone
        void addMpeSetup (juce::MidiMessageSequence& out)
        {
            auto rpn = [&] (int ch, int number, int value)
            {
                for (auto [cc, v] : { std::pair<int, int> { 101, 0 }, { 100, number }, { 6, value }, { 101, 127 }, { 100, 127 } })
                    out.addEvent (juce::MidiMessage::controllerEvent (ch, cc, v), 0);
            };

            rpn (1, 6, 15);

            for (int ch = 2; ch <= 16; ++ch)
                rpn (ch, 0, 48);
        }

        // The notes of one file track on the member channels 2..16, as the engine
        // plays them (tracktion_MidiList.cpp): bend, pressure and slide (CC 74)
        // before the note-on, then the glides between their points until the note end. Each note
        // takes the channel that has been free the longest (its release keeps
        // its bend); with more than 15 at once the one that ends first
        void addMpeNotes (te::Edit& edit, std::vector<MpeNote> notes, juce::MidiMessageSequence& out)
        {
            std::stable_sort (notes.begin(), notes.end(), [] (auto& a, auto& b) { return a.start < b.start; });
            std::array<double, 15> busyUntil;
            busyUntil.fill (-1.0);
            auto& ts = edit.tempoSequence;

            for (auto& n : notes)
            {
                auto slot = std::min_element (busyUntil.begin(), busyUntil.end());
                *slot = juce::jmax (*slot, n.end);
                const int ch = 2 + (int) std::distance (busyUntil.begin(), slot);
                const auto& state = n.note->state;

                auto add = [&] (const juce::Identifier& type, float v, double t)
                {
                    if (type == te::IDs::PITCHBEND)
                        out.addEvent (juce::MidiMessage::pitchWheel (ch, juce::MidiMessage::pitchbendToPitchwheelPos (v, 48.0f)), t);
                    else if (type == te::IDs::PRESSURE)
                        out.addEvent (juce::MidiMessage::channelPressureChange (ch, juce::MidiMessage::floatValueToMidiByte (v)), t);
                    else if (type == te::IDs::TIMBRE)
                        out.addEvent (juce::MidiMessage::controllerEvent (ch, 74, juce::MidiMessage::floatValueToMidiByte (v)), t);
                };

                add (te::IDs::PITCHBEND, (float) state.getProperty (te::IDs::bend, te::MidiList::defaultInitialPitchBendValue), n.start);
                add (te::IDs::PRESSURE, (float) state.getProperty (te::IDs::pres, te::MidiList::defaultInitialPressureValue), n.start);
                add (te::IDs::TIMBRE, (float) state.getProperty (te::IDs::timb, te::MidiList::defaultInitialTimbreValue), n.start);
                out.addEvent (juce::MidiMessage::noteOn (ch, n.note->getNoteNumber(), (juce::uint8) n.note->getVelocity()), n.start);

                const auto range = n.note->getEditTimeRange (*n.clip);
                const auto startBeat = ts.toBeats (range.getStart());
                auto secondsAt = [&] (double beat) { return ts.toTime (startBeat + te::BeatDuration::fromBeats (beat)).inSeconds(); };

                te::MidiExpression::visitPlaybackMessages (state, ch, ts.toBeats (range.getEnd()) - startBeat, secondsAt,
                                                           [&] (double beat, const juce::MidiMessage& m)
                                                           {
                                                               if (const double t = secondsAt (beat); t < n.end + 0.0005)
                                                                   out.addEvent (m, juce::jmin (t, n.end));
                                                           });

                out.addEvent (juce::MidiMessage::noteOff (ch, n.note->getNoteNumber()), n.end);
            }
        }

        // What a MIDI clip plays in the range [from, to), in song time
        // (seconds): notes that start there (cut at the range/clip
        // end), controllers in it, plus for each controller the last
        // value before it at the start (the engine sends it on playback too),
        // without pitch bend the bend centre there. The notes of a clip with
        // expression go to mpeNotes instead (addMpeNotes), its controllers to
        // the master channel 1
        void addClipEvents (te::MidiClip& mc, double from, double to, juce::MidiMessageSequence& out,
                            std::vector<MpeNote>& mpeNotes, int& notes, int& controllers)
        {
            const auto pos = mc.getPosition();
            const double a = juce::jmax (from, pos.getStart().inSeconds()), b = juce::jmin (to, pos.getEnd().inSeconds());

            if (b <= a + 1.0e-6)
                return;

            auto& list = mc.getSequence();
            const int ch = juce::jlimit (1, 16, list.getMidiChannel().getChannelNumber());
            std::map<int, std::pair<double, te::MidiControllerEvent*>> before;
            juce::MidiMessage m;

            bool bendAtStart = false;

            for (auto* e : list.getControllerEvents())
            {
                const auto t = e->getEditTime (mc).inSeconds();

                if (t < a - 0.0005)
                    if (auto it = before.find (e->getType()); it == before.end() || it->second.first <= t)
                        before[e->getType()] = { t, e };

                if (e->getType() == te::MidiControllerEvent::pitchWheelType && t < a + 0.0005)
                    bendAtStart = true;
            }

            // No pitch bend before or at the start: the centre, as on
            // playback (patch tracktion-midi-pitchbend-reset) — otherwise the
            // bend of an earlier clip would stay in the player. Does not count
            // towards controllers (not an event of the clip)
            if (! bendAtStart)
                out.addEvent (juce::MidiMessage::pitchWheel (ch, 8192), a);

            for (auto& [type, ev] : before)
                if (controllerMessage (*ev.second, ch, m))
                {
                    out.addEvent (m, a);
                    ++controllers;
                }

            for (auto* e : list.getControllerEvents())
                if (auto t = e->getEditTime (mc).inSeconds(); t >= a - 0.0005 && t < b - 0.0005 && controllerMessage (*e, ch, m))
                {
                    out.addEvent (m, juce::jmax (a, t));
                    ++controllers;
                }

            for (auto* n : list.getNotes())
            {
                auto r = n->getEditTimeRange (mc);
                auto s = r.getStart().inSeconds();

                if (n->isMute() || s < a - 0.0005 || s >= b - 0.0005)
                    continue;

                const double start = juce::jmax (a, s), end = juce::jmin (b, r.getEnd().inSeconds());
                ++notes;

                if (mc.getMPEMode())
                {
                    mpeNotes.push_back ({ &mc, n, start, end });
                    continue;
                }

                out.addEvent (juce::MidiMessage::noteOn (ch, n->getNoteNumber(), (juce::uint8) n->getVelocity()), start);
                out.addEvent (juce::MidiMessage::noteOff (ch, n->getNoteNumber()), end);
            }
        }
    }

    // MIDI export as .mid (type 1, 960 ticks per quarter): without track the
    // song (each MIDI track a file track with its name), track = one
    // track (the group with its lanes, a lane alone), track + name =
    // one clip. section limits song and track to its time range (clips
    // cut there). Time 0 of the file = start of the range (song: 0,
    // clip: its start). The first file track carries tempo and time signature from the
    // sections (the engine's tempo track). Muted lanes (lane choice) are missing
    // as in the render; solo/mute as listening aid does not count. Clips with
    // expression per note make their file track an MPE one. Read only.
    juce::var opExportMidi (DawdContext& ctx, const juce::var& cmd)
    {
        auto path = cmd.getProperty ("file", {}).toString();

        if (path.isEmpty())
            return resultObj (false, { { "error", "no file" } });

        if (! juce::File::isAbsolutePath (path))
            return resultObj (false, { { "error", "file must be an absolute path" } });

        juce::File file (path);

        if (! file.hasFileExtension (".mid;.midi"))
            return resultObj (false, { { "error", "file must end in .mid" } });

        auto& edit = *ctx.edit;
        auto tracks = userTracks (edit);
        double from = 0.0, to = edit.getLength().inSeconds();
        te::MidiClip* onlyClip = nullptr;
        struct Unit { juce::String name; juce::Array<te::AudioTrack*> members; };
        std::vector<Unit> units;

        if (cmd.hasProperty ("name") && ! cmd.hasProperty ("track"))
            return resultObj (false, { { "error", "name (a clip) needs track" } });

        if (cmd.hasProperty ("name") && cmd.hasProperty ("section"))
            return resultObj (false, { { "error", "section limits a song or track export, not a clip" } });

        // Mute as saved (lane choice), not the listening value
        const auto& listening = listeningMutes (ctx, edit);
        auto plays = [&] (te::AudioTrack& t)
        {
            auto it = listening.find (t.itemID.toString());
            return ! (it != listening.end() ? it->second : t.isMuted (false));
        };

        auto groupMembers = [&] (te::AudioTrack& g)
        {
            juce::Array<te::AudioTrack*> m;

            for (auto* t : tracks)
                if ((t == &g || laneGroupOf (*t) == &g) && plays (*t))
                    m.add (t);

            return m;
        };

        if (cmd.hasProperty ("track"))
        {
            const int ti = (int) cmd.getProperty ("track", -1);

            if (ti < 0 || ti >= tracks.size())
                return resultObj (false, { { "error", "no such track" } });

            auto* t = tracks[ti];
            auto* g = laneGroupOf (*t) != nullptr ? laneGroupOf (*t) : t;

            if (cmd.hasProperty ("name"))
            {
                auto name = cmd.getProperty ("name", {}).toString();
                onlyClip = dynamic_cast<te::MidiClip*> (findClipByName (*t, name));

                if (onlyClip == nullptr)
                    return resultObj (false, { { "error", "no such MIDI clip: " + name } });

                from = onlyClip->getPosition().getStart().inSeconds();
                to = onlyClip->getPosition().getEnd().inSeconds();
                units.push_back ({ g->getName(), { t } });
            }
            else if (! isMidiTrack (*g))
                return resultObj (false, { { "error", "not a MIDI track: " + t->getName() } });
            else
                units.push_back ({ g->getName(), t != g ? juce::Array<te::AudioTrack*> { t } : groupMembers (*g) });
        }
        else
        {
            for (auto* t : tracks)
                if (laneGroupOf (*t) == nullptr && isMidiTrack (*t))
                    units.push_back ({ t->getName(), groupMembers (*t) });
        }

        if (cmd.hasProperty ("section"))
        {
            auto name = cmd.getProperty ("section", {}).toString();
            auto* sec = findSection (edit, name);

            if (sec == nullptr)
                return resultObj (false, { { "error", "no such section: " + name } });

            from = sec->getPosition().getStart().inSeconds();
            to = sec->getPosition().getEnd().inSeconds();
        }

        // Song time -> ticks from from (via the tempo track, also across changes)
        constexpr int ppq = 960;
        auto& ts = edit.tempoSequence;
        auto tp = te::createPosition (ts);
        auto ppqAt = [&] (double t) { tp.set (te::TimePosition::fromSeconds (t)); return tp.getPPQTime(); };
        const double ppq0 = ppqAt (from);
        auto toTicks = [&] (double t) { return std::round ((ppqAt (t) - ppq0) * ppq); };

        juce::MidiFile mf;
        mf.setTicksPerQuarterNote (ppq);
        juce::Array<juce::var> written;
        int totalEvents = 0;

        {
            // Tempo (microseconds per quarter; dawd BPM count quarters) and
            // time signature: the state at from, then every change in the range
            juce::MidiMessageSequence meta;
            meta.addEvent (juce::MidiMessage::textMetaEvent (3, onlyClip != nullptr ? onlyClip->getName() : file.getFileNameWithoutExtension()), 0);

            auto addTempo = [&] (double t, double bpm)
            {
                meta.addEvent (juce::MidiMessage::tempoMetaEvent (juce::roundToInt (60000000.0 / bpm)), toTicks (t));
            };
            auto addSig = [&] (double t, const te::TimeSigSetting& sig)
            {
                meta.addEvent (juce::MidiMessage::timeSignatureMetaEvent (sig.numerator, sig.denominator), toTicks (t));
            };

            addSig (from, ts.getTimeSigAt (te::TimePosition::fromSeconds (from)));
            addTempo (from, ts.getBpmAt (te::TimePosition::fromSeconds (from)));   // in the middle of a ramp: the tempo there

            for (int i = 0; i < ts.getNumTimeSigs(); ++i)
                if (auto* sig = ts.getTimeSig (i))
                    if (auto t = ts.toTime (sig->getStartBeat()).inSeconds(); t > from + 1.0e-6 && t < to - 1.0e-6)
                        addSig (t, *sig);

            for (int i = 0; i < ts.getNumTempos(); ++i)
                if (auto* tempo = ts.getTempo (i))
                {
                    if (auto t = tempo->getStartTime().inSeconds(); t > from + 1.0e-6 && t < to - 1.0e-6)
                        addTempo (t, tempo->getBpm());

                    // Tempo ramp (curve 0 up to the next point): the file
                    // only knows jumps — steps like the engine (4 per beat,
                    // at most 100), each with the tempo at its start
                    auto* next = ts.getTempo (i + 1);

                    if (next != nullptr && tempo->getCurve() != 1.0f && tempo->getCurve() != -1.0f)
                    {
                        const double b0 = tempo->getStartBeat().inBeats(), beats = next->getStartBeat().inBeats() - b0;
                        const int n = (int) juce::jlimit (1.0, 100.0, 4.0 * beats);

                        for (int k = 1; k < n; ++k)
                            if (auto t = ts.toTime (te::BeatPosition::fromBeats (b0 + beats * k / n)).inSeconds(); t > from + 1.0e-6 && t < to - 1.0e-6)
                                addTempo (t, tempo->getBpm() + (next->getBpm() - tempo->getBpm()) * k / n);
                    }
                }

            meta.sort();
            meta.addEvent (juce::MidiMessage::endOfTrack(), toTicks (to));   // the file is as long as the range
            mf.addTrack (meta);
        }

        for (auto& u : units)
        {
            juce::MidiMessageSequence seq;
            std::vector<MpeNote> mpeNotes;
            int notes = 0, controllers = 0;

            for (auto* t : u.members)
                for (auto* c : t->getClips())
                    if (auto* mc = dynamic_cast<te::MidiClip*> (c); mc != nullptr && (onlyClip == nullptr || mc == onlyClip))
                        addClipEvents (*mc, from, to, seq, mpeNotes, notes, controllers);

            const bool mpe = ! mpeNotes.empty();
            addMpeNotes (edit, std::move (mpeNotes), seq);

            if (seq.getNumEvents() == 0)
                continue;

            for (auto* e : seq)
                e->message.setTimeStamp (toTicks (e->message.getTimeStamp()));

            seq.sort();
            juce::MidiMessageSequence named;   // track name first
            named.addEvent (juce::MidiMessage::textMetaEvent (3, u.name), 0);

            if (mpe)
                addMpeSetup (named);

            named.addSequence (seq, 0);
            named.addEvent (juce::MidiMessage::endOfTrack(), toTicks (to));
            mf.addTrack (named);
            totalEvents += seq.getNumEvents();
            written.add (resultObj (true, { { "name", u.name }, { "notes", notes }, { "controllers", controllers } }));
            written.getReference (written.size() - 1).getDynamicObject()->removeProperty ("ok");

            if (mpe)
                written.getReference (written.size() - 1).getDynamicObject()->setProperty ("mpe", true);
        }

        if (totalEvents == 0)
            return resultObj (false, { { "error", "nothing to export: no MIDI notes or controllers in the range" } });

        if (file.existsAsFile() && ! file.deleteFile())
            return resultObj (false, { { "error", "cannot overwrite " + file.getFullPathName() } });

        if (! file.getParentDirectory().createDirectory().wasOk())
            return resultObj (false, { { "error", "cannot create " + file.getParentDirectory().getFullPathName() } });

        {
            juce::FileOutputStream out (file);

            if (! out.openedOk() || ! mf.writeTo (out, 1))
                return resultObj (false, { { "error", "cannot write " + file.getFullPathName() } });
        }

        return resultObj (true, { { "file", file.getFullPathName() }, { "bytes", (juce::int64) file.getSize() },
                                  { "tracks", written }, { "start", from }, { "end", to } });
    }

    // Pull the notes of a MIDI clip onto the grid (destructive, undo): grid
    // ("1/16", "1/8T" …), strength 0..1 (share of the way, default 1), swing
    // 0..1 (odd grid slots later by this share of the grid;
    // ~0.33 = triplet feel), groove = result of extractGroove (per slot in the
    // bar the deviation, replaces swing), window 0..1 (only notes that
    // lie closer than window * half grid), ends (note ends too).
    // The grid counts from the start of the section, in the tempo of the section.
    juce::var opQuantizeClip (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* mc = dynamic_cast<te::MidiClip*> (findClipByName (*tracks[trackIndex], name));

        if (mc == nullptr)
            return resultObj (false, { { "error", "no such MIDI clip: " + name } });

        double grid = 0.25;
        auto groove = cmd.getProperty ("groove", {});
        std::vector<double> grooveOffsets;

        if (groove.isObject())
        {
            // The groove's grid applies if none is given
            if (auto err = parseGrid (cmd.getProperty ("grid", groove.getProperty ("grid", "1/16")), grid); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            auto* slots = groove.getProperty ("slots", {}).getArray();

            if (slots == nullptr || slots->isEmpty())
                return resultObj (false, { { "error", "groove needs slots [{slot, offset}] (from extractGroove)" } });

            grooveOffsets.assign ((size_t) slots->size(), 0.0);

            for (auto& sl : *slots)
            {
                auto k = (int) sl.getProperty ("slot", -1);

                if (k < 0 || k >= slots->size())
                    return resultObj (false, { { "error", "groove slot out of range" } });

                grooveOffsets[(size_t) k] = juce::jlimit (-0.5, 0.5, (double) sl.getProperty ("offset", 0.0));
            }
        }
        else if (auto err = parseGrid (cmd.getProperty ("grid", "1/16"), grid); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto num = [&] (const char* key, double def, double lo, double hi, double& out) -> juce::String
        {
            out = (double) cmd.getProperty (key, def);
            return out < lo || out > hi ? juce::String (key) + " must be " + juce::String (lo) + ".." + juce::String (hi) : juce::String();
        };

        double strength = 1.0, swing = 0.0, window = 1.0;

        for (auto e : { num ("strength", 1.0, 0.0, 1.0, strength), num ("swing", 0.0, 0.0, 1.0, swing), num ("window", 1.0, 0.0, 1.0, window) })
            if (e.isNotEmpty())
                return resultObj (false, { { "error", e } });

        if (! grooveOffsets.empty() && cmd.hasProperty ("swing"))
            return resultObj (false, { { "error", "use swing or groove, not both" } });

        const bool ends = (bool) cmd.getProperty ("ends", false);
        auto* sec = findSection (*ctx.edit, sectionAt (*ctx.edit, mc->getPosition().getStart().inSeconds()));

        if (sec == nullptr)
            return resultObj (false, { { "error", "clip lies outside every section" } });

        const auto secStart = sec->getPosition().getStart().inSeconds();
        auto& edit = *ctx.edit;

        // Target position of grid slot k in section beats
        auto target = [&] (long k)
        {
            double off = 0.0;

            if (! grooveOffsets.empty())
            {
                auto n = (long) grooveOffsets.size();
                off = grooveOffsets[(size_t) (((k % n) + n) % n)];
            }
            else if ((k % 2 + 2) % 2 == 1)
                off = swing;

            return ((double) k + off) * grid;
        };

        auto nearest = [&] (double beat)
        {
            auto k0 = (long) std::floor (beat / grid);
            double best = target (k0);

            for (long k = k0 - 1; k <= k0 + 2; ++k)
                if (std::abs (target (k) - beat) < std::abs (best - beat))
                    best = target (k);

            return best;
        };

        juce::Array<te::MidiClip*> targets { mc };

        if (auto e = copiesError (cmd); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        if ((bool) cmd.getProperty ("copies", false))
        {
            auto pattern = mc->state.getProperty ("dawdPattern").toString();

            if (pattern.isEmpty())
                return resultObj (false, { { "error", "clip has no copies (copies: true needs a clip from duplicateClip or its original)" } });

            for (auto* c : tracks[trackIndex]->getClips())
                if (auto* other = dynamic_cast<te::MidiClip*> (c); other != nullptr && other != mc
                    && other->state.getProperty ("dawdPattern").toString() == pattern)
                    targets.add (other);

            dropLinkedTargets (targets);
        }

        int moved = 0, total = 0;
        double maxShiftMs = 0.0;
        juce::StringArray linked;

        for (auto* clip : targets)
        {
            AliasEdit alias (*clip);

            for (auto* note : clip->getSequence().getNotes())
            {
                ++total;
                auto t0 = clip->getTimeOfContentBeat (note->getStartBeat()).inSeconds();
                auto t1 = clip->getTimeOfContentBeat (note->getEndBeat()).inSeconds();
                auto b0 = secondsToBeats (edit, secStart, t0 - secStart);
                auto b1 = secondsToBeats (edit, secStart, t1 - secStart);
                auto q0 = nearest (b0);

                if (std::abs (q0 - b0) > window * grid * 0.5 + 1.0e-9)
                    continue;

                auto n0 = b0 + strength * (q0 - b0);
                auto n1 = b1 - b0 + n0;   // length stays

                if (ends)
                {
                    auto e = std::round (b1 / grid) * grid;
                    n1 = juce::jmax (n0 + grid * 0.5, b1 + strength * (e - b1));
                }

                auto s0 = secStart + beatsToSeconds (edit, secStart, n0);
                auto s1 = secStart + beatsToSeconds (edit, secStart, n1);
                auto cb0 = clip->getContentBeatAtTime (te::TimePosition::fromSeconds (s0));
                auto cb1 = clip->getContentBeatAtTime (te::TimePosition::fromSeconds (s1));

                if (cb0.inBeats() < 0.0)
                    continue;   // moving before the clip start would be lost

                if (std::abs (s0 - t0) > 1.0e-6 || std::abs (s1 - t1) > 1.0e-6)
                {
                    note->setStartAndLength (cb0, cb1 - cb0, nullptr);
                    ++moved;
                    maxShiftMs = juce::jmax (maxShiftMs, std::abs (s0 - t0) * 1000.0);
                }
            }

            linked.addArray (alias.apply());
        }

        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);
        params->setProperty ("grid", grid);
        params->setProperty ("strength", strength);
        recordNodeAction (ctx, "process", "quantizeClip", juce::var (params));

        auto r = resultObj (true, { { "track", trackIndex }, { "name", name }, { "grid", grid },
                                  { "notes", total }, { "moved", moved },
                                  { "maxShiftMs", std::round (maxShiftMs * 10.0) / 10.0 },
                                  { "clips", targets.size() + linked.size() } });
        addLinked (r, linked);
        return r;
    }

    juce::var opTrimClip (DawdContext& ctx, const juce::var& cmd)
    {
        // Trim: start = new start edge (the material stays in place on the
        // timeline — the engine moves the offset along), length =
        // new length (end edge, the offset stays). Both absolute
        // seconds as in state.trackList.
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        bool hasStart = cmd.hasProperty ("start");
        auto newStart = (double) cmd.getProperty ("start", 0.0);
        bool hasLength = cmd.hasProperty ("length");
        auto length = (double) cmd.getProperty ("length", 0.0);

        if (name.isEmpty())
            return resultObj (false, { { "error", "no clip name" } });

        if (! hasStart && ! hasLength)
            return resultObj (false, { { "error", "no start or length" } });

        if (hasStart && newStart < 0.0)
            return resultObj (false, { { "error", "start must be >= 0" } });

        if (hasLength && length <= 0.0)
            return resultObj (false, { { "error", "length must be > 0" } });

        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* clip = findClipByName (*tracks[trackIndex], name);

        if (clip == nullptr)
            return resultObj (false, { { "error", "no such clip: " + name } });

        auto pos = clip->getPosition();

        if (hasStart && newStart >= pos.getEnd().inSeconds())
            return resultObj (false, { { "error", "start must be before the clip end" } });

        if (hasStart)
        {
            // MIDI: notes lie relative to the content start (start - offset).
            // To the left past the offset the engine clamps the offset
            // at 0 and pulls the content along — shift the notes back by the rest
            // so they stay at their song time
            // (field test 1m: all notes 0.11 s too early)
            // Linked clips do not follow a trim; only when it moves the content
            // inside this clip (below) the others are kept in place
            AliasEdit alias (*clip);
            auto* mc = dynamic_cast<te::MidiClip*> (clip);
            const auto contentStart = mc != nullptr ? mc->getContentStartBeat() : te::BeatPosition();

            // Audio: past the file start the engine would pull the audio
            // along as well — the clip then plays a copy with silence before it
            // (reversed: after it) from the new edge
            auto* ac = dynamic_cast<te::AudioClipBase*> (clip);

            if (ac != nullptr && ac->isLooping())
            {
                // Loop: the offset keeps running backwards in the loop (modulo
                // one pass) — the audio stays at its song time
                auto pass = ac->getLoopLength().inSeconds();
                auto offset = std::fmod (pos.getOffset().inSeconds() + newStart - pos.getStart().inSeconds(), pass);
                ac->setPosition ({ { te::TimePosition::fromSeconds (newStart), pos.getEnd() },
                                   te::TimeDuration::fromSeconds (offset < 0.0 ? offset + pass : offset) });
            }
            else if (ac != nullptr && pos.getOffset().inSeconds() + newStart - pos.getStart().inSeconds() < -1.0e-6)
            {
                // Warped: the markers point to places in the file, a
                // copy with silence before it would shift them
                if (isWarped (*ac))
                    return resultObj (false, { { "error", "clip is warped - its audio cannot reach before the file start (warpClip clear: true first)" } });

                if (auto e = araClipError (*ac); e.isNotEmpty())
                    return resultObj (false, { { "error", e } });

                // Clip FX: the computed file starts at the start of the
                // original, a copy with silence before it would shift the return path
                if (isClipProcessed (*ac))
                    return resultObj (false, { { "error", "clip is processed - its audio cannot reach before the file start (processClip clear: true first)" } });

                // Repairs: seconds of the source file, like the markers
                if (isRepaired (*ac))
                    return resultObj (false, { { "error", "clip is repaired - its audio cannot reach before the file start (repairClip clear: true first)" } });

                // Pitch correction: the next edit and clear go back to the source
                // file, which has no silence before it
                if (isPitchCorrected (*ac))
                    return resultObj (false, { { "error", "clip is pitch corrected - its audio cannot reach before the file start (correctPitch clear: true first)" } });

                auto error = padAudioClipStart (ctx, *ac, newStart);

                if (error.isNotEmpty())
                    return resultObj (false, { { "error", error } });

                alias.applyTrim (0.0);
            }
            else
                clip->setStart (te::TimePosition::fromSeconds (newStart), true, false);

            if (mc != nullptr)
            {
                const auto shift = contentStart - mc->getContentStartBeat();
                mc->getSequence().moveAllBeatPositions (shift, nullptr);

                if (shift.inBeats() > 1.0e-6)
                    alias.applyTrim (shift.inBeats());
            }
        }

        if (hasLength)
            clip->setLength (te::TimeDuration::fromSeconds (length), true);

        auto newPos = clip->getPosition();
        auto newSection = autoSection (*ctx.edit);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);
        params->setProperty ("start", newPos.getStart().inSeconds());
        params->setProperty ("length", newPos.getLength().inSeconds());
        params->setProperty ("section", sectionAt (*ctx.edit, newPos.getStart().inSeconds()));
        recordNodeAction (ctx, "process", "trimClip", juce::var (params));
        recordAutoSection (ctx, newSection);

        return withAutoSection (resultObj (true, { { "start", newPos.getStart().inSeconds() },
                                                   { "length", newPos.getLength().inSeconds() } }), newSection);
    }

    namespace
    {
        // toTrack of moveClip/duplicateClip: the lane of another track the clip
        // goes to. The rules of addMidiClip: into the named or the playing lane,
        // a new one only for the first clip of the track, no overlap (also not
        // with a clip on the track itself)
        struct ClipTarget
        {
            bool other = false;               // false: the clip stays on its lane
            te::AudioTrack* group = nullptr;
            te::AudioTrack* lane = nullptr;   // nullptr = first clip, openTargetLane makes it
            juce::StringArray muted;          // lanes that fall silent
            juce::String error;
        };

        ClipTarget clipTargetFor (te::Edit& edit, const juce::var& cmd, te::AudioTrack& source, te::Clip& clip, double start, double end, bool moves)
        {
            ClipTarget t;

            if (! cmd.hasProperty ("toTrack"))
                return t;

            auto tracks = userTracks (edit);
            auto wanted = cmd.getProperty ("toTrack", {});
            const int index = wanted.isVoid() || wanted.toString().isEmpty() ? -1 : (int) (double) wanted;

            if (index < 0 || index >= tracks.size())
            {
                t.error = "no such track (toTrack)";
                return t;
            }

            auto* dest = tracks[index];

            // Its own track or lane: nothing to change
            if (dest == &source || laneGroupOf (source) == dest)
                return t;

            t.other = true;
            t.group = laneGroupOf (*dest) != nullptr ? laneGroupOf (*dest) : dest;
            t.lane = t.group != dest ? dest : activeLaneOf (edit, *t.group);
            const bool midi = dynamic_cast<te::MidiClip*> (&clip) != nullptr;

            if (isMidiTrack (t.lane != nullptr ? *t.lane : *t.group) != midi)
                t.error = clip.getName() + (midi ? " is a MIDI clip, " : " is an audio clip, ") + dest->getName()
                          + (midi ? " an audio track - a clip goes only to a track of its type" : " a MIDI track - a clip goes only to a track of its type");
            else if (auto inTheWay = clipsInTheWay (*t.group, t.lane, start, end, moves ? &clip : nullptr); ! inTheWay.clips.isEmpty())
                t.error = inTheWay.where() + " - choose another start, or delete/trim it first";
            else
                t.muted = lanesMutedBy (edit, *t.group, t.lane);

            return t;
        }

        // The lane the clip goes to plays from now on. False: no track possible
        bool openTargetLane (DawdContext& ctx, ClipTarget& t)
        {
            if (t.lane == nullptr)
                t.lane = makeLaneTrack (*ctx.edit, *t.group);

            if (t.lane == nullptr)
                return false;

            activateLane (*ctx.edit, *t.lane);
            forgetLaneListening (ctx, *t.lane);
            return true;
        }

        // Clip onto the opened lane, under its name if that is free there
        bool putOnTarget (te::Clip& clip, te::AudioTrack& lane, const juce::String& name)
        {
            auto free = findClipByName (lane, name) == nullptr ? name : uniqueClipName (lane, name);

            if (! clip.moveTo (lane))
                return false;

            clip.setName (free);
            clip.state.removeProperty ("dawdPattern", nullptr);    // patterns belong to one track
            clip.state.removeProperty ("dawdCompFrom", nullptr);   // no part of a comp any more
            return true;
        }

        // track, lane and what the user should know about the new place
        void addTargetInfo (te::Edit& edit, juce::var& result, const ClipTarget& t, te::Clip& clip)
        {
            auto* o = result.getDynamicObject();
            o->setProperty ("track", userTracks (edit).indexOf (t.lane));
            o->setProperty ("lane", t.lane->getName());
            juce::StringArray warnings;

            if (! t.muted.isEmpty())
            {
                o->setProperty ("mutedLanes", juce::var (t.muted));
                warnings.add (lanesMutedWarning (t.lane->getName(), {}, t.muted));
            }

            if (auto* mc = dynamic_cast<te::MidiClip*> (&clip))
            {
                juce::MidiMessageSequence seq;

                for (auto* n : mc->getSequence().getNotes())
                {
                    seq.addEvent (juce::MidiMessage::noteOn (1, n->getNoteNumber(), (juce::uint8) 100), n->getEditStartTime (*mc).inSeconds());
                    seq.addEvent (juce::MidiMessage::noteOff (1, n->getNoteNumber()), n->getEditEndTime (*mc).inSeconds());
                }

                seq.sort();
                seq.updateMatchedPairs();
                warnings.add (monoWarning (edit, *t.lane, seq));
                warnings.add (mpeWarning (edit, *t.lane, *mc));

                if (std::abs (midiClipLevelDb (*mc)) > 0.001)
                    if (auto blocked = clipLevelBlocker (edit, *t.lane); blocked.isNotEmpty())
                        warnings.add ("the clip level (gainDb) has no effect here: " + blocked);
            }

            warnings.removeEmptyStrings();

            if (! warnings.isEmpty())
                o->setProperty ("warning", warnings.joinIntoString ("; "));
        }

        // Favorites address clips by track and name: a favorite of this node
        // follows the clip (undo restores the node's actions as a whole)
        void favoriteFollows (DawdContext& ctx, int track, const juce::String& name, int newTrack, const juce::String& newName)
        {
            auto* node = ctx.tree.has_value() ? ctx.tree->find (ctx.tree->current) : nullptr;

            if (node == nullptr || ! TreeNode::lastSelectOn (node->actions, "favoriteClip", name, track))
                return;

            for (bool on : { false, true })
            {
                auto fav = new juce::DynamicObject();
                fav->setProperty ("track", on ? newTrack : track);
                fav->setProperty ("name", on ? newName : name);
                fav->setProperty ("on", on);
                recordNodeAction (ctx, "select", "favoriteClip", juce::var (fav));
            }
        }
    }

    juce::var opMoveClip (DawdContext& ctx, const juce::var& cmd)
    {
        // Move: start = new clip start in seconds, length and
        // content stay (the offset moves along — the material follows the
        // clip). Optional length = new length in seconds (end edge, like
        // trimClip length) — start and length in one op and one undo step.
        // toTrack = onto another track of the same type (clipTargetFor);
        // start left out then = the clip keeps its time.
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto newStart = (double) cmd.getProperty ("start", -1.0);
        bool hasLength = cmd.hasProperty ("length");
        auto length = (double) cmd.getProperty ("length", 0.0);

        if (name.isEmpty())
            return resultObj (false, { { "error", "no clip name" } });

        const bool keepsTime = cmd.hasProperty ("toTrack") && ! cmd.hasProperty ("start");

        if (newStart < 0.0 && ! keepsTime)
            return resultObj (false, { { "error", "start must be >= 0" } });

        if (hasLength && length <= 0.0)
            return resultObj (false, { { "error", "length must be > 0" } });

        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* clip = findClipByName (*tracks[trackIndex], name);

        if (clip == nullptr)
            return resultObj (false, { { "error", "no such clip: " + name } });

        if (keepsTime)
            newStart = clip->getPosition().getStart().inSeconds();

        auto target = clipTargetFor (*ctx.edit, cmd, *tracks[trackIndex], *clip, newStart,
                                     newStart + (hasLength ? length : clip->getPosition().getLength().inSeconds()), true);

        if (target.error.isNotEmpty())
            return resultObj (false, { { "error", target.error } });

        const te::Clip::Ptr keep (clip);   // while it changes the track

        if (target.other)
        {
            keepAraEditsForCopy (*clip);

            if (! openTargetLane (ctx, target) || ! putOnTarget (*clip, *target.lane, name))
                return resultObj (false, { { "error", "cannot move the clip to that track" } });
        }

        // preserveSync=false: the content moves with the clip, keepLength:
        // the length stays
        clip->setStart (te::TimePosition::fromSeconds (newStart), false, true);

        if (hasLength)
            clip->setLength (te::TimeDuration::fromSeconds (length), true);

        auto newPos = clip->getPosition();
        auto newSection = autoSection (*ctx.edit);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);

        if (target.other)
        {
            params->setProperty ("toTrack", userTracks (*ctx.edit).indexOf (target.lane));

            if (clip->getName() != name)
                params->setProperty ("newName", clip->getName());
        }

        params->setProperty ("start", newPos.getStart().inSeconds());

        if (hasLength)
            params->setProperty ("length", newPos.getLength().inSeconds());

        params->setProperty ("section", sectionAt (*ctx.edit, newPos.getStart().inSeconds()));
        recordNodeAction (ctx, "process", "moveClip", juce::var (params));
        recordAutoSection (ctx, newSection);

        auto res = resultObj (true, { { "start", newPos.getStart().inSeconds() },
                                      { "length", newPos.getLength().inSeconds() } });

        if (target.other)
        {
            favoriteFollows (ctx, trackIndex, name, userTracks (*ctx.edit).indexOf (target.lane), clip->getName());
            res.getDynamicObject()->setProperty ("name", clip->getName());
            addTargetInfo (*ctx.edit, res, target, *clip);
        }

        return withAutoSection (res, newSection);
    }

    namespace
    {
        juce::var clipInfo (te::Clip& c)
        {
            auto p = c.getPosition();
            auto o = resultObj (true, { { "name", c.getName() }, { "start", p.getStart().inSeconds() },
                                        { "length", p.getLength().inSeconds() } });
            o.getDynamicObject()->removeProperty ("ok");
            return o;
        }
    }

    // Split a clip at a point: at = song seconds or atBeat = beats from
    // the clip start. The left part keeps the name, the right one gets a free one
    // ("Notes 2"); audio and MIDI stay where they sound.
    juce::var opSplitClip (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* clip = findClipByName (*tracks[trackIndex], name);

        if (clip == nullptr)
            return resultObj (false, { { "error", "no such clip: " + name } });

        if (cmd.hasProperty ("at") == cmd.hasProperty ("atBeat"))
            return resultObj (false, { { "error", "need at (song seconds) or atBeat (beats from the clip start)" } });

        auto pos = clip->getPosition();
        auto start = pos.getStart().inSeconds(), end = pos.getEnd().inSeconds();
        auto at = cmd.hasProperty ("at") ? (double) cmd.getProperty ("at", 0.0)
                                         : start + beatsToSeconds (*ctx.edit, start, (double) cmd.getProperty ("atBeat", 0.0));

        if (at <= start + 0.001 || at >= end - 0.001)
            return resultObj (false, { { "error", "split point must lie inside the clip ("
                                                  + juce::String (start, 3) + " .. " + juce::String (end, 3) + " s)" } });

        auto* right = splitClipAt (*clip, at);

        if (right == nullptr)
            return resultObj (false, { { "error", "split failed" } });

        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);
        params->setProperty ("at", at);
        params->setProperty ("right", right->getName());
        recordNodeAction (ctx, "process", "splitClip", juce::var (params));

        auto* left = findClipByName (*tracks[trackIndex], name);
        return resultObj (true, { { "track", trackIndex }, { "left", left != nullptr ? clipInfo (*left) : juce::var() },
                                  { "right", clipInfo (*right) } });
    }

    // Copy a clip: without start directly behind the clip, count times in a row
    // (one repetition per copy, 1..64); with start to this song second
    // (or startBeat = beats from the start of the section in which the clip
    // lies, with section from that one — an explicit start must lie in a
    // section). The copies
    // run across section boundaries; behind the last section an
    // auto-section grows with them. Free names ("Notes 2" …).
    // toTrack = onto another track of the same type (clipTargetFor); without
    // a place they start at the time of the clip.
    juce::var opDuplicateClip (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto count = (int) cmd.getProperty ("count", 1);
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* clip = findClipByName (*tracks[trackIndex], name);

        if (clip == nullptr)
            return resultObj (false, { { "error", "no such clip: " + name } });

        if (count < 1 || count > 64)
            return resultObj (false, { { "error", "count must be 1..64" } });

        // alias: true = the copies are linked with the clip (ClipAlias.h). Without
        // it a copy of a linked clip is linked, any other copy independent
        if (cmd.hasProperty ("alias") && ! cmd.getProperty ("alias", {}).isBool())
            return resultObj (false, { { "error", "alias must be true or false" } });

        const bool alias = (bool) cmd.getProperty ("alias", aliasIdOf (*clip).isNotEmpty());

        if (auto* source = dynamic_cast<te::AudioClipBase*> (clip); alias && source != nullptr && hasAra (*source))
            return resultObj (false, { { "error", "clip has an ARA editor - its edits belong to one clip, a linked copy cannot follow them (setClipAra clear: true first, or copy without alias)" } });

        if (cmd.hasProperty ("start") && cmd.hasProperty ("startBeat"))
            return resultObj (false, { { "error", "use start (seconds) or startBeat, not both" } });

        auto pos = clip->getPosition();
        auto length = pos.getLength().inSeconds();
        auto* home = findSection (*ctx.edit, sectionAt (*ctx.edit, pos.getStart().inSeconds()));
        // On another track the place at the same time is free: that is the default
        double first = cmd.hasProperty ("toTrack") ? pos.getStart().inSeconds() : pos.getEnd().inSeconds();
        bool explicitStart = false;

        // section (decision 2026-10-29): startBeat
        // counts from this section as in addMidiClip; section alone = its
        // start. Without section as before from the section of the source clip.
        const bool inSection = cmd.hasProperty ("section");

        if (inSection)
        {
            if (cmd.hasProperty ("start"))
                return resultObj (false, { { "error", "use section with startBeat (beats from its start), or start (song seconds) without section" } });

            auto secName = cmd.getProperty ("section", {}).toString();
            home = findSection (*ctx.edit, secName);

            if (home == nullptr)
                return resultObj (false, { { "error", "no such section: " + secName } });

            if (! cmd.hasProperty ("startBeat"))
            {
                first = home->getPosition().getStart().inSeconds();
                explicitStart = true;
            }
        }

        if (cmd.hasProperty ("start"))
        {
            first = (double) cmd.getProperty ("start", -1.0);
            explicitStart = true;
        }
        else if (cmd.hasProperty ("startBeat") && home != nullptr)
        {
            auto secStart = home->getPosition().getStart().inSeconds();
            first = (double) cmd.getProperty ("startBeat", -1.0) < 0.0 ? -1.0
                      : secStart + beatsToSeconds (*ctx.edit, secStart, (double) cmd.getProperty ("startBeat", 0.0));
            explicitStart = true;
        }

        // startBeat counts from the start of the section of the source clip (not
        // from the song start) — error texts name the calculation (field test 3)
        const auto beatsFrom = cmd.hasProperty ("startBeat") && home != nullptr
                                 ? "startBeat " + cmd.getProperty ("startBeat", {}).toString() + " counts from the start of section '"
                                       + home->getName() + "' (" + juce::String (home->getPosition().getStart().inSeconds(), 2)
                                       + (inSection ? juce::String (" s)") : " s, the section of '" + name + "')")
                                 : juce::String();

        if (first < 0.0)
            return resultObj (false, { { "error", beatsFrom.isNotEmpty() ? "start must be >= 0 (" + beatsFrom + ")" : juce::String ("start must be >= 0") } });

        if (explicitStart && findSection (*ctx.edit, sectionAt (*ctx.edit, first)) == nullptr)
        {
            auto secs = sortedSections (*ctx.edit);
            const auto songEnd = secs.empty() ? 0.0 : secs.back()->getPosition().getEnd().inSeconds();
            return resultObj (false, { { "error", "start lies outside every section ("
                                                    + (beatsFrom.isNotEmpty() ? beatsFrom + " = " + juce::String (first, 2) + " s"
                                                                              : "start " + juce::String (first, 2) + " s")
                                                    + "; the sections end at " + juce::String (songEnd, 2) + " s)" } });
        }

        auto target = clipTargetFor (*ctx.edit, cmd, *tracks[trackIndex], *clip, first, first + count * length, false);

        if (target.error.isNotEmpty())
            return resultObj (false, { { "error", target.error } });

        if (cmd.hasProperty ("toTrack") && ! target.other && ! explicitStart)
            first = pos.getEnd().inSeconds();   // its own track after all: behind the clip

        if (target.other && ! openTargetLane (ctx, target))
            return resultObj (false, { { "error", "cannot create track" } });

        juce::Array<juce::var> made;
        te::Clip::Ptr firstCopy;

        // Original and copies form a pattern (name of the first original) —
        // setMidiNotes {copies: true} changes all at once. Copies on another
        // track are a pattern of their own
        if (! target.other && clip->state.getProperty ("dawdPattern").toString().isEmpty())
            clip->state.setProperty ("dawdPattern", clip->getName(), nullptr);

        if (alias)
            linkCopiesOf (*clip);

        for (int i = 0; i < count; ++i)
        {
            auto s = first + i * length;
            keepAraEditsForCopy (*clip);
            auto copy = te::duplicateClip (*clip);

            if (copy == nullptr)
                return resultObj (false, { { "error", "duplicate failed" }, { "clips", made } });

            if (! alias)
                unlinkClip (*copy);

            if (target.other)
            {
                if (! putOnTarget (*copy, *target.lane, name))
                {
                    copy->removeFromParent();
                    return resultObj (false, { { "error", "duplicate failed" }, { "clips", made } });
                }

                if (firstCopy == nullptr)
                    firstCopy = &*copy;

                if (count > 1)
                    copy->state.setProperty ("dawdPattern", firstCopy->getName(), nullptr);
            }
            else
                copy->setName (uniqueClipName (*tracks[trackIndex], name));

            copy->setStart (te::TimePosition::fromSeconds (s), false, true);
            made.add (clipInfo (*copy));
        }

        auto newSection = autoSection (*ctx.edit);
        saveCurrentEdit (ctx);

        auto params = new juce::DynamicObject();
        params->setProperty ("track", trackIndex);
        params->setProperty ("name", name);
        params->setProperty ("start", first);
        params->setProperty ("count", made.size());

        if (alias)
            params->setProperty ("alias", true);

        if (target.other)
            params->setProperty ("toTrack", userTracks (*ctx.edit).indexOf (target.lane));

        recordNodeAction (ctx, "process", "duplicateClip", juce::var (params));
        recordAutoSection (ctx, newSection);

        auto res = resultObj (true, { { "track", trackIndex }, { "clips", made } });

        if (alias)
            res.getDynamicObject()->setProperty ("alias", aliasIdOf (*clip));

        if (target.other)
            addTargetInfo (*ctx.edit, res, target, *firstCopy);

        // Where the copies land and what startBeat referred to
        if (explicitStart)
            res.getDynamicObject()->setProperty ("section", sectionAt (*ctx.edit, first));

        if (beatsFrom.isNotEmpty())
            res.getDynamicObject()->setProperty ("startBeatFrom", home->getName());

        return withAutoSection (res, newSection);
    }

    // Clip properties: gainDb (audio -48..24, MIDI -100..0 — the MIDI clip
    // can only get quieter), fadeIn/fadeOut in seconds (audio) with fadeCurve,
    // transpose in semitones (MIDI: shift notes; audio needs the
    // time stretcher — not there yet), reverse (audio, the engine renders a
    // reversed copy; warp markers are mirrored into it), normalize
    // peak|rms with targetDb (audio: measures the audible range and sets
    // gainDb — non-destructive, once; later trimming does not recompute), crossfade (audio: fade overlaps with the
    // neighbours; on by default, refreshAutoCrossfades). fadeCurve auto =
    // dawd manages the curve. rename gives the clip a free name (audio clips
    // are otherwise named after their file — a bounce is "node-2"); unique
    // in the lane group, applied last. First check everything, then set.
    juce::var opSetClip (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* clip = findClipByName (*tracks[trackIndex], name);

        if (clip == nullptr)
            return resultObj (false, { { "error", "no such clip: " + name } });

        auto* ac = dynamic_cast<te::AudioClipBase*> (clip);
        auto* mc = dynamic_cast<te::MidiClip*> (clip);
        const bool any = cmd.hasProperty ("gainDb") || cmd.hasProperty ("fadeIn") || cmd.hasProperty ("fadeOut")
                      || cmd.hasProperty ("fadeCurve") || cmd.hasProperty ("transpose") || cmd.hasProperty ("reverse")
                      || cmd.hasProperty ("normalize") || cmd.hasProperty ("crossfade") || cmd.hasProperty ("rename") || cmd.hasProperty ("alias");

        if (cmd.hasProperty ("targetDb") && ! cmd.hasProperty ("normalize"))
            return resultObj (false, { { "error", "targetDb needs normalize (peak or rms)" } });

        if (! any)
            return resultObj (false, { { "error", "nothing to set (gainDb, fadeIn, fadeOut, fadeCurve, transpose, reverse, normalize, crossfade, rename, alias)" } });

        // alias: false takes the clip out of its link, the sound stays (ClipAlias.h)
        if (cmd.hasProperty ("alias"))
        {
            if (! cmd.getProperty ("alias", {}).isBool() || (bool) cmd.getProperty ("alias", {}))
                return resultObj (false, { { "error", "alias takes only false (unlink) - make linked copies with duplicateClip {alias: true}" } });

            if (aliasIdOf (*clip).isEmpty())
                return resultObj (false, { { "error", "clip is not linked: " + name } });
        }

        // New name: text, trimmed, not empty, not taken by another clip of
        // the track or its lanes (the track name finds clips on the lanes)
        const auto rename = cmd.getProperty ("rename", {}).toString().trim();

        if (cmd.hasProperty ("rename"))
        {
            if (! cmd.getProperty ("rename", {}).isString() || rename.isEmpty())
                return resultObj (false, { { "error", "rename must be a non-empty text" } });

            if (rename.length() > 100)
                return resultObj (false, { { "error", "rename must be at most 100 characters" } });

            auto* group = laneGroupOf (*tracks[trackIndex]) != nullptr ? laneGroupOf (*tracks[trackIndex]) : tracks[trackIndex];

            for (auto* t : tracks)
                if (t == group || laneGroupOf (*t) == group)
                    if (auto* other = findClipByName (*t, rename); other != nullptr && other != clip)
                        return resultObj (false, { { "error", "clip name taken on " + t->getName() + ": " + rename } });
        }

        // An ARA editor reads the file as it is
        if (ac != nullptr && ((bool) cmd.getProperty ("reverse", false) || (double) cmd.getProperty ("transpose", 0.0) != 0.0))
            if (auto e = araClipError (*ac); e.isNotEmpty())
                return resultObj (false, { { "error", e } });

        // The loop points to places of the forward-running file; warp
        // markers are mirrored into the reversed one (mirroredWarp)
        if (ac != nullptr && (bool) cmd.getProperty ("reverse", false) && ! ac->getIsReversed() && ac->isLooping())
            return resultObj (false, { { "error", "clip loops - turn the loop off first (loopClip on: false)" } });

        juce::ValueTree mirrored;
        double mirroredOffsetBeats = 0.0;
        const bool flipWarp = ac != nullptr && cmd.hasProperty ("reverse") && isWarped (*ac)
                              && (bool) cmd.getProperty ("reverse", false) != ac->getIsReversed();

        if (flipWarp)
            if (auto err = mirroredWarp (*ac, mirrored, mirroredOffsetBeats); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

        auto length = clip->getPosition().getLength().inSeconds();
        auto gain = (double) cmd.getProperty ("gainDb", 0.0);
        const auto normalize = cmd.getProperty ("normalize", {}).toString();
        juce::var normalized;

        if (cmd.hasProperty ("normalize"))
        {
            if (ac == nullptr)
                return resultObj (false, { { "error", "normalize works on audio clips only" } });

            if (normalize != "peak" && normalize != "rms")
                return resultObj (false, { { "error", "normalize must be peak or rms" } });

            if (cmd.hasProperty ("gainDb"))
                return resultObj (false, { { "error", juce::String::fromUTF8 ("normalize sets gainDb itself — send one of them") } });

            const bool rms = normalize == "rms";
            const double target = (double) cmd.getProperty ("targetDb", rms ? normalizeRmsDefaultDb : normalizePeakDefaultDb);

            if (target < -60.0 || target > 0.0)
                return resultObj (false, { { "error", "targetDb must be -60..0 dBFS" } });

            double measured = 0.0;
            const bool reversed = cmd.hasProperty ("reverse") ? (bool) cmd.getProperty ("reverse", false) : ac->getIsReversed();

            if (auto err = measureClipLevel (ctx, *ac, rms, reversed, measured); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            gain = std::round ((target - measured) * 100.0) / 100.0;

            if (gain < -48.0 || gain > 24.0)
                return resultObj (false, { { "error", "normalizing needs " + juce::String (gain, 1) + " dB of clip gain, more than -48..24 allows" } });

            normalized = resultObj (true, { { "mode", normalize }, { "measuredDb", std::round (measured * 100.0) / 100.0 },
                                            { "targetDb", target } });
            normalized.getDynamicObject()->removeProperty ("ok");
        }
        auto fadeIn = (double) cmd.getProperty ("fadeIn", 0.0), fadeOut = (double) cmd.getProperty ("fadeOut", 0.0);
        auto transpose = (int) cmd.getProperty ("transpose", 0);
        auto curveName = cmd.getProperty ("fadeCurve", "linear").toString();
        te::AudioFadeCurve::Type curve = te::AudioFadeCurve::linear;

        if (cmd.hasProperty ("gainDb") && (gain < -48.0 || gain > 24.0))
            return resultObj (false, { { "error", ac != nullptr ? "gainDb must be -48..24 for audio clips" : "gainDb must be -48..24 for MIDI clips" } });

        // MIDI clip level: behind the instrument (ClipLevel.h) — not at one
        // that other tracks play too
        if (mc != nullptr && cmd.hasProperty ("gainDb") && gain != 0.0)
            if (auto blocked = clipLevelBlocker (*ctx.edit, *tracks[trackIndex]); blocked.isNotEmpty())
                return resultObj (false, { { "error", blocked } });

        if ((cmd.hasProperty ("fadeIn") || cmd.hasProperty ("fadeOut") || cmd.hasProperty ("fadeCurve") || cmd.hasProperty ("reverse")
             || cmd.hasProperty ("crossfade")) && ac == nullptr)
            return resultObj (false, { { "error", "fades, crossfade and reverse work on audio clips only" } });

        if (cmd.hasProperty ("crossfade") && ! cmd.getProperty ("crossfade", {}).isBool())
            return resultObj (false, { { "error", "crossfade must be true or false" } });

        if (fadeIn < 0.0 || fadeOut < 0.0 || (ac != nullptr && (cmd.hasProperty ("fadeIn") ? fadeIn : ac->getFadeIn().inSeconds())
                                                               + (cmd.hasProperty ("fadeOut") ? fadeOut : ac->getFadeOut().inSeconds()) > length + 1e-6))
            return resultObj (false, { { "error", "fades must be >= 0 and fit into the clip together (" + juce::String (length, 3) + " s)" } });

        if (cmd.hasProperty ("fadeCurve"))
        {
            if (curveName == "linear") curve = te::AudioFadeCurve::linear;
            else if (curveName == "convex") curve = te::AudioFadeCurve::convex;
            else if (curveName == "concave") curve = te::AudioFadeCurve::concave;
            else if (curveName == "sCurve") curve = te::AudioFadeCurve::sCurve;
            else if (curveName != "auto") return resultObj (false, { { "error", "fadeCurve must be linear, convex, concave, sCurve or auto" } });
        }

        if (cmd.hasProperty ("transpose"))
        {
           #if ! UNIDAW_WITH_RUBBERBAND
            if (ac != nullptr && transpose != 0)
                return resultObj (false, { { "error", juce::String::fromUTF8 ("transposing audio needs the time-stretcher (run tools/fetch_ml.sh and rebuild) — use a Pitch Shifter module on the track meanwhile") } });
           #endif

            if (transpose < -48 || transpose > 48)
                return resultObj (false, { { "error", "transpose must be -48..48 semitones" } });

            if (mc != nullptr)
            {
                const int delta = transpose - (int) mc->state.getProperty (transposeProp, 0);

                for (auto* n : mc->getSequence().getNotes())
                    if (n->getNoteNumber() + delta < 0 || n->getNoteNumber() + delta > 127)
                        return resultObj (false, { { "error", "transpose moves a note out of 0..127" } });
            }
        }

        // Set
        if (cmd.hasProperty ("alias"))
            unlinkClip (*clip);

        AliasEdit alias (*clip);

        if (cmd.hasProperty ("gainDb") || normalized.isObject())
        {
            if (ac != nullptr)
                ac->setGainDB ((float) gain);
            else if (mc != nullptr)
                setMidiClipLevelDb (*mc, gain);
        }

        if (ac != nullptr)
        {
            // fadeCurve: when set explicitly it stays; "auto" hands it
            // back to dawd (convex where the clip crossfades, otherwise linear)
            if (cmd.hasProperty ("fadeCurve"))
            {
                setFadeCurveAuto (*ac, curveName == "auto");

                if (curveName != "auto")
                {
                    ac->setFadeInType (curve);
                    ac->setFadeOutType (curve);
                }
            }

            if (cmd.hasProperty ("fadeIn"))
                ac->setFadeIn (te::TimeDuration::fromSeconds (fadeIn));

            if (cmd.hasProperty ("fadeOut"))
                ac->setFadeOut (te::TimeDuration::fromSeconds (fadeOut));

            // Crossfade (2026-10-25): the engine's autoCrossfade — if the
            // clip overlaps a neighbour on the lane, it fades across the
            // overlap (instead of its fade on this side); follows
            // moving and trimming by itself. Real crossfade = on
            // both clips
            if (cmd.hasProperty ("crossfade"))
                ac->setAutoCrossfade ((bool) cmd.getProperty ("crossfade", false));

            if (cmd.hasProperty ("reverse"))
            {
                const auto pos = ac->getPosition();
                ac->setIsReversed ((bool) cmd.getProperty ("reverse", false));

                // Warped: the engine's offset assumes an even tempo of the
                // file — markers and offset from mirroredWarp instead
                if (flipWarp)
                {
                    ac->state.removeChild (ac->state.getChildWithName (warpTreeId), nullptr);
                    ac->state.appendChild (mirrored, nullptr);
                    const auto bps = ctx.edit->tempoSequence.getBeatsPerSecondAt (pos.getStart());
                    ac->setPosition ({ pos.time, te::TimeDuration::fromSeconds (mirroredOffsetBeats / bps) });
                    ctx.edit->restartPlayback();   // DAWDWARP is not on the graph by itself (warpClip)
                }

                if (! waitForClipRenders (*ctx.edit))
                    return resultObj (false, { { "error", "reversing timed out" } });
            }
        }

        // MIDI absolute like audio (field test 1d: transpose 0 did not
        // reset): shifted by the difference to the remembered state
        if (mc != nullptr && cmd.hasProperty ("transpose"))
        {
            const int delta = transpose - (int) mc->state.getProperty (transposeProp, 0);

            for (auto* n : mc->getSequence().getNotes())
                n->setNoteNumber (n->getNoteNumber() + delta, nullptr);

            mc->state.setProperty (transposeProp, transpose, nullptr);
        }

        // Audio: pitch via the time stretcher (tempo stays); absolute
        if (ac != nullptr && cmd.hasProperty ("transpose"))
        {
            // Real-time stretching instead of a proxy file: the engine renders the
            // proxy via timers of the message thread — a render before that
            // waited for it and blocked
            ac->setUsesProxy (false);
            ac->setPitchChange ((float) transpose);
        }

        // Name and crossfade belong to the single clip
        juce::StringArray linked;

        for (auto key : { "gainDb", "normalize", "fadeIn", "fadeOut", "fadeCurve", "transpose", "reverse" })
            if (cmd.hasProperty (key))
            {
                linked = alias.apply();
                break;
            }

        if (ac != nullptr)
            refreshAutoCrossfades (*ctx.edit);   // managed curve already in the response

        const bool renaming = cmd.hasProperty ("rename") && rename != name;

        if (renaming)
            clip->setName (rename);

        saveCurrentEdit (ctx);

        // One action per clip (coalesce over track + name); the record
        // holds the last command
        auto params = cmd.clone();
        params.getDynamicObject()->removeProperty ("op");
        recordNodeAction (ctx, "process", "setClip", params, {}, true);

        if (renaming)
            favoriteFollows (ctx, trackIndex, name, trackIndex, rename);

        auto res = resultObj (true, { { "track", trackIndex }, { "name", renaming ? rename : name } });

        if (renaming)
            res.getDynamicObject()->setProperty ("renamedFrom", name);

        addLinked (res, linked);
        auto* o = res.getDynamicObject();

        if (ac != nullptr)
        {
            o->setProperty ("gainDb", std::round (ac->getGainDB() * 100.0) / 100.0);
            o->setProperty ("fadeIn", ac->getFadeIn().inSeconds());
            o->setProperty ("fadeOut", ac->getFadeOut().inSeconds());
            o->setProperty ("fadeCurve", fadeCurveName (ac->getFadeInType()));
            o->setProperty ("fadeCurveAuto", isFadeCurveAuto (*ac));
            o->setProperty ("reversed", ac->getIsReversed());
            o->setProperty ("transpose", (double) ac->getPitchChange());
            o->setProperty ("crossfade", ac->getAutoCrossfade());

            if (normalized.isObject())
                o->setProperty ("normalized", normalized);
        }
        else if (mc != nullptr)
        {
            o->setProperty ("gainDb", std::round (midiClipLevelDb (*mc) * 100.0) / 100.0);
            o->setProperty ("transpose", (int) mc->state.getProperty (transposeProp, 0));

            // The level sits behind the instrument (ClipLevel.h) — without one
            // it waits for it
            if (cmd.hasProperty ("gainDb") && gain != 0.0)
            {
                juce::String inst;
                auto* group = laneGroupOf (*tracks[trackIndex]) != nullptr ? laneGroupOf (*tracks[trackIndex]) : tracks[trackIndex];
                faderTrackOf (*ctx.edit, *group, nullptr, &inst);

                if (inst.isEmpty())
                    o->setProperty ("hint", juce::String::fromUTF8 ("no instrument plays this track yet — the level applies once one does (addPlugin an instrument)"));
            }
        }

        return res;
    }

    // Change an audio clip in tempo (Rubberband): ratio = playback speed
    // (2 = twice as fast; the clip then covers the same material),
    // followTempo = the clip follows the tempo of the section(s) — sourceBpm is
    // the tempo of the recording (without it: detectTempo measures it).
    // followTempo: false or a ratio ends that: without ratio the clip gets the
    // speed back that it had before (warpClip: 1). mode melodic
    // (default) | percussive. The clip may grow past the section end
    // (auto-section behind the last one).
    juce::var opStretchClip (DawdContext& ctx, const juce::var& cmd)
    {
       #if ! UNIDAW_WITH_RUBBERBAND
        juce::ignoreUnused (cmd);
        return resultObj (false, { { "error", juce::String::fromUTF8 ("unidaw was built without Rubberband — run tools/fetch_ml.sh, then rebuild (bash tests/run.sh)") } });
       #else
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* ac = dynamic_cast<te::AudioClipBase*> (findClipByName (*tracks[trackIndex], name));

        if (ac == nullptr)
            return resultObj (false, { { "error", "no such audio clip: " + name } });

        if (auto e = araClipError (*ac); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        // Warp markers set the tempo themselves; the engine does not convert a loop
        // correctly on a tempo change (loopClip)
        if (isWarped (*ac))
            return resultObj (false, { { "error", "clip is warped - clear the warp markers first (warpClip clear: true)" } });

        if (ac->isLooping())
            return resultObj (false, { { "error", "clip loops - turn the loop off first (loopClip on: false)" } });

        const bool follow = (bool) cmd.getProperty ("followTempo", false);

        if (follow ? cmd.hasProperty ("ratio") : ! cmd.hasProperty ("ratio") && ! cmd.hasProperty ("followTempo"))
            return resultObj (false, { { "error", "need ratio (playback speed) or followTempo: true/false" } });

        // The engine keeps the speed of a clip while it follows the tempo
        auto ratio = (double) cmd.getProperty ("ratio", ac->getSpeedRatio());

        if (! follow && (ratio < 0.25 || ratio > 4.0))
            return resultObj (false, { { "error", "ratio must be 0.25..4" } });

        auto mode = cmd.getProperty ("mode", "melodic").toString();

        if (mode != "melodic" && mode != "percussive")
            return resultObj (false, { { "error", "mode must be melodic or percussive" } });

        auto file = ac->getOriginalFile();
        te::AudioFile af (*ctx.engine, file);

        if (! af.isValid())
            return resultObj (false, { { "error", "cannot read the clip's audio" } });

        double sourceBpm = (double) cmd.getProperty ("sourceBpm", 0.0);

        if (follow && cmd.hasProperty ("sourceBpm") && (sourceBpm < 20.0 || sourceBpm > 300.0))
            return resultObj (false, { { "error", "sourceBpm must be 20..300" } });

        if (follow && sourceBpm <= 0.0)
        {
            std::unique_ptr<juce::AudioFormatReader> reader (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (file));

            if (reader == nullptr)
                return resultObj (false, { { "error", "cannot read the clip's audio" } });

            auto tempo = analysis::detectClipTempo (analysis::loadMono (*reader, 0, reader->lengthInSamples), false);

            if (! tempo.valid)
                return resultObj (false, { { "error", juce::String::fromUTF8 ("no steady pulse in the clip — give its tempo: Source BPM in the Clip settings (sourceBpm)") } });

            sourceBpm = std::round (tempo.bpm * 10.0) / 10.0;
        }

        auto pos = ac->getPosition();
        auto start = pos.getStart().inSeconds();
        AliasEdit alias (*ac);
        // Seconds of the audio the clip covers now, whatever its tempo comes from:
        // it keeps covering them
        const double fromSource = clipSourceTime (*ac, 0.0);
        double material = clipSourceTime (*ac, pos.getLength().inSeconds()) - fromSource;

        // A faster song tempo leaves the clip its seconds, so it reaches past the
        // end of the file: no silence at its end once it stops following
        if (! follow && ac->getAutoTempo() && fromSource < af.getLength())
            material = juce::jmin (material, af.getLength() - fromSource);

        ac->setUsesProxy (false);   // real-time stretching (see setClip transpose)
        ac->setTimeStretchMode (mode == "percussive" ? te::TimeStretcher::rubberbandPercussive : te::TimeStretcher::rubberbandMelodic);
        double newLength = 0.0, newOffset = 0.0;

        if (follow)
        {
            // Material in beats of the recording -> length in the tempo of the song
            ac->getLoopInfo().setBpm (sourceBpm, af.getInfo());
            ac->setAutoTempo (true);
            newLength = beatsToSeconds (*ctx.edit, start, material * sourceBpm / 60.0);
            newOffset = fromSource * sourceBpm / 60.0 / ctx.edit->tempoSequence.getBeatsPerSecondAt (pos.getStart());
        }
        else
        {
            ac->setAutoTempo (false);
            ac->setSpeedRatio (ratio);
            newLength = material / ratio;
            newOffset = fromSource / ratio;
        }

        ac->setPosition ({ { pos.getStart(), pos.getStart() + te::TimeDuration::fromSeconds (newLength) },
                           te::TimeDuration::fromSeconds (newOffset) });
        const auto linked = alias.apply();

        auto newSection = autoSection (*ctx.edit);
        saveCurrentEdit (ctx);

        auto params = cmd.clone();
        params.getDynamicObject()->removeProperty ("op");
        params.getDynamicObject()->setProperty ("sourceBpm", sourceBpm);
        recordNodeAction (ctx, "process", "stretchClip", params, {}, true);
        recordAutoSection (ctx, newSection);

        auto res = resultObj (true, { { "track", trackIndex }, { "name", name },
                                      { "length", ac->getPosition().getLength().inSeconds() },
                                      { "followTempo", ac->getAutoTempo() }, { "mode", mode } });

        addLinked (res, linked);

        if (follow)
            res.getDynamicObject()->setProperty ("sourceBpm", sourceBpm);
        else
            res.getDynamicObject()->setProperty ("ratio", ac->getSpeedRatio());

        return withAutoSection (res, newSection);
       #endif
    }

    namespace
    {
        // File that the clip plays
        void setClipFile (DawdContext& ctx, te::AudioClipBase& ac, const juce::File& f)
        {
            ac.getSourceFileReference().setToFile (f, te::SourceFileReference::PathStyle::chooseBest, true);
            ctx.engine->getAudioFileManager().validateFile (te::AudioFile (*ctx.engine, f), true);
        }

        // Point in the clip (seconds from start) at which the source second
        // plays — inverse of clipSourceTime for clips without loop
        double clipTimeOfSource (te::AudioClipBase& ac, double source)
        {
            double lo = 0.0, hi = 1.0;

            if (clipSourceTime (ac, lo) >= source)
                return 0.0;

            while (clipSourceTime (ac, hi) < source && hi < 1.0e5)
                hi *= 2.0;

            for (int i = 0; i < 60; ++i)
            {
                auto mid = 0.5 * (lo + hi);
                (clipSourceTime (ac, mid) < source ? lo : hi) = mid;
            }

            return 0.5 * (lo + hi);
        }

        juce::String fmt3 (double v)    { return juce::String (v, 3); }

        bool isNumber (const juce::var& v)  { return v.isDouble() || v.isInt() || v.isInt64(); }
    }

    // Warp markers (2026-10-26): pin source seconds of the audio to beats from the
    // clip start; between the markers Rubberband stretches on
    // playback in real time (since 2026-10-31: patch tracktion-warp-realtime,
    // one stretcher, no render, no file). The clip then follows the tempo
    // (followTempo): tempo of the material = mean between first and last
    // marker, there source and warp lie the same, outside it plays in
    // this tempo. markers replaces all, detect sets them from the beats of
    // detectTempo, clear removes them (the clip keeps following the tempo).
    // Length: the same material as before.
    juce::var opWarpClip (DawdContext& ctx, const juce::var& cmd)
    {
       #if ! UNIDAW_WITH_RUBBERBAND
        juce::ignoreUnused (ctx, cmd);
        return resultObj (false, { { "error", juce::String::fromUTF8 ("unidaw was built without Rubberband — run tools/fetch_ml.sh, then rebuild (bash tests/run.sh)") } });
       #else
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* ac = dynamic_cast<te::AudioClipBase*> (findClipByName (*tracks[trackIndex], name));

        if (ac == nullptr)
            return resultObj (false, { { "error", "no such audio clip: " + name } });

        if (auto e = araClipError (*ac); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        const bool clear = (bool) cmd.getProperty ("clear", false);
        const bool detect = (bool) cmd.getProperty ("detect", false);

        if ((int) clear + (int) detect + (int) cmd.hasProperty ("markers") != 1)
            return resultObj (false, { { "error", "need markers: [{source, beat}], detect: true or clear: true" } });

        // Reversed clip: source counts in the reversed audio as it plays
        // (second 0 = end of the file; setClip reverse mirrors the markers)
        if (ac->isLooping())
            return resultObj (false, { { "error", "clip loops - turn the loop off first (loopClip on: false), warp, then loop again" } });

        auto mode = cmd.getProperty ("mode", {}).toString();

        if (cmd.hasProperty ("mode") && mode != "melodic" && mode != "percussive")
            return resultObj (false, { { "error", "mode must be melodic or percussive" } });

        if (cmd.hasProperty ("sourceBpm") && (! isNumber (cmd.getProperty ("sourceBpm", {}))
                                              || (double) cmd.getProperty ("sourceBpm", 0.0) < 30.0 || (double) cmd.getProperty ("sourceBpm", 0.0) > 300.0))
            return resultObj (false, { { "error", "sourceBpm must be 30..300" } });

        auto file = unwarpedFile (*ac);   // markers always point to the original file
        te::AudioFile af (*ctx.engine, file);

        if (! af.isValid())
            return resultObj (false, { { "error", "cannot read the clip's audio" } });

        const double fileLen = af.getLength();
        AliasEdit alias (*ac);
        const auto pos = ac->getPosition();
        const double start = pos.getStart().inSeconds();
        const double fromSource = juce::jlimit (0.0, fileLen, clipSourceTime (*ac, 0.0));
        const double endSource = juce::jlimit (0.0, fileLen, clipSourceTime (*ac, pos.getLength().inSeconds()));

        auto detectedTempo = [&] () -> analysis::TempoResult
        {
            std::unique_ptr<juce::AudioFormatReader> reader (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (file));

            if (reader == nullptr)
                return {};

            auto tempo = analysis::detectClipTempo (analysis::loadMono (*reader, 0, reader->lengthInSamples), true);

            // Reversed: the beats in the audio as it plays
            if (ac->getIsReversed())
            {
                for (auto& b : tempo.beats)
                    b = fileLen - b;

                std::reverse (tempo.beats.begin(), tempo.beats.end());
            }

            return tempo;
        };

        // Place the clip on the material: offsetBeats = beats of the material before
        // the clip start, end = where the old end material lies now
        auto place = [&] (double offsetBeats, double bpm)
        {
            auto bps = ctx.edit->tempoSequence.getBeatsPerSecondAt (pos.getStart());
            auto newLen = pos.getLength().inSeconds();
            auto endBeat = sourceToWarp (*ac, endSource) * bpm / 60.0 - offsetBeats;

            if (endBeat > 1.0e-3)
                newLen = beatsToSeconds (*ctx.edit, start, endBeat);

            ac->setPosition ({ { pos.getStart(), pos.getStart() + te::TimeDuration::fromSeconds (newLen) },
                               te::TimeDuration::fromSeconds (offsetBeats / bps) });
        };

        double bpm = 0.0;
        juce::var clamped;   // clamp: the marker that moved to the limit

        if (clear)
        {
            if (! isWarped (*ac))
                return resultObj (false, { { "error", "clip has no warp markers" } });

            bpm = ac->getLoopInfo().getBpm (af.getInfo());

            // Reversed: the engine plays its reversed copy of this file
            if (ac->getOriginalFile() != file)
                setClipFile (ctx, *ac, file);

            ac->state.removeChild (ac->state.getChildWithName (warpTreeId), nullptr);
            ac->getLoopInfo().setBpm (bpm, af.getInfo());
            place (fromSource * bpm / 60.0, bpm);
        }
        else
        {
            // User markers (source, beat from clip start)
            std::vector<std::pair<double, double>> user;

            if (detect)
            {
                auto tempo = detectedTempo();

                if (! tempo.valid || tempo.beats.size() < 2)
                    return resultObj (false, { { "error", juce::String::fromUTF8 ("no steady pulse in the clip — set markers yourself, or use Follow tempo with Source BPM in the Clip settings (stretchClip sourceBpm)") } });

                auto firstInClip = [&]
                {
                    size_t k = 0;

                    while (k < tempo.beats.size() && tempo.beats[k] < fromSource - 0.01)
                        ++k;

                    return k;
                };

                size_t k0 = firstInClip();

                if (k0 >= tempo.beats.size())
                    return resultObj (false, { { "error", "no beat inside the clip" } });

                // Fast loops are often heard at half their tempo. A tempo the
                // clip has already (Source BPM) or that comes with the command
                // decides; else a clip that starts half a beat before its first
                // beat starts on a beat of the double tempo
                const double heard = 60.0 * (double) (tempo.beats.size() - 1) / (tempo.beats.back() - tempo.beats.front());
                const double given = cmd.hasProperty ("sourceBpm") ? (double) cmd.getProperty ("sourceBpm", 0.0)
                                   : ac->getAutoTempo()            ? ac->getLoopInfo().getBpm (af.getInfo())
                                                                   : 0.0;
                auto isGiven = [&] (double b) { return std::abs (given / b - 1.0) < 0.04; };
                const double half = 0.5 * (k0 + 1 < tempo.beats.size() ? tempo.beats[k0 + 1] - tempo.beats[k0] : 60.0 / heard);
                const bool startsHalfway = heard < 100.0 && std::abs (tempo.beats[k0] - half - fromSource) < 0.15 * half;

                if (isGiven (heard * 2.0) || (startsHalfway && ! cmd.hasProperty ("sourceBpm")))
                {
                    std::vector<double> twice;

                    // A hit right at the start may be heard a little before it
                    if (auto before = tempo.beats.front() - half; before > -0.03)
                        twice.push_back (juce::jmax (0.0, before));

                    for (size_t k = 0; k < tempo.beats.size(); ++k)
                    {
                        twice.push_back (tempo.beats[k]);

                        if (k + 1 < tempo.beats.size())
                            twice.push_back (0.5 * (tempo.beats[k] + tempo.beats[k + 1]));
                        else if (auto after = tempo.beats[k] + 30.0 / heard; after < fileLen - 0.03)
                            twice.push_back (after);
                    }

                    tempo.beats = twice;
                    k0 = firstInClip();
                }
                else if (isGiven (heard * 0.5) && tempo.beats.size() - k0 > 2)
                {
                    std::vector<double> every2nd;

                    for (size_t k = k0 % 2; k < tempo.beats.size(); k += 2)
                        every2nd.push_back (tempo.beats[k]);

                    tempo.beats = every2nd;
                    k0 = firstInClip();
                }

                // The first beat in the clip stays where it is (on the
                // next whole beat from clip start), each further one a
                // beat later
                auto b0 = std::round (secondsToBeats (*ctx.edit, start, clipTimeOfSource (*ac, tempo.beats[k0])));

                for (size_t k = 0; k < tempo.beats.size(); ++k)
                    user.push_back ({ tempo.beats[k], b0 + (double) k - (double) k0 });
            }
            else
            {
                auto* arr = cmd.getProperty ("markers", {}).getArray();
                const juce::String shape ("markers must be a list of {source, beat} (source: seconds in the audio file, beat: beats from the clip start)");

                if (arr == nullptr || arr->isEmpty())
                    return resultObj (false, { { "error", shape } });

                for (auto& m : *arr)
                {
                    if (m.getDynamicObject() == nullptr || ! isNumber (m.getProperty ("source", {})) || ! isNumber (m.getProperty ("beat", {})))
                        return resultObj (false, { { "error", shape } });

                    auto s = (double) m.getProperty ("source", 0.0);

                    if (s < 0.0 || s > fileLen + 1.0e-6)
                        return resultObj (false, { { "error", "marker source must lie inside the audio file (0.." + fmt3 (fileLen) + " s)" } });

                    user.push_back ({ juce::jmin (s, fileLen), (double) m.getProperty ("beat", 0.0) });
                }

                std::sort (user.begin(), user.end());
            }

            // Rules of a list from two markers on: ascending, tempo of the material
            // (mean first to last marker) 30..1000 BPM, between
            // neighbours 0.25..4x, material not only after the clip start
            auto rulesError = [] (const std::vector<std::pair<double, double>>& u) -> juce::String
            {
                for (size_t i = 1; i < u.size(); ++i)
                    if (u[i].first - u[i - 1].first < 1.0e-4 || u[i].second <= u[i - 1].second)
                        return "markers must rise together: a later source time needs a later beat (at " + fmt3 (u[i].first) + " s)";

                if (u.size() < 2)
                    return {};

                auto b = 60.0 * (u.back().second - u.front().second) / (u.back().first - u.front().first);

                if (b < 30.0 || b > 1000.0)
                    return "the markers give the audio " + juce::String (b, 1) + " BPM (first to last marker) - must be 30..1000";

                for (size_t i = 1; i < u.size(); ++i)
                {
                    auto speed = (u[i].first - u[i - 1].first) / ((u[i].second - u[i - 1].second) * 60.0 / b);

                    if (speed < 0.25 || speed > 4.0)
                        return "between the markers at " + fmt3 (u[i - 1].first) + " s and " + fmt3 (u[i].first)
                               + " s the audio would play at " + juce::String (speed, 2) + "x its tempo - allowed is 0.25..4";
                }

                if (u.front().first * b / 60.0 - u.front().second < -1.0e-6)
                    return "the audio would start after the clip start (marker at " + fmt3 (u.front().first) + " s on beat "
                           + juce::String (u.front().second, 3) + ") - lower the beats or move the clip later (moveClip)";

                return {};
            };

            // clamp: a dragged marker (same source, other beat than
            // saved) past the limit moves up to it instead of being rejected
            // (Flow UI; manual check 2026-10-31) — searched between old and
            // desired beat, the rule stays here
            if ((bool) cmd.getProperty ("clamp", false) && ! detect && rulesError (user).isNotEmpty())
            {
                auto old = warpMarkersOf (*ac);
                int moved = -1;
                double oldBeat = 0.0;

                if (old.size() == (int) user.size())
                    for (size_t i = 0; i < user.size(); ++i)
                    {
                        auto ob = (double) old[(int) i].getProperty ("beat", 0.0);

                        if (std::abs ((double) old[(int) i].getProperty ("source", 0.0) - user[i].first) > 2.0e-3)
                        {
                            moved = -2;
                            break;
                        }

                        if (std::abs (ob - user[i].second) > 1.0e-3)
                        {
                            if (moved != -1) { moved = -2; break; }
                            moved = (int) i;
                            oldBeat = ob;
                        }
                    }

                if (moved >= 0)
                {
                    auto want = user[(size_t) moved].second;
                    auto at = [&] (double t) { auto u = user; u[(size_t) moved].second = oldBeat + t * (want - oldBeat); return u; };

                    if (rulesError (at (0.0)).isEmpty())
                    {
                        double lo = 0.0, hi = 1.0;

                        for (int k = 0; k < 40; ++k)
                        {
                            auto mid = 0.5 * (lo + hi);
                            (rulesError (at (mid)).isEmpty() ? lo : hi) = mid;
                        }

                        // to 1/1000 beat, towards the old position (stays allowed)
                        auto b = oldBeat + lo * (want - oldBeat);
                        b = want > oldBeat ? std::floor (b * 1000.0) / 1000.0 : std::ceil (b * 1000.0) / 1000.0;
                        user[(size_t) moved].second = b;
                        clamped = juce::var (new juce::DynamicObject());
                        clamped.getDynamicObject()->setProperty ("source", fmt3 (user[(size_t) moved].first).getDoubleValue());
                        clamped.getDynamicObject()->setProperty ("beat", b);
                        clamped.getDynamicObject()->setProperty ("asked", want);
                    }
                }
            }

            if (auto err = rulesError (user); err.isNotEmpty())
            {
                // Nobody set these markers: name a way that works
                if (detect && err.startsWith ("the audio would start"))
                    err = juce::String::fromUTF8 ("the first beat heard in the clip (") + fmt3 (user.front().first)
                          + juce::String::fromUTF8 (" s) does not fit on a beat of the song — use Follow tempo with Source BPM in the Clip settings (stretchClip sourceBpm), or set markers yourself");

                return resultObj (false, { { "error", err } });
            }

            // Tempo of the material: mean between first and last marker;
            // a single marker: sourceBpm, the previous tempo or measured
            if (user.size() >= 2)
                bpm = 60.0 * (user.back().second - user.front().second) / (user.back().first - user.front().first);
            else if (cmd.hasProperty ("sourceBpm"))
                bpm = (double) cmd.getProperty ("sourceBpm", 0.0);
            else if (ac->getAutoTempo())
                bpm = ac->getLoopInfo().getBpm (af.getInfo());
            else if (auto tempo = detectedTempo(); tempo.valid)
                bpm = std::round (tempo.bpm * 10.0) / 10.0;
            else
                return resultObj (false, { { "error", "one marker needs the tempo of the audio: pass sourceBpm (no steady pulse found)" } });

            if (bpm < 30.0 || bpm > 1000.0)
                return resultObj (false, { { "error", "the markers give the audio " + juce::String (bpm, 1) + " BPM (first to last marker) - must be 30..1000" } });

            // Beats of the material before the clip start: the first marker lies
            // on its source second (tempo 1 before it up to the file start)
            auto offsetBeats = user.front().first * bpm / 60.0 - user.front().second;

            if (offsetBeats < -1.0e-6)
                return resultObj (false, { { "error", "the audio would start after the clip start (marker at " + fmt3 (user.front().first) + " s on beat "
                                                      + juce::String (user.front().second, 3) + ") - lower the beats or move the clip later (moveClip)" } });

            offsetBeats = juce::jmax (0.0, offsetBeats);
            std::vector<std::pair<double, double>> warp;

            for (auto& [source, beat] : user)
                warp.push_back ({ source, (beat + offsetBeats) * 60.0 / bpm });

            // The original file is played like a clip with followTempo;
            // the engine guides it through the markers in real time
            // (getWarpPointsForClip): one stretcher, its ratio per
            // fed chunk from the marker map, +-5 ms like the former
            // offline render. The engine's WarpMap (second stretcher, tempo
            // per block) hit the beats only to +-20 ms or ~90 ms
            if (mode.isNotEmpty())
                ac->setTimeStretchMode (mode == "percussive" ? te::TimeStretcher::rubberbandPercussive : te::TimeStretcher::rubberbandMelodic);
            else if (ac->getTimeStretchMode() != te::TimeStretcher::rubberbandPercussive)
                ac->setTimeStretchMode (te::TimeStretcher::rubberbandMelodic);

            ac->setUsesProxy (false);   // real-time stretching (see stretchClip)

            if (! ac->getAutoTempo())
                ac->setSpeedRatio (1.0);

            if (ac->getOriginalFile() != file)
                setClipFile (ctx, *ac, file);

            ac->state.removeChild (ac->state.getChildWithName (warpTreeId), nullptr);
            juce::ValueTree tree (warpTreeId);
            tree.setProperty ("source", file.getFullPathName(), nullptr);
            tree.setProperty ("length", fileLen, nullptr);
            tree.setProperty ("realtime", true, nullptr);

            for (auto& [source, w] : warp)
            {
                juce::ValueTree m ("MARKER");
                m.setProperty ("source", source, nullptr);
                m.setProperty ("warp", w, nullptr);
                tree.appendChild (m, nullptr);
            }

            ac->state.appendChild (tree, nullptr);
            ac->getLoopInfo().setBpm (bpm, af.getInfo());
            ac->setAutoTempo (true);
            place (offsetBeats, bpm);
        }

        const auto linked = alias.apply();

        // The engine does not change DAWDWARP on the graph by itself: rebuild,
        // playback keeps playing with the new markers right away
        ctx.edit->restartPlayback();

        auto newSection = autoSection (*ctx.edit);
        saveCurrentEdit (ctx);

        auto params = cmd.clone();
        params.getDynamicObject()->removeProperty ("op");
        recordNodeAction (ctx, "process", "warpClip", params, {}, true);
        recordAutoSection (ctx, newSection);

        auto newPos = ac->getPosition();
        auto res = resultObj (true, { { "track", trackIndex }, { "name", name }, { "warped", isWarped (*ac) },
                                      { "markers", warpMarkersOf (*ac) }, { "sourceBpm", std::round (bpm * 100.0) / 100.0 },
                                      { "start", newPos.getStart().inSeconds() }, { "length", newPos.getLength().inSeconds() } });

        addLinked (res, linked);

        if (clamped.isObject())
            res.getDynamicObject()->setProperty ("clamped", clamped);

        return withAutoSection (res, newSection);
       #endif
    }

    // Loop in the audio clip (2026-10-26): loop range in seconds of the file
    // (start/length) or, for clips that follow the tempo, in beats of the
    // material (startBeat/lengthBeats); offset = where in the loop the clip
    // starts; count = length of the clip in loop passes. Without range:
    // the previous loop or what the clip shows. on: false switches off
    // (the clip then shows one pass). Time path only with speed 1: the
    // engine does not convert the loop start there with the tempo.
    juce::var opLoopClip (DawdContext& ctx, const juce::var& cmd)
    {
        auto trackIndex = (int) (double) cmd.getProperty ("track", -1.0);
        auto name = cmd.getProperty ("name", {}).toString();
        auto tracks = userTracks (*ctx.edit);

        if (trackIndex < 0 || trackIndex >= tracks.size())
            return resultObj (false, { { "error", "no such track" } });

        auto* ac = dynamic_cast<te::AudioClipBase*> (findClipByName (*tracks[trackIndex], name));

        if (ac == nullptr)
            return resultObj (false, { { "error", "no such audio clip: " + name } });

        auto has = [&] (const char* p) { return cmd.hasProperty (p); };
        AliasEdit alias (*ac);
        const auto pos = ac->getPosition();
        const double start = pos.getStart().inSeconds();

        if (! (bool) cmd.getProperty ("on", true))
        {
            if (! ac->isLooping())
                return resultObj (false, { { "error", "clip does not loop" } });

            ac->disableLooping();
        }
        else
        {
            const bool beats = ac->getAutoTempo();

            if (ac->getIsReversed())
                return resultObj (false, { { "error", "clip is reversed - loops need forward audio (setClip reverse: false first)" } });

            if (! beats && std::abs (ac->getSpeedRatio() - 1.0) > 1.0e-6)
                return resultObj (false, { { "error", "clip plays at speed " + juce::String (ac->getSpeedRatio(), 3)
                                                      + " (stretchClip ratio) - a loop needs speed 1 or a clip that follows the tempo (stretchClip followTempo)" } });

            if ((has ("start") || has ("length") || has ("offset")) && (has ("startBeat") || has ("lengthBeats") || has ("offsetBeats")))
                return resultObj (false, { { "error", "use start/length/offset (seconds of the audio file) or startBeat/lengthBeats/offsetBeats, not both" } });

            if (! beats && (has ("startBeat") || has ("lengthBeats") || has ("offsetBeats")))
                return resultObj (false, { { "error", "startBeat/lengthBeats/offsetBeats need a clip that follows the tempo (stretchClip followTempo or warpClip) - use start/length/offset in seconds" } });

            for (auto* p : { "start", "length", "offset", "startBeat", "lengthBeats", "offsetBeats", "count" })
                if (has (p) && ! isNumber (cmd.getProperty (p, {})))
                    return resultObj (false, { { "error", juce::String (p) + " must be a number" } });

            te::AudioFile af (*ctx.engine, ac->getOriginalFile());

            if (! af.isValid())
                return resultObj (false, { { "error", "cannot read the clip's audio" } });

            const double fileLen = af.getLength();
            const double bpm = beats ? ac->getLoopInfo().getBpm (af.getInfo()) : 0.0;
            const double numBeats = sourceToWarp (*ac, fileLen) * bpm / 60.0;

            // Unit: seconds of the file (time path) or beats of the material
            auto toUnit = [&] (double source) { return beats ? sourceToWarp (*ac, source) * bpm / 60.0 : source; };
            auto toSource = [&] (double unit) { return beats ? warpToSource (*ac, unit * 60.0 / bpm) : unit; };

            double ls = 0.0, ll = 0.0, off = 0.0;

            if (ac->isLooping())
            {
                ls = beats ? ac->getLoopStartBeats().inBeats() : ac->getLoopStart().inSeconds();
                ll = beats ? ac->getLoopLengthBeats().inBeats() : ac->getLoopLength().inSeconds();
                off = beats ? ac->getOffsetInBeats().inBeats() : pos.getOffset().inSeconds();
            }
            else
            {
                // what the clip shows
                auto a = juce::jlimit (0.0, fileLen, clipSourceTime (*ac, 0.0));
                auto b = juce::jlimit (0.0, fileLen, clipSourceTime (*ac, pos.getLength().inSeconds()));
                ls = toUnit (a);
                ll = toUnit (b) - ls;
            }

            if (has ("startBeat") || has ("lengthBeats"))
            {
                auto keepEnd = ls + ll;
                ls = (double) cmd.getProperty ("startBeat", ls);
                ll = has ("lengthBeats") ? (double) cmd.getProperty ("lengthBeats", 0.0) : keepEnd - ls;
            }
            else if (has ("start") || has ("length"))
            {
                auto srcStart = has ("start") ? (double) cmd.getProperty ("start", 0.0) : toSource (ls);
                auto srcLen = has ("length") ? (double) cmd.getProperty ("length", 0.0) : toSource (ls + ll) - srcStart;

                if (srcStart < 0.0 || srcLen <= 0.0 || srcStart + srcLen > fileLen + 1.0e-6)
                    return resultObj (false, { { "error", "loop must lie inside the audio file (0.." + fmt3 (fileLen) + " s) with length > 0" } });

                ls = toUnit (srcStart);
                ll = toUnit (juce::jmin (fileLen, srcStart + srcLen)) - ls;
            }

            if (beats && (ls < -1.0e-6 || ll <= 0.0 || ls + ll > numBeats + 1.0e-3))
                return resultObj (false, { { "error", "loop must lie inside the material (0.." + juce::String (numBeats, 3) + " beats) with length > 0" } });

            if (! beats && (ls < 0.0 || ll <= 0.0 || ls + ll > fileLen + 1.0e-6))
                return resultObj (false, { { "error", "loop must lie inside the audio file (0.." + fmt3 (fileLen) + " s) with length > 0" } });

            if (has ("offsetBeats"))
                off = (double) cmd.getProperty ("offsetBeats", 0.0);
            else if (has ("offset"))
                off = toUnit (toSource (ls) + (double) cmd.getProperty ("offset", 0.0)) - ls;
            else if (! ac->isLooping())
                off = 0.0;

            if (off < -1.0e-6 || off >= ll - 1.0e-6)
                return resultObj (false, { { "error", "offset must lie inside the loop (0.." + (beats ? juce::String (ll, 3) + " beats)" : fmt3 (ll) + " s)") } });

            auto count = (double) cmd.getProperty ("count", 0.0);

            if (has ("count") && count <= 0.0)
                return resultObj (false, { { "error", "count must be > 0" } });

            auto length = pos.getLength().inSeconds();
            off = juce::jmax (0.0, off);

            if (beats)
            {
                ac->setLoopRangeBeats ({ te::BeatPosition::fromBeats (ls), te::BeatPosition::fromBeats (ls + ll) });
                auto bps = ctx.edit->tempoSequence.getBeatsPerSecondAt (pos.getStart());

                if (has ("count"))
                    length = beatsToSeconds (*ctx.edit, start, count * ll);

                ac->setPosition ({ { pos.getStart(), pos.getStart() + te::TimeDuration::fromSeconds (length) }, te::TimeDuration::fromSeconds (off / bps) });
            }
            else
            {
                ac->setLoopRange ({ te::TimePosition::fromSeconds (ls), te::TimePosition::fromSeconds (ls + ll) });

                if (has ("count"))
                    length = count * ll;

                ac->setPosition ({ { pos.getStart(), pos.getStart() + te::TimeDuration::fromSeconds (length) }, te::TimeDuration::fromSeconds (off) });
            }
        }

        const auto linked = alias.apply();
        auto newSection = autoSection (*ctx.edit);
        saveCurrentEdit (ctx);

        auto params = cmd.clone();
        params.getDynamicObject()->removeProperty ("op");
        recordNodeAction (ctx, "process", "loopClip", params, {}, true);
        recordAutoSection (ctx, newSection);

        auto newPos = ac->getPosition();
        auto res = resultObj (true, { { "track", trackIndex }, { "name", name }, { "looping", ac->isLooping() },
                                      { "start", newPos.getStart().inSeconds() }, { "length", newPos.getLength().inSeconds() } });

        addLinked (res, linked);

        if (ac->isLooping())
            res.getDynamicObject()->setProperty ("loop", clipLoopOf (*ac));

        return withAutoSection (res, newSection);
    }
}

