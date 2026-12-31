#include "Ops.h"
#include "AnalysisSource.h"
#include "SoundMatch.h"
#include "../VoiceAnalysis.h"
#include "../DrumAnalysis.h"
#include "../Progress.h"
#include "../Separation.h"
#include "../GuidedSplit.h"
#include "../Transcription.h"
#include "../Clap.h"
#include "../EngineHelpers.h"
#include "../PluginSettings.h"

#include <array>
#include <numeric>
#include <map>
#include <mutex>
#include <set>

// Musicality and sound design of a track (family processing, read-only):
// describeVoice (how it is played), describeTimbre (how it sounds),
// compareVoice (reference stem against your own track, deviations with
// suggestion). The signal processing lives in VoiceAnalysis.cpp.
namespace dawd
{
    namespace
    {
        bool known (double v) { return ! std::isnan (v); }
        juce::var num (double v, double step = 0.01) { return known (v) ? juce::var (std::round (v / step) * step) : juce::var(); }

        struct VoiceData
        {
            AnalysisSource src;
            juce::String gridFrom;
            double bpm = 0.0;
            voice::Voice v;
            voice::Timbre tb;
            bool timbre = false;
            juce::StringArray classes;    // CLAP: "synth pad 0.31", best first
            std::vector<float> classScores;   // per classLabels() entry
            juce::String plugin;          // instrument of the track (own side), otherwise empty
            int minPitch = 21, maxPitch = 108;
            double highPassHz = 0.0;      // Sound with minPitch: everything below filtered out
            transcription::Contour contour;   // basic-pitch pitch salience per frame

            // Instrument timeline: CLAP per bar (or as many bars as needed
            // for a window >= 1.5 s long) — an instrument that only plays
            // in part of the bars disappears in the average over
            // the range (field test 1e: the second synth from bar 2)
            struct Window { int firstBar = 0, lastBar = 0; double start = 0.0, end = 0.0; std::vector<float> scores; juce::StringArray top; };
            struct Change { int bar = 0; double time = 0.0, distance = 0.0; juce::StringArray more, less; };
            std::vector<Window> timeline;
            std::vector<Change> changes;
        };

        // Instrument classes for CLAP (English, like the text search)
        const juce::StringArray& classLabels()
        {
            static const juce::StringArray labels { "synth pad", "synth lead", "synth bass", "pluck synth", "electric piano",
                                                    "acoustic piano", "organ", "string ensemble", "brass section",
                                                    "clean electric guitar", "distorted electric guitar", "acoustic guitar",
                                                    "bass guitar", "bell", "choir" };
            return labels;
        }

        // embedding (optional): the CLAP vector itself (matchSound/tuneSound)
        juce::StringArray classify (const std::vector<std::vector<float>>& stereo, double rate, std::vector<float>& scores,
                                    std::vector<float>* embedding = nullptr)
        {
            juce::StringArray out;
            scores.clear();

            if (clap::available().isNotEmpty() || stereo.empty() || stereo[0].empty())
                return out;

            // Mono at 48 kHz, at most 10 s
            std::vector<float> mono (stereo[0].size());

            for (size_t i = 0; i < mono.size(); ++i)
                mono[i] = stereo.size() > 1 ? 0.5f * (stereo[0][i] + stereo[1][i]) : stereo[0][i];

            const double ratio = rate / clap::sampleRate;
            std::vector<float> m48 ((size_t) juce::jmin ((double) clap::windowSamples, (double) mono.size() / ratio));
            juce::LagrangeInterpolator interp;
            interp.process (ratio, mono.data(), m48.data(), (int) m48.size(), (int) mono.size(), 0);

            // describeLayers and compareSeparated call this from the job thread
            static std::mutex encLock;
            static std::vector<std::vector<float>> textVecs;
            juce::String err;
            const std::lock_guard<std::mutex> g (encLock);

            // fill completely first, then remember — an error halfway through would
            // otherwise leave half a vector for later calls
            if (textVecs.empty())
            {
                std::vector<std::vector<float>> vecs;

                for (auto& l : classLabels())
                {
                    auto t = clap::embedText ("the sound of a " + l, err);

                    if (t.empty())
                        return out;

                    vecs.push_back (t);
                }

                textVecs = std::move (vecs);
            }

            // one encoder for all calls: each new one opens its own
            // ONNX session (~2 s) — the timeline calls per bar. Deliberately
            // never freed: the ONNX environment is static itself, the
            // order at shutdown would otherwise be random
            static auto& enc = *new clap::AudioEncoder();
            auto a = enc.embed (m48.data(), m48.size(), err);

            if (a.size() < (size_t) clap::dim)
                return out;

            a.resize ((size_t) clap::dim);

            if (embedding != nullptr)
                *embedding = a;

            std::vector<std::pair<float, int>> sims;

            for (int i = 0; i < classLabels().size(); ++i)
            {
                sims.push_back ({ clap::similarity (a, textVecs[(size_t) i]), i });
                scores.push_back (sims.back().first);
            }

            std::sort (sims.begin(), sims.end(), [] (auto& x, auto& y) { return x.first > y.first; });

            for (size_t i = 0; i < 3; ++i)
                out.add (classLabels()[sims[i].second] + " " + juce::String (sims[i].first, 2));

            return out;
        }

        // Change: boundary between two windows where the mean of the
        // (up to) two windows after it clearly differs from the mean of the two before
        // — clearly means: at least 1.8 times the typical
        // fluctuation of the stem from bar to bar (median of neighbouring
        // distances; a bass stem fluctuates more in CLAP than a pad)
        // and at least 0.15; only the local maximum is reported. What
        // sounds more and what less is named by the classes with the largest
        // difference.
        constexpr double changeFactor = 1.8, changeMin = 0.15, labelStep = 0.03;

        void buildTimeline (VoiceData& d)
        {
            const double rate = AnalysisSource::stereoRate;
            const auto& st = d.src.stereo;

            if (st.empty() || st[0].empty())
                return;

            const double length = (double) st[0].size() / rate;
            std::vector<VoiceData::Window> ws;

            if (d.v.hasGrid && ! d.v.bars.empty())
            {
                VoiceData::Window cur;
                bool open = false;

                for (auto& b : d.v.bars)
                {
                    if (b.end <= 0.0 || b.start >= length)
                        continue;

                    if (! open)
                        cur = {}, cur.firstBar = b.bar, cur.start = juce::jmax (0.0, b.start), open = true;

                    cur.lastBar = b.bar;
                    cur.end = juce::jmin (length, b.end);

                    if (cur.end - cur.start >= 1.5)
                        ws.push_back (cur), open = false;
                }

                if (open && cur.end - cur.start >= 1.0)
                    ws.push_back (cur);
            }
            else
                for (double t = 0.0; t + 1.5 <= length; t += 2.0)
                {
                    VoiceData::Window w;
                    w.start = t;
                    w.end = juce::jmin (length, t + 2.0);
                    ws.push_back (w);
                }

            // skip silent windows (40 dB below the loudest): CLAP
            // also assigns classes to silence, its edge would otherwise count as a
            // change (field test 1f)
            {
                std::vector<double> db;

                for (auto& w : ws)
                {
                    double sum = 0.0;
                    size_t n = 0;

                    for (auto& c : st)
                        for (auto i = (size_t) (w.start * rate); i < juce::jmin (c.size(), (size_t) (w.end * rate)); ++i)
                            sum += (double) c[i] * c[i], ++n;

                    db.push_back (10.0 * std::log10 (sum / (double) juce::jmax ((size_t) 1, n) + 1.0e-12));
                }

                const double loudest = db.empty() ? 0.0 : *std::max_element (db.begin(), db.end());
                std::vector<VoiceData::Window> sounding;

                for (size_t i = 0; i < ws.size(); ++i)
                    if (db[i] >= loudest - 40.0)
                        sounding.push_back (ws[i]);

                ws = sounding;
            }

            if (ws.size() < 3)
                return;

            for (auto& w : ws)
            {
                std::vector<std::vector<float>> part;

                for (auto& c : st)
                {
                    const auto a = (size_t) (w.start * rate), e = juce::jmin (c.size(), (size_t) (w.end * rate));
                    part.emplace_back (c.begin() + (long) a, c.begin() + (long) juce::jmax (a, e));
                }

                w.top = classify (part, rate, w.scores);

                if (w.scores.empty())
                    return;   // no CLAP: no timeline
            }

            d.timeline = ws;
            const auto& labels = classLabels();
            const size_t L = ws[0].scores.size(), n = ws.size();

            auto meanOf = [&] (size_t a, size_t b)   // Window [a, b)
            {
                std::vector<double> m (L, 0.0);

                for (size_t i = a; i < b; ++i)
                    for (size_t k = 0; k < L; ++k)
                        m[k] += ws[i].scores[k] / (double) (b - a);

                return m;
            };

            auto dist = [&] (const std::vector<double>& x, const std::vector<double>& y)
            {
                double q = 0.0;

                for (size_t k = 0; k < L; ++k)
                    q += (x[k] - y[k]) * (x[k] - y[k]);

                return std::sqrt (q);
            };

            std::vector<double> neighbour;

            for (size_t i = 1; i < n; ++i)
                neighbour.push_back (dist (meanOf (i - 1, i), meanOf (i, i + 1)));

            std::sort (neighbour.begin(), neighbour.end());
            const double noise = neighbour[neighbour.size() / 2];
            const double threshold = juce::jmax (changeMin, changeFactor * noise);
            std::vector<double> D (n, 0.0);

            for (size_t i = 1; i < n; ++i)
                D[i] = dist (meanOf (i >= 2 ? i - 2 : 0, i), meanOf (i, juce::jmin (n, i + 2)));

            for (size_t i = 1; i < n; ++i)
            {
                const bool peak = D[i] >= D[i - 1] && (i + 1 >= n || D[i] >= D[i + 1]);

                if (std::getenv ("UNIDAW_TIMELINE_DEBUG") != nullptr)
                    std::fprintf (stderr, "timeline boundary before window %zu (bars %d-%d) D %.3f noise %.3f threshold %.3f%s\n",
                                  i, ws[i].firstBar, ws[i].lastBar, D[i], noise, threshold, peak ? " peak" : "");

                if (! peak || D[i] < threshold)
                    continue;

                VoiceData::Change c;
                c.bar = ws[i].firstBar;
                c.time = ws[i].start;
                c.distance = D[i];
                const auto before = meanOf (i >= 2 ? i - 2 : 0, i), after = meanOf (i, juce::jmin (n, i + 2));
                std::vector<std::pair<double, int>> diff;
                double shift = 0.0;

                for (size_t k = 0; k < L; ++k)
                    shift += (after[k] - before[k]) / (double) L;

                // relative to the mean shift: when a lead comes in,
                // often all values drop, but the lead class less
                for (size_t k = 0; k < L; ++k)
                    diff.push_back ({ after[k] - before[k] - shift, (int) k });

                std::sort (diff.begin(), diff.end());

                for (auto it = diff.rbegin(); it != diff.rend() && c.more.size() < 3; ++it)
                    if (it->first >= labelStep)
                        c.more.add (labels[it->second]);

                for (auto it = diff.begin(); it != diff.end() && c.less.size() < 3; ++it)
                    if (it->first <= -labelStep)
                        c.less.add (labels[it->second]);

                d.changes.push_back (c);
            }
        }

        // What the analysis needs from the source. Error text or ""
        juce::String prepare (VoiceData& d)
        {
            d.src.want22k = d.src.wantMono = d.src.wantStereo = true;
            d.src.ml = true;   // basic-pitch/CLAP: group A of the licence block
            return transcription::available();
        }

        // The loaded source, on any thread.
        // timeline: CLAP per bar (describeTimbre); matchSound/tuneSound do not need it
        juce::String describe (const juce::var& spec, VoiceData& d, bool withTimbre, bool timeline = true,
                               std::vector<float>* embedding = nullptr)
        {
            transcription::Options o;
            o.minPitch = (int) spec.getProperty ("minPitch", 21);
            o.maxPitch = (int) spec.getProperty ("maxPitch", 108);

            if (o.minPitch < 0 || o.maxPitch > 127 || o.minPitch > o.maxPitch)
                return "need 0 <= minPitch <= maxPitch <= 127";

            juce::String err;
            auto& contour = d.contour;
            auto notes = progress::part (0.0, 0.8, [&] { return transcription::transcribe (d.src.audio22k, o, err, &contour); });

            if (err.isNotEmpty())
                return err;

            auto features = progress::part (0.8, 0.9, [&] { return analysis::computeFeatures (d.src.audio); });
            analysis::TempoResult t;

            if (auto e = analysisGrid (spec, d.src, features, t, d.gridFrom); e.isNotEmpty())
                return e;

            voice::Grid g;
            g.beats = t.beats;
            g.downbeats = t.downbeats;
            g.beatsPerBar = t.beatsPerBar;
            g.valid = t.valid;
            d.bpm = t.bpm;
            d.minPitch = o.minPitch;
            d.maxPitch = o.maxPitch;
            d.v = voice::describeVoice (notes, contour, d.src.stereo, AnalysisSource::stereoRate, g);

            if (withTimbre)
            {
                // With minPitch the sound is measured without what sounds below it
                // (field test 1h: only the spectrum of the notes was filtered,
                // envelope and timeline also heard bass and pad): high-pass
                // two semitones below minPitch, 4th order. Above maxPitch this does
                // not work — a low-pass would take the overtones with it.
                std::vector<std::vector<float>> full;

                if (o.minPitch > 21)
                {
                    full = d.src.stereo;
                    d.highPassHz = 440.0 * std::pow (2.0, (o.minPitch - 2 - 69) / 12.0);

                    for (auto& ch : d.src.stereo)
                        for (int pass = 0; pass < 2; ++pass)
                        {
                            juce::IIRFilter hp;
                            hp.setCoefficients (juce::IIRCoefficients::makeHighPass (AnalysisSource::stereoRate, d.highPassHz));
                            hp.processSamples (ch.data(), (int) ch.size());
                        }
                }

                d.tb = voice::describeTimbre (d.v, d.src.stereo, AnalysisSource::stereoRate);
                d.timbre = true;
                d.classes = classify (d.src.stereo, AnalysisSource::stereoRate, d.classScores, embedding);

                if (timeline)
                    buildTimeline (d);

                if (! full.empty())
                    d.src.stereo = std::move (full);
            }

            return {};
        }

        juce::String analyse (DawdContext& ctx, const juce::var& spec, VoiceData& d, bool withTimbre, bool timeline = true,
                              std::vector<float>* embedding = nullptr)
        {
            if (auto e = prepare (d); e.isNotEmpty())
                return e;

            if (auto e = loadAnalysisSource (ctx, spec, d.src); e.isNotEmpty())
                return e;

            if (auto e = describe (spec, d, withTimbre, timeline, embedding); e.isNotEmpty())
                return e;

            // Instrument of your own track (for parameter suggestions)
            if (d.src.file.isEmpty() && d.src.track >= 0 && ctx.edit != nullptr)
            {
                auto tracks = userTracks (*ctx.edit);
                juce::String inst;

                if (d.src.track < tracks.size())
                    if (auto* group = laneGroupOf (*tracks[d.src.track]) != nullptr ? laneGroupOf (*tracks[d.src.track]) : tracks[d.src.track])
                        if (faderTrackOf (*ctx.edit, *group, nullptr, &inst) != nullptr)
                            d.plugin = inst;
            }

            return {};
        }

        juce::String role (const voice::Voice& v)
        {
            if (v.notes.empty())
                return "silent";

            const bool line = v.voices < 1.3;

            if (line && v.medianPitch < 48)
                return "bass line";

            if (line)
                return "single line (lead/melody)";

            if (known (v.legato) && v.legato >= 0.8)
                return v.voices < 2.4 ? "held dyads (pad-like)" : "held chords (pad)";

            if (known (v.legato) && v.legato < 0.6)
                return "short chord hits (comping/stabs)";

            return v.voices < 2.4 ? "two voices" : "chords";
        }

        juce::String voicesText (double voices)
        {
            return voices < 1.3 ? juce::String ("single line") : voices < 2.4 ? juce::String ("mostly two voices (dyads)")
                                                                               : "chords (~" + juce::String (voices, 1) + " voices)";
        }

        juce::StringArray voiceHints (const VoiceData& d)
        {
            const auto& v = d.v;
            juce::StringArray h;

            if (v.notes.empty())
                return { juce::String::fromUTF8 ("no notes found — is the source silent or unpitched (drums)?") };

            // steady measures (held level, re-attacks) — counted
            // gaps flip between two renders
            const double held = known (v.sustainShare) ? v.sustainShare : 1.0, re = known (v.attackDbPerBeat) ? v.attackDbPerBeat : 0.0;

            if (v.chordHits.layer)
                h.add (juce::String::fromUTF8 ("chords are re-struck over held notes: ") + juce::String (v.chordHits.perBar, 1)
                       + " chord hits per bar, " + juce::String (v.chordHits.hiddenPerBar, 1)
                       + juce::String::fromUTF8 (" of them hidden in the notes above (the same tones keep sounding, so they merge into held notes). Often a second instrument plays chords with pauses over a pad (two instrument classes per bar in describeTimbre's timeline point that way) — then build it as its own track: short chords where bars[].hits shows X (register and voicing in hitNotes")
                       + (v.chordHits.highest > 0 ? ", " + voice::noteName (v.chordHits.lowest) + juce::String::fromUTF8 ("–") + voice::noteName (v.chordHits.highest) : juce::String())
                       + juce::String::fromUTF8 ("), the held notes are the pad; otherwise re-strike those chords in the same track. describeLayers {file, start, end} on the reference splits such a stem into its instruments and tells their balance"));

            // Re-attacks in sounding notes: repeated notes split,
            // otherwise the verdict (field test 1h: tremolo or instrument?)
            if (const auto& ra = v.reattacks; ra.split > 0)
                h.add (juce::String (ra.split) + juce::String::fromUTF8 (" repeated notes that note detection ran together (re-struck on the 16th grid) — split into separate notes, the bars show each re-strike"));
            else if (ra.verdict == "played" && ! v.chordHits.layer && ! v.pulse.layer)
                h.add (juce::String::fromUTF8 ("re-attacks inside sounding notes follow the 16th grid (") + juce::String (ra.perBar, 1) + " per bar, "
                       + voice::noteName (ra.lowest) + juce::String::fromUTF8 ("–") + voice::noteName (ra.highest)
                       + juce::String::fromUTF8 (") — played, not a tremolo: an instrument re-strikes these tones (its own track, or re-strike the notes)"));
            else if (ra.verdict == "periodic" && known (ra.intervalMs))
                h.add (juce::String::fromUTF8 ("the level re-attacks evenly every ~") + juce::String (juce::roundToInt (ra.intervalMs)) + " ms (~"
                       + juce::String (1000.0 / ra.intervalMs, 1)
                       + (v.hasGrid && ra.gridStep ? juce::String::fromUTF8 (" Hz), about as often as a note value of the grid but beside it — a played part with late attacks or another downbeat (check bpm + firstDownbeat), or a tremolo/LFO")
                          : v.hasGrid ? juce::String::fromUTF8 (" Hz), off the 16th grid — tremolo/LFO or detune beating, not a played part")
                                    : juce::String::fromUTF8 (" Hz) — tremolo/LFO or a played pulse: without a bar grid it cannot tell (give bpm + firstDownbeat)")));

            if (v.pulse.layer)
                h.add (juce::String::fromUTF8 ("a rhythmic part plays under the notes: ") + juce::String (v.pulse.perBar, 1) + " onsets per bar on "
                       + v.pulse.grid + juce::String::fromUTF8 (" (note detection sees ") + juce::String (v.pulse.notesPerBar, 1) + " note starts per bar)"
                       + (v.pulse.heldShare < 0.5 && known (v.pulse.decayMs) ? ", short (the new sound decays in ~" + juce::String (juce::roundToInt (v.pulse.decayMs)) + " ms)" : juce::String())
                       + (v.pulse.chord.isNotEmpty() ? ", tones " + v.pulse.chord : juce::String())
                       + juce::String::fromUTF8 (" — it re-strikes tones that already sound, so it is missing from the notes. Build it as its own track: short notes on bars[].pulse"));
            else if (held >= 0.9 && re < 10.0)
                h.add (juce::String::fromUTF8 ("legato — the level is held through the bar with hardly any re-attacks; hold each note to the next one"));
            else if (held < 0.6 || re >= 15.0)
                h.add (juce::String::fromUTF8 ("detached/re-attacked — level held ") + juce::String (juce::roundToInt (held * 100)) + "% of the bar, re-attacks "
                       + juce::String (re, 1) + " dB per beat");

            if (v.layers.size() >= 2)
            {
                juce::StringArray ls;

                // the layer of hidden attacks has no register (only
                // pitch classes) — like in voice.layers without register
                for (auto& L : v.layers)
                    ls.add (L.role + (L.lowest > 0 ? " " + voice::noteName (L.lowest) + juce::String::fromUTF8 ("–") + voice::noteName (L.highest) : juce::String()));

                h.add (juce::String (v.layers.size()) + juce::String::fromUTF8 (" separate layers (likely different instruments): ") + ls.joinIntoString ("; ")
                       + juce::String::fromUTF8 (" — build one track per layer"));
            }

            if (v.lowNotesAdded > 0)
                h.add (juce::String (v.lowNotesAdded) + (v.lowNotesAdded == 1 ? " low note" : " low notes")
                       + juce::String::fromUTF8 (" that note detection missed — found from the level and the pitch of the signal, the bars show each"));

            if (v.fragmentsMerged > 0)
                h.add (juce::String (v.fragmentsMerged) + juce::String::fromUTF8 (" fragments of held notes merged (note detection splits long tones — audioToMidi shows them split)"));

            // Share of legato transitions (2026-10-27)
            if (v.glideShare >= 0.25)
                h.add ("slides in " + juce::String (juce::roundToInt (v.glideShare * v.legatoChanges)) + " of " + juce::String (v.legatoChanges)
                       + " legato note changes, ~" + juce::String (juce::roundToInt (v.glideMs))
                       + juce::String::fromUTF8 (" ms — portamento (mono/legato mode) or pitch bends"));

            if (v.vibratoShare >= 0.25)
                h.add ("vibrato on " + juce::String (juce::roundToInt (v.vibratoShare * 100)) + "% of notes, ~" + juce::String (juce::roundToInt (v.vibratoCents))
                       + " cents at " + juce::String (v.vibratoHz, 1) + " Hz");

            if (known (v.tuneCents) && std::abs (v.tuneCents) > 15.0)
                h.add ("tuned " + juce::String (juce::roundToInt (std::abs (v.tuneCents))) + " cents " + (v.tuneCents > 0 ? "sharp" : "flat"));

            h.add (voicesText (v.voices) + (v.maxVoices > 1 ? ", up to " + juce::String (v.maxVoices) : juce::String()));

            if (known (v.staggerMs) && v.staggerMs >= 40.0 && v.chordOnsets >= 2)
                h.add (juce::String::fromUTF8 ("voices enter staggered by ~") + juce::String (juce::roundToInt (v.staggerMs)) + juce::String::fromUTF8 (" ms (strummed/arpeggiated), not as a block"));

            if (known (v.swellDb) && v.swellDb >= 2.0)
                h.add (juce::String::fromUTF8 ("notes swell after the attack (+") + juce::String (v.swellDb, 1) + juce::String::fromUTF8 (" dB) — slow amp/filter envelope or volume swells"));

            if (known (v.andShare) && known (v.onBeatShare) && v.andShare > v.onBeatShare && v.andShare >= 0.3)
                h.add ("onsets mostly on the 'and' (offbeat eighths)");

            if (d.gridFrom == "detected")
                h.add (juce::String::fromUTF8 ("bar grid detected on this source — pass bpm + firstDownbeat from detectTempo of the full mix for exact bars"));

            return h;
        }

        juce::var voiceSummary (const VoiceData& d)
        {
            const auto& v = d.v;
            auto o = new juce::DynamicObject();
            o->setProperty ("role", role (v));
            o->setProperty ("notes", (int) v.notes.size());

            if (! v.notes.empty())
                o->setProperty ("register", voice::noteName (v.lowest) + juce::String::fromUTF8 ("–") + voice::noteName (v.highest)
                                                + " (median " + voice::noteName (v.medianPitch) + ")");

            o->setProperty ("voices", num (v.voices, 0.1));
            o->setProperty ("maxVoices", v.maxVoices);
            o->setProperty ("legato", num (v.legato));
            o->setProperty ("gapsPerBar", num (v.gapsPerBar, 0.1));
            o->setProperty ("levelHeld", num (v.sustainShare));
            o->setProperty ("dipDb", num (v.dipDb, 0.1));
            o->setProperty ("reattackDbPerBeat", num (v.attackDbPerBeat, 0.1));
            o->setProperty ("staggerMs", num (v.staggerMs, 1.0));
            o->setProperty ("legatoChanges", v.legatoChanges);
            o->setProperty ("glideShare", num (v.glideShare));
            o->setProperty ("glideMs", num (v.glideMs, 1.0));
            o->setProperty ("vibratoShare", num (v.vibratoShare));
            o->setProperty ("tuneCents", num (v.tuneCents, 1.0));
            o->setProperty ("swellDb", num (v.swellDb, 0.1));
            o->setProperty ("medianNoteBeats", num (v.medianNoteBeats));

            // Layers (several instruments in the stem), only if clearly separated
            if (v.layers.size() >= 2)
            {
                juce::Array<juce::var> ls;

                for (auto& L : v.layers)
                    ls.add (juce::var (new juce::DynamicObject()));

                for (int i = 0; i < ls.size(); ++i)
                {
                    auto& L = v.layers[(size_t) i];
                    auto* lo = ls.getReference (i).getDynamicObject();
                    lo->setProperty ("role", L.role);
                    lo->setProperty ("notes", L.notes);
                    if (L.lowest > 0)
                        lo->setProperty ("register", voice::noteName (L.lowest) + juce::String::fromUTF8 ("–") + voice::noteName (L.highest));

                    lo->setProperty ("medianNoteBeats", num (L.medianBeats));

                    // Notes of the layer per bar (+ simultaneous, ~ >= 1 beat) —
                    // for copying into a track of your own
                    juce::Array<juce::var> lb;

                    for (auto& b : d.v.bars)
                    {
                        juce::String txt;
                        double last = -1.0;

                        for (auto m : L.members)
                        {
                            if (m >= d.v.notes.size())
                                continue;

                            const auto& n = d.v.notes[m];

                            if (n.start < b.start - 0.03 || n.start >= b.end - 0.03)
                                continue;

                            if (txt.isNotEmpty())
                                txt << (n.start - last < 0.05 ? "+" : " ");

                            txt << voice::noteName (n.pitch) << (n.end - n.start >= 0.9 * (b.end - b.start) / 4.0 ? "~" : "");
                            last = n.start;
                        }

                        if (txt.isNotEmpty() && lb.size() < 16)
                        {
                            auto bo = new juce::DynamicObject();
                            bo->setProperty ("bar", b.bar);
                            bo->setProperty ("notes", txt);
                            lb.add (juce::var (bo));
                        }
                    }

                    if (! lb.isEmpty())
                        lo->setProperty ("bars", lb);
                }

                o->setProperty ("layers", ls);
            }

            // Chord attacks over held notes (second instrument)
            if (const auto& ch = d.v.chordHits; ch.layer)
            {
                auto co = new juce::DynamicObject();
                co->setProperty ("perBar", num (ch.perBar, 0.1));
                co->setProperty ("hiddenPerBar", num (ch.hiddenPerBar, 0.1));

                if (ch.highest > 0)
                    co->setProperty ("register", voice::noteName (ch.lowest) + juce::String::fromUTF8 ("–") + voice::noteName (ch.highest));
                co->setProperty ("rhythmicLayer", true);
                o->setProperty ("chordHits", juce::var (co));
            }

            // Hidden re-attacks in sounding notes: played on the grid,
            // even (tremolo) or irregular
            if (const auto& ra = d.v.reattacks; ra.verdict.isNotEmpty())
            {
                auto ro = new juce::DynamicObject();
                ro->setProperty ("count", ra.count);
                ro->setProperty ("split", ra.split);
                ro->setProperty ("perBar", num (ra.perBar, 0.1));
                ro->setProperty ("intervalMs", num (ra.intervalMs, 1.0));
                ro->setProperty ("regularity", num (ra.regularity));
                ro->setProperty ("onGrid", num (ra.onGrid));
                ro->setProperty ("register", voice::noteName (ra.lowest) + juce::String::fromUTF8 ("–") + voice::noteName (ra.highest));
                ro->setProperty ("verdict", ra.verdict);
                o->setProperty ("reattacks", juce::var (ro));
            }

            // Onsets in the stem against note onsets (pulses under held notes)
            if (const auto& p = d.v.pulse; p.layer)
            {
                auto po = new juce::DynamicObject();
                po->setProperty ("onsetsPerBar", num (p.perBar, 0.5));
                po->setProperty ("noteStartsPerBar", num (p.notesPerBar, 0.5));
                po->setProperty ("grid", p.grid);
                po->setProperty ("decayMs", num (p.decayMs, 1.0));
                po->setProperty ("heldShare", num (p.heldShare));
                po->setProperty ("onGrid", num (p.lockedShare));
                po->setProperty ("chord", p.chord);
                po->setProperty ("rhythmicLayer", p.layer);
                o->setProperty ("pulse", juce::var (po));
            }

            return juce::var (o);
        }

        juce::var timbreVar (const VoiceData& d, bool detail)
        {
            const auto& t = d.tb;
            auto env = new juce::DynamicObject();
            env->setProperty ("attackMs", num (t.attackMs, 1.0));
            env->setProperty ("decayMs", num (t.decayMs, 1.0));
            env->setProperty ("sustainDb", num (t.sustainDb, 0.1));
            env->setProperty ("releaseMs", num (t.releaseMs, 1.0));
            env->setProperty ("fromNotes", t.envelopeNotes);
            env->setProperty ("transientDb", num (t.transientDb, 0.1));

            auto sp = new juce::DynamicObject();
            sp->setProperty ("wave", t.wave);
            sp->setProperty ("slopeDbOct", num (t.slopeDbOct, 0.1));
            sp->setProperty ("oddEvenDb", num (t.oddEvenDb, 0.1));
            sp->setProperty ("brightness", num (t.centroidHarmonic, 0.1));
            sp->setProperty ("centroidHz", num (t.centroidHz, 1.0));
            sp->setProperty ("longTermCentroidHz", num (t.longTermCentroidHz, 1.0));
            sp->setProperty ("noise", num (t.noiseShare));
            sp->setProperty ("presenceDb", num (t.presenceDb, 0.1));
            sp->setProperty ("roughness", num (t.roughness));
            sp->setProperty ("fromNotes", t.harmonicNotes);

            if (t.harmonicsFromChords)
                sp->setProperty ("note", juce::String::fromUTF8 ("no solo notes — measured inside chords, overtones mixed"));

            auto fl = new juce::DynamicObject();
            fl->setProperty ("noteSweepOct", num (t.noteSweepOct));
            fl->setProperty ("barSweepOct", num (t.barSweepOct));

            if (detail)
            {
                juce::Array<juce::var> bc;

                for (auto c : t.barCentroidHz)
                    bc.add (num (c, 1.0));

                fl->setProperty ("barCentroidHz", bc);
            }

            auto st = new juce::DynamicObject();
            st->setProperty ("correlation", num (t.correlation));
            st->setProperty ("sideMinusMidDb", num (t.sideMinusMidDb, 0.1));
            st->setProperty ("lowCorrelation", num (t.lowCorrelation));
            st->setProperty ("midCorrelation", num (t.midCorrelation));
            st->setProperty ("highCorrelation", num (t.highCorrelation));
            st->setProperty ("lrDelayMs", num (t.lrDelayMs, 0.1));
            st->setProperty ("widthWobbleDb", num (t.widthWobbleDb, 0.1));

            auto en = new juce::DynamicObject();
            en->setProperty ("beatingDb", num (t.beatingDb, 0.1));
            en->setProperty ("beatingHz", num (t.beatingHz, 0.1));
            en->setProperty ("detuneCents", num (t.detuneCents, 0.1));

            auto o = new juce::DynamicObject();
            o->setProperty ("envelope", juce::var (env));
            o->setProperty ("spectrum", juce::var (sp));
            o->setProperty ("filter", juce::var (fl));
            o->setProperty ("stereo", juce::var (st));
            o->setProperty ("ensemble", juce::var (en));
            o->setProperty ("tailSec", num (t.tailSec));

            // Pitch range: what is filtered and what is not
            if (d.minPitch > 21 || d.maxPitch < 108)
            {
                auto rg = new juce::DynamicObject();
                rg->setProperty ("minPitch", d.minPitch);
                rg->setProperty ("maxPitch", d.maxPitch);

                if (d.highPassHz > 0.0)
                    rg->setProperty ("highPassHz", num (d.highPassHz, 1.0));

                rg->setProperty ("note", juce::String::fromUTF8 ("the notes (spectrum, envelope per note) are those in the range")
                                     + (d.highPassHz > 0.0 ? juce::String::fromUTF8 ("; everything below minPitch is filtered out of envelope, stereo, spectrum and timeline") : juce::String())
                                     + (d.maxPitch < 108 ? juce::String::fromUTF8 ("; what sounds above maxPitch stays in (a low-pass would cut the overtones too) — on a stem with a louder part above, the envelope, stereo and timeline still hear it") : juce::String()));
                o->setProperty ("range", juce::var (rg));
            }

            auto rv = new juce::DynamicObject();
            rv->setProperty ("rt60Sec", num (t.rt60Sec, 0.05));
            rv->setProperty ("tailDb", num (t.tailDb, 0.1));
            rv->setProperty ("tailCorrelation", num (t.tailCorrelation));
            rv->setProperty ("noteCorrelation", num (t.noteCorrelation));
            rv->setProperty ("notes", t.reverbNotes);
            o->setProperty ("reverb", juce::var (rv));

            if (known (t.echoMs))
            {
                auto ec = new juce::DynamicObject();
                ec->setProperty ("delayMs", t.echoMs);

                if (d.bpm > 0.0)
                    ec->setProperty ("beats", num (t.echoMs / 1000.0 * d.bpm / 60.0, 0.01));

                ec->setProperty ("feedbackDb", num (t.echoFeedbackDb, 0.1));
                ec->setProperty ("share", num (t.echoShare));
                ec->setProperty ("pairs", t.echoPairs);
                o->setProperty ("echo", juce::var (ec));
            }

            if (! d.classes.isEmpty())
                o->setProperty ("soundsLike", juce::var (d.classes));

            if (! d.timeline.empty())
            {
                juce::Array<juce::var> tl;

                for (auto& w : d.timeline)
                {
                    auto wo = new juce::DynamicObject();

                    if (d.v.hasGrid)
                        wo->setProperty ("bars", w.firstBar == w.lastBar ? juce::String (w.firstBar) : juce::String (w.firstBar) + "-" + juce::String (w.lastBar));

                    wo->setProperty ("start", num (w.start));
                    wo->setProperty ("end", num (w.end));
                    wo->setProperty ("soundsLike", juce::var (w.top));
                    tl.add (juce::var (wo));
                }

                o->setProperty ("timeline", tl);
                juce::Array<juce::var> ch;

                for (auto& c : d.changes)
                {
                    auto co = new juce::DynamicObject();

                    if (d.v.hasGrid)
                        co->setProperty ("bar", c.bar);

                    co->setProperty ("at", num (c.time));
                    co->setProperty ("more", juce::var (c.more));
                    co->setProperty ("less", juce::var (c.less));
                    ch.add (juce::var (co));
                }

                o->setProperty ("changes", ch);
            }

            return juce::var (o);
        }

        juce::StringArray timbreHints (const VoiceData& d)
        {
            const auto& t = d.tb;
            juce::StringArray h;

            if (known (t.attackMs))
                h.add (t.attackMs >= 40.0 ? "soft attack ~" + juce::String (juce::roundToInt (t.attackMs)) + " ms"
                                          : t.attackMs <= 10.0 ? juce::String ("hard attack (< 10 ms)") : "attack ~" + juce::String (juce::roundToInt (t.attackMs)) + " ms");

            if (known (t.sustainDb))
                h.add (t.sustainDb > -3.0 ? juce::String::fromUTF8 ("sustains at full level (pad/organ-like)")
                                          : t.sustainDb < -12.0 ? "decays " + juce::String (juce::roundToInt (-t.sustainDb)) + juce::String::fromUTF8 (" dB within the note (pluck/piano-like)")
                                                                : "sustain " + juce::String (t.sustainDb, 1) + " dB below the peak");

            if (t.wave.isNotEmpty())
                h.add ("overtones " + t.wave + " (slope " + juce::String (t.slopeDbOct, 1) + " dB/oct)");

            if (known (t.noteSweepOct) && t.noteSweepOct >= 0.4)
                h.add ("gets darker within each note by " + juce::String (t.noteSweepOct, 1) + juce::String::fromUTF8 (" oct — filter envelope closing"));
            else if (known (t.noteSweepOct) && t.noteSweepOct <= -0.4)
                h.add ("opens within each note by " + juce::String (-t.noteSweepOct, 1) + " oct");

            if (known (t.barSweepOct) && std::abs (t.barSweepOct) >= 0.3)
                h.add (juce::String (t.barSweepOct > 0 ? "opens" : "closes") + " over the part by " + juce::String (std::abs (t.barSweepOct), 1)
                       + juce::String::fromUTF8 (" oct — filter automation/sweep"));

            if (known (t.correlation) && t.correlation < 0.0)
                h.add (juce::String::fromUTF8 ("anti-phase wide (correlation ") + juce::String (t.correlation, 2) + juce::String::fromUTF8 (") — wide unison detune or stereo chorus"));
            else if (known (t.correlation) && t.correlation < 0.5)
                h.add ("wide (correlation " + juce::String (t.correlation, 2) + ")");
            else if (known (t.correlation) && t.correlation > 0.95)
                h.add ("near mono");

            if (known (t.widthWobbleDb) && t.widthWobbleDb >= 2.0)
                h.add (juce::String::fromUTF8 ("width moves (±") + juce::String (t.widthWobbleDb, 1) + juce::String::fromUTF8 (" dB) — chorus/ensemble"));

            // Detune from the width of the partials. The level fluctuation
            // (beatingDb) no longer gets a hint: it mainly measures the
            // decay at the note end (4OSC saw pure 5.8 dB "at 4 Hz") —
            // neither detune nor tremolo (2026-10-27)
            if (known (t.detuneCents) && t.detuneCents >= 8.0)
                h.add (juce::String::fromUTF8 ("partials spread ±") + juce::String (juce::roundToInt (t.detuneCents)) + juce::String::fromUTF8 (" cents in held notes — detuned oscillators/unison or chorus (vibrato also widens them)"));

            if (known (t.lrDelayMs) && std::abs (t.lrDelayMs) >= 0.3)
                h.add ("L/R offset " + juce::String (t.lrDelayMs, 1) + juce::String::fromUTF8 (" ms (Haas widening)"));

            if (known (t.tailSec) && t.tailSec >= 0.8)
                h.add ("tail ~" + juce::String (t.tailSec, 1) + juce::String::fromUTF8 (" s after notes end — reverb or long release"));

            if (known (t.tailCorrelation) && known (t.noteCorrelation) && t.noteCorrelation - t.tailCorrelation >= 0.3)
                h.add ("tail is wider than the notes (correlation " + juce::String (t.noteCorrelation, 2) + juce::String::fromUTF8 (" → ")
                       + juce::String (t.tailCorrelation, 2) + ")" + (known (t.rt60Sec) ? ", RT60 ~" + juce::String (t.rt60Sec, 1) + " s" : juce::String())
                       + juce::String::fromUTF8 (" — stereo reverb"));

            if (known (t.echoMs))
                h.add ("echo every " + juce::String ((int) t.echoMs) + " ms"
                       + (d.bpm > 0.0 ? " (" + juce::String (t.echoMs / 1000.0 * d.bpm / 60.0, 2) + " beats)" : juce::String())
                       + ", " + juce::String (t.echoFeedbackDb, 1) + juce::String::fromUTF8 (" dB per repeat — delay"));

            // Few notes: the measure is uncertain (field test 1h: spectrum from 1-5 notes)
            if (t.harmonicNotes > 0 && t.harmonicNotes < 3)
                h.add (juce::String::fromUTF8 ("spectrum from only ") + juce::String (t.harmonicNotes) + juce::String::fromUTF8 (" note(s) — uncertain; widen the range (start/end) or the pitch range"));

            if (t.envelopeNotes < 3)
                h.add (juce::String::fromUTF8 ("envelope from only ") + juce::String (t.envelopeNotes) + juce::String::fromUTF8 (" note(s) with a clear onset — uncertain (held or overlapping notes hide the attack)"));

            if (! d.classes.isEmpty())
                h.add ("sounds like (CLAP): " + d.classes.joinIntoString (", "));

            for (auto& c : d.changes)
                h.add ("the sound changes " + (d.v.hasGrid ? "at bar " + juce::String (c.bar) + " (" + juce::String (c.time, 1) + " s)" : "at " + juce::String (c.time, 1) + " s")
                       + (c.more.isEmpty() ? juce::String() : ": more " + c.more.joinIntoString (", "))
                       + (c.less.isEmpty() ? juce::String() : (c.more.isEmpty() ? ": " : "; ") + juce::String ("less ") + c.less.joinIntoString (", "))
                       + juce::String::fromUTF8 (" — an instrument may enter or leave there: describe the bars before and after separately (start/end), notes of an entering part can hide in the held notes of the other"));

            return h;
        }

        juce::var hintVar (const juce::StringArray& h)
        {
            juce::Array<juce::var> a;

            for (auto& s : h)
                a.add (s);

            return a;
        }

        juce::var barsVar (const VoiceData& d, int limit)
        {
            juce::Array<juce::var> bars;

            for (auto& b : d.v.bars)
            {
                if (bars.size() >= limit)
                    break;

                auto o = new juce::DynamicObject();
                o->setProperty ("bar", b.bar);
                o->setProperty ("notes", b.notes);
                o->setProperty ("pattern", b.pattern);
                o->setProperty ("gaps", b.gaps);

                // Chord attacks per bar, if they form a part of their own
                if (d.v.chordHits.layer)
                    for (auto& hb : d.v.chordHits.bars)
                        if (hb.bar == b.bar)
                        {
                            o->setProperty ("hits", hb.pattern);
                            o->setProperty ("hitTones", hb.chord);

                            if (hb.notes.isNotEmpty())
                                o->setProperty ("hitNotes", hb.notes);
                        }

                // Onset pattern in the stem, if a rhythmic part lies underneath
                if (d.v.pulse.layer)
                    for (auto& pb : d.v.pulse.bars)
                        if (pb.bar == b.bar)
                        {
                            o->setProperty ("pulse", pb.pattern);
                            o->setProperty ("pulseTones", pb.chord);
                        }

                bars.add (juce::var (o));
            }

            return bars;
        }

        void describeHead (juce::DynamicObject& o, const VoiceData& d)
        {
            describeAnalysisSource (o, d.src);

            if (d.v.hasGrid)
            {
                o.setProperty ("bpm", num (d.bpm, 0.1));
                o.setProperty ("gridFrom", d.gridFrom);
            }
        }
    }

    juce::var opDescribeVoice (DawdContext& ctx, const juce::var& cmd)
    {
        VoiceData d;

        if (auto e = analyse (ctx, cmd, d, false); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        const bool detail = (bool) cmd.getProperty ("detail", false);
        auto res = resultObj (true);
        auto* o = res.getDynamicObject();
        describeHead (*o, d);
        o->setProperty ("voice", voiceSummary (d));
        o->setProperty ("bars", barsVar (d, detail ? 64 : 16));

        if (detail)
        {
            juce::Array<juce::var> list;

            for (auto& n : d.v.notes)
            {
                auto no = new juce::DynamicObject();
                no->setProperty ("note", voice::noteName (n.pitch));
                no->setProperty ("pitch", n.pitch);
                no->setProperty ("start", num (n.start + d.src.start, 0.001));
                no->setProperty ("length", num (n.end - n.start, 0.001));
                no->setProperty ("velDb", num (n.velDb, 0.1));
                no->setProperty ("activation", num (n.amplitude));

                if (known (n.tuneCents))
                    no->setProperty ("tuneCents", num (n.tuneCents, 1.0));

                if (n.glideMs > 0.0)
                    no->setProperty ("glide", juce::String (juce::roundToInt (n.glideCents)) + " c / " + juce::String (juce::roundToInt (n.glideMs)) + " ms");

                if (n.vibratoHz > 0.0)
                    no->setProperty ("vibrato", juce::String (juce::roundToInt (n.vibratoCents)) + " c @ " + juce::String (n.vibratoHz, 1) + " Hz");

                if (n.fragments > 1)
                    no->setProperty ("fragments", n.fragments);

                list.add (juce::var (no));

                if (list.size() >= 400)
                    break;
            }

            o->setProperty ("notes", list);
        }

        o->setProperty ("hints", hintVar (voiceHints (d)));
        return res;
    }

    namespace
    {
        // One layer besides drums, bass and vocals (stem other, guitar or keys)
        struct Layer6
        {
            juce::String stem, role, file, bars, summary;
            bool held = false;           // held notes (pad), no re-attacks
            int lowest = 0, highest = 0;
            double levelDb = 0.0;
            juce::var info;
        };

        struct Layers6
        {
            juce::File dir;
            bool cached = false;
            std::vector<Layer6> layers;
            juce::Array<juce::var> rest;   // drums/bass/vocals: level, plays
            juce::String quietRest;        // other sounds, but too quiet to count
            bool fullMix = false;          // drums, bass or vocals sound along
            juce::var spec;                // grid relative to the start of the range
        };

        // Core register: 10th-90th percentile of the notes by sounding duration x
        // level — min-max takes overtones and bleed along (field test
        // 1j: the pad was called "D2–C#7")
        std::pair<int, int> coreRange (const voice::Voice& v)
        {
            std::vector<std::pair<int, double>> w;
            double total = 0.0;

            for (auto& n : v.notes)
            {
                const double g = (n.end - n.start) * std::pow (10.0, (known (n.velDb) ? n.velDb : 0.0) / 20.0);
                w.push_back ({ n.pitch, g });
                total += g;
            }

            if (w.empty() || total <= 0.0)
                return { v.lowest, v.highest };

            std::sort (w.begin(), w.end());
            int lo = w.front().first, hi = w.back().first;
            double acc = 0.0;
            bool loSet = false;

            for (auto& [p, g] : w)
            {
                acc += g;

                if (! loSet && acc >= 0.1 * total)
                    lo = p, loSet = true;

                if (acc >= 0.9 * total)
                {
                    hi = p;
                    break;
                }
            }

            return { lo, hi };
        }

        // Level per bar (dBFS) from the stereo audio of the analysis
        std::vector<double> barLevels (const VoiceData& d)
        {
            std::vector<double> out;
            const auto& st = d.src.stereo;

            if (st.empty())
                return out;

            for (auto& b : d.v.bars)
            {
                if (b.bar < 1)
                    continue;

                // Bar times count like the notes from the start of the source
                const auto i0 = (size_t) juce::jmax (0.0, b.start * AnalysisSource::stereoRate);
                const auto i1 = juce::jmin (st[0].size(), (size_t) juce::jmax (0.0, b.end * AnalysisSource::stereoRate));
                double sq = 0.0;
                size_t n = 0;

                for (auto& ch : st)
                    for (size_t i = i0; i < i1 && i < ch.size(); ++i, ++n)
                        sq += (double) ch[i] * ch[i];

                out.push_back (n > 0 ? 10.0 * std::log10 (sq / (double) n + 1.0e-12) : -120.0);
            }

            return out;
        }

        // Bars with notes as "1-3, 5-8"
        juce::String barRanges (const voice::Voice& v)
        {
            juce::Array<int> active;

            for (auto& b : v.bars)
                if (b.bar >= 1 && b.notes.isNotEmpty())
                    active.addIfNotAlreadyThere (b.bar);

            active.sort();
            juce::StringArray out;

            for (int i = 0; i < active.size();)
            {
                int j = i;

                while (j + 1 < active.size() && active[j + 1] == active[j] + 1)
                    ++j;

                out.add (i == j ? juce::String (active[i]) : juce::String (active[i]) + "-" + juce::String (active[j]));
                i = j + 1;
            }

            return out.joinIntoString (", ");
        }

        bool loadStereo (DawdContext& ctx, const juce::File& f, guided::Stereo& out)
        {
            std::unique_ptr<juce::AudioFormatReader> r (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (f));

            if (r == nullptr || r->lengthInSamples <= 0)
                return false;

            juce::AudioBuffer<float> b (2, (int) r->lengthInSamples);
            r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);

            for (int c = 0; c < 2; ++c)
                out[(size_t) c].assign (b.getReadPointer (juce::jmin (c, b.getNumChannels() - 1)),
                                        b.getReadPointer (juce::jmin (c, b.getNumChannels() - 1)) + b.getNumSamples());

            return true;
        }

        bool saveStereo (const juce::File& f, const guided::Stereo& x, double rate)
        {
            f.deleteFile();
            std::unique_ptr<juce::AudioFormatWriter> w (juce::WavAudioFormat().createWriterFor (new juce::FileOutputStream (f), rate, 2, 24, {}, 0));

            if (w == nullptr)
                return false;

            const float* ptrs[] = { x[0].data(), x[1].data() };
            return w->writeFromFloatArrays (ptrs, 2, (int) x[0].size());
        }

        double rmsDb (const guided::Stereo& x)
        {
            double sq = 0.0;

            for (auto& ch : x)
                for (auto v : ch)
                    sq += (double) v * v;

            return 10.0 * std::log10 (sq / juce::jmax ((size_t) 1, x[0].size() + x[1].size()) + 1.0e-12);
        }

        // How much quieter the named parts of a split are together than the
        // whole (dB, <= 0 as a rule): the parts add up to the target only with
        // the rest, the last one. Field test 1k: chords and pad mixed at their
        // levels were 1.6 LU below the stem, because the rest was left out.
        double withoutRestDb (const std::vector<guided::Stereo>& parts)
        {
            guided::Stereo named, all;

            for (size_t p = 0; p < parts.size(); ++p)
                for (size_t c = 0; c < 2; ++c)
                {
                    auto& x = parts[p][c];
                    named[c].resize (juce::jmax (named[c].size(), x.size()));
                    all[c].resize (named[c].size());

                    for (size_t i = 0; i < x.size(); ++i)
                    {
                        all[c][i] += x[i];

                        if (p + 1 < parts.size())
                            named[c][i] += x[i];
                    }
                }

            return rmsDb (named) - rmsDb (all);
        }

        juce::String restHint (double db)
        {
            return db > -0.5 ? juce::String()
                             : "without split-rest the parts are together " + juce::String (-db, 1)
                               + juce::String::fromUTF8 (" dB quieter than the source — give split-rest a track too, or raise the parts by that much");
        }

        // Describe one layer file: role, core register, bars, level (also
        // per bar) relative to the loudest layer (loudestDb, dBFS), sound.
        // spec: grid (bpm, firstDownbeat relative to the file, beatsPerBar)
        juce::String describeLayerFile (DawdContext& ctx, const juce::var& spec, const juce::String& name, const juce::File& file,
                                        double dbFs, double loudestDb, Layer6& L)
        {
            auto sp = spec.clone();
            sp.getDynamicObject()->setProperty ("file", file.getFullPathName());
            VoiceData d;

            if (auto e = analyse (ctx, sp, d, true); e.isNotEmpty())
                return e;

            const auto& v = d.v;
            L.stem = name;
            L.file = file.getFullPathName();
            L.levelDb = dbFs - loudestDb;
            const auto core = coreRange (v);
            L.lowest = core.first;
            L.highest = core.second;
            L.bars = barRanges (v);
            // Newly struck chords are called that here, even if the
            // level stays constant (legato): they are the part over the pad
            // — but not a separated pad whose level wobbles: the hits heard in it
            // have no edge (no attack found = none). Measured on 26 mixes: pads alone mostly up to 4 dB
            // per beat and from 45 ms, struck chords from 10 dB per beat or up
            // to 30 ms; pad and struck chords in one stem 7 dB
            const bool wobble = known (v.legato) && v.legato >= 0.8 && known (v.attackDbPerBeat) && v.attackDbPerBeat < 6.0
                                && ! (known (d.tb.attackMs) && d.tb.attackMs < 40.0);
            const bool restruck = v.chordHits.analysed && known (v.chordHits.perBar) && v.chordHits.perBar >= 3.0 && ! wobble;
            L.role = restruck ? juce::String ("re-struck chords (") + juce::String (v.chordHits.perBar, 1) + " hits per bar)" : role (v);
            L.held = ! restruck && L.role.startsWith ("held");

            auto o = new juce::DynamicObject();
            o->setProperty ("stem", name);
            o->setProperty ("file", L.file);
            o->setProperty ("levelDb", num (L.levelDb, 0.1));
            o->setProperty ("dbFs", num (dbFs, 0.1));
            o->setProperty ("role", L.role);

            if (! v.notes.empty())
                o->setProperty ("register", voice::noteName (core.first) + juce::String::fromUTF8 ("–") + voice::noteName (core.second)
                                                + " (median " + voice::noteName (v.medianPitch) + ")");

            o->setProperty ("bars", L.bars);
            juce::Array<juce::var> perBar;

            for (auto db : barLevels (d))
                perBar.add (num (db - loudestDb, 0.1));

            o->setProperty ("barLevelsDb", perBar);
            o->setProperty ("voices", num (v.voices, 0.1));
            o->setProperty ("legato", num (v.legato));
            o->setProperty ("medianNoteBeats", num (v.medianNoteBeats));
            o->setProperty ("reattackDbPerBeat", num (v.attackDbPerBeat, 0.1));

            if (v.chordHits.analysed)
                o->setProperty ("chordHitsPerBar", num (v.chordHits.perBar, 0.1));

            o->setProperty ("attackMs", num (d.tb.attackMs, 1.0));
            o->setProperty ("centroidHz", num (d.tb.centroidHz, 1.0));
            o->setProperty ("correlation", num (d.tb.correlation));
            o->setProperty ("soundsLike", d.classes);
            L.info = juce::var (o);
            L.summary = name + " " + L.role + (v.notes.empty() ? juce::String()
                                                               : " " + voice::noteName (core.first) + juce::String::fromUTF8 ("–") + voice::noteName (core.second))
                        + (L.bars.isNotEmpty() ? ", bars " + L.bars : juce::String())
                        + " (" + (L.levelDb >= -0.05 ? juce::String ("loudest") : juce::String (L.levelDb, 1) + " dB") + ")";
            return {};
        }

        // Progress of a job (0..1); returns false when the job is cancelled
        using Progress = std::function<bool (double)>;

        // A part of a longer way: 0..1 becomes from..to
        Progress part (const Progress& whole, double from, double to)
        {
            return [whole, from, to] (double p) { return whole (from + (to - from) * p); };
        }

        // Minutes of separation: work runs on the job thread and returns the
        // reply ({ok, …} or {ok: false, error})
        juce::var startLayerJob (DawdContext& ctx, const juce::String& kind, std::function<juce::var (const Progress&)> work)
        {
            auto job = ctx.jobs->create (kind);

            ctx.jobs->pool.addJob (std::function<juce::ThreadPoolJob::JobStatus()> ([job, work = std::move (work)]
            {
                const auto res = work ([job] (double p) { job->progress = 0.99 * p; return ! job->cancel.load(); });

                {
                    const std::lock_guard<std::mutex> sl (job->lock);

                    if ((bool) res.getProperty ("ok", false))
                        job->result = res;
                    else
                        job->error = res.getProperty ("error", "failed").toString();
                }

                job->progress = 1.0;
                job->done = true;
                return juce::ThreadPoolJob::jobHasFinished;
            }));

            return jobVar (*job);
        }

        // other is the source minus the five instruments. Measured below the
        // loudest layer: bleed alone 9 to 18 dB, a real quiet pad 10 dB
        constexpr double quietRestDb = 14.0, doubtfulRestDb = 8.0;

        // Separate a range of a file into six stems (cache) and describe each
        // audible layer besides drums, bass and vocals. range: file,
        // start, end, bpm?, firstDownbeat? (source seconds), beatsPerBar?
        juce::String describeLayers6 (DawdContext& ctx, const juce::var& range, Layers6& out, const Progress& progress)
        {
            const double start = range.getProperty ("start", 0.0);

            if (auto e = fileStemsNow (ctx, range, out.dir, out.cached, part (progress, 0.0, 0.85)); e.isNotEmpty())
                return e;

            // Level of all six parts (RMS over the range, dBFS)
            auto levelOf = [&] (const juce::File& f)
            {
                std::unique_ptr<juce::AudioFormatReader> r (ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (f));

                if (r == nullptr || r->lengthInSamples <= 0)
                    return -120.0;

                juce::AudioBuffer<float> b ((int) r->numChannels, (int) r->lengthInSamples);
                r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
                double sq = 0.0;

                for (int c = 0; c < b.getNumChannels(); ++c)
                    for (int i = 0; i < b.getNumSamples(); ++i)
                        sq += (double) b.getSample (c, i) * b.getSample (c, i);

                return 10.0 * std::log10 (sq / juce::jmax (1.0, (double) b.getNumChannels() * b.getNumSamples()) + 1.0e-12);
            };

            std::map<juce::String, double> level;

            for (auto* n : separation::stemNamesSong)
                level[n] = levelOf (out.dir.getChildFile (juce::String (n) + ".wav"));

            // Audible: at most 20 dB below the loudest of the parts
            const juce::StringArray parts { "other", "guitar", "keys" };
            double loudest = -120.0;

            for (auto& p : parts)
                loudest = juce::jmax (loudest, level[p]);

            // Grid: bpm/firstDownbeat refer to the source file, the
            // parts start at start
            juce::var spec (new juce::DynamicObject());

            for (auto key : { "bpm", "beatsPerBar" })
                if (range.hasProperty (key))
                    spec.getDynamicObject()->setProperty (key, range.getProperty (key, {}));

            if (range.hasProperty ("firstDownbeat"))
                spec.getDynamicObject()->setProperty ("firstDownbeat", (double) range.getProperty ("firstDownbeat", 0.0) - start);

            out.spec = spec;

            for (int i = 0; i < parts.size(); ++i)
            {
                const auto& p = parts[i];

                if (level[p] < loudest - 20.0 || level[p] < -60.0)
                    continue;

                // That quiet it is what the instruments leave behind, not one more
                if (p == "other" && level[p] < loudest - quietRestDb)
                {
                    out.quietRest = juce::String (level[p] - loudest, 1);
                    continue;
                }

                if (! progress (0.85 + 0.15 * i / parts.size()))
                    return "cancelled";

                Layer6 L;

                if (auto e = describeLayerFile (ctx, spec, p, out.dir.getChildFile (p + ".wav"), level[p], loudest, L); e.isNotEmpty())
                    return e;

                out.layers.push_back (L);
            }

            for (auto n : { "drums", "bass", "vocals" })
            {
                const bool plays = level[n] >= loudest - 20.0 && level[n] >= -60.0;
                auto o = new juce::DynamicObject();
                o->setProperty ("stem", n);
                o->setProperty ("dbFs", num (level[n], 0.1));
                o->setProperty ("plays", plays);
                out.rest.add (juce::var (o));
                out.fullMix = out.fullMix || plays;
            }

            return {};
        }

        juce::StringArray summaries (const Layers6& r)
        {
            juce::StringArray s;

            for (auto& L : r.layers)
                s.add (L.summary);

            return s;
        }
    }

    static juce::String chordsOf (const juce::var& cmd, const VoiceData& d, std::vector<PlayedNote>& out, juce::var& info);

    juce::String playedChords (DawdContext& ctx, const juce::var& cmd, std::vector<PlayedNote>& out, juce::var& info)
    {
        VoiceData d;

        if (auto e = analyse (ctx, cmd, d, false); e.isNotEmpty())
            return e;

        return chordsOf (cmd, d, out, info);
    }

    juce::var analysePlayedChords (DawdContext& ctx, const juce::String& kind, const juce::var& cmd,
                                   std::function<juce::var (const std::vector<PlayedNote>&, const juce::var&)> reply)
    {
        auto d = std::make_shared<VoiceData>();
        auto err = prepare (*d);

        if (err.isEmpty())
            err = openAnalysisSource (ctx, cmd, d->src);

        if (err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return runAnalysis (ctx, kind, cmd, { d, &d->src }, [d, cmd = cmd.clone(), reply = std::move (reply)] (AnalysisSource&)
        {
            std::vector<PlayedNote> played;
            juce::var info;
            auto e = progress::part (0.0, 0.95, [&] { return describe (cmd, *d, false); });

            if (e.isEmpty())
                e = chordsOf (cmd, *d, played, info);

            return e.isEmpty() ? reply (played, info) : resultObj (false, { { "error", e } });
        });
    }

    static juce::String chordsOf (const juce::var& cmd, const VoiceData& d, std::vector<PlayedNote>& out, juce::var& info)
    {
        const auto& v = d.v;

        if (v.notes.empty())
            return "no notes found in the source";

        // Notes present, but no bar grid (short file without pulse; agent
        // voice-reste: "no notes found" at <= 4 s without bpm)
        if (v.bars.empty())
            return juce::String::fromUTF8 ("no bar grid on this source (too short or no steady pulse) — shape chords places hits on the bar grid: pass bpm + firstDownbeat");

        // 16th grid per bar; onset = a note starts (pattern x) or
        // hidden re-attack (chordHits X/x); rest = pattern '.'
        struct Slot { double time = 0.0; char note = '.', hit = '.'; };
        std::vector<Slot> slots;

        for (auto& b : v.bars)
        {
            const int n = juce::jmax (1, b.pattern.length());
            const juce::String* hits = nullptr;

            for (auto& hb : v.chordHits.bars)
                if (hb.bar == b.bar)
                    hits = &hb.pattern;

            for (int k = 0; k < n; ++k)
            {
                Slot sl;
                sl.time = b.start + (b.end - b.start) * k / (double) n;
                sl.note = (char) b.pattern[k];
                sl.hit = hits != nullptr && k < hits->length() ? (char) (*hits)[k] : '.';
                slots.push_back (sl);
            }
        }

        std::sort (slots.begin(), slots.end(), [] (const Slot& a, const Slot& b) { return a.time < b.time; });

        // Measured pushing/dragging: median of the note starts against
        // their grid position, at most 40 ms
        std::vector<double> offs;

        for (auto& n : v.notes)
        {
            double best = 1.0e9;

            for (auto& sl : slots)
                if (std::abs (n.start - sl.time) < std::abs (best))
                    best = n.start - sl.time;

            if (std::abs (best) < 0.06)
                offs.push_back (best);
        }

        std::sort (offs.begin(), offs.end());
        const double shift = offs.empty() ? 0.0 : juce::jlimit (-0.04, 0.04, offs[offs.size() / 2]);
        // chordHits knows all chord attacks (x visible, X hidden) —
        // re-onsets of fragmented notes then do not count; without
        // chordHits the note onsets. chordHits only sees onsets of
        // at least two pitch classes: a single note, an octave or an
        // arpeggio before the first chord attack (at the file start, after a
        // rest) was dropped completely (2026-10-27).
        // there the note onset counts instead (open: an attack sounds)
        const bool byHits = v.chordHits.analysed && ! v.chordHits.bars.empty();
        // Late-starting overtones of a sounding note (basic-pitch hears
        // in the decay the twelfth/double octave/third above as a note of its own,
        // agent voice-reste: a held note gave a second attack in the middle
        // of the sound): quieter than the fundamental that already sounds
        // Harmonics 3 to 16 above a note, in semitones (12 * log2 k, rounded)
        auto isHarmonicInterval = [] (int iv)
        {
            for (int h : { 19, 24, 28, 31, 34, 36, 38, 40, 42, 43, 44, 46, 47, 48 })
                if (iv == h)
                    return true;

            return false;
        };

        // Octave n over m (same onset): only the 2nd harmonic of m if the
        // audio at n is more than 1 dB below the audio at m. Goertzel with a
        // Hann window over the held part of both notes (at least 150 ms: the
        // zero of the window must lie near the semitone next to it)
        const auto& mono = d.src.audio22k;
        const double rate = 22050.0;

        auto levelAtHz = [&] (double hz, double a0, double a1)
        {
            const auto a = (juce::int64) juce::jmax (0.0, a0 * rate), b = juce::jmin ((juce::int64) mono.size(), (juce::int64) (a1 * rate));
            const double w = 2.0 * juce::MathConstants<double>::pi * hz / rate, c = 2.0 * std::cos (w);
            double s1 = 0.0, s2 = 0.0;

            for (auto i = a; i < b; ++i)
            {
                const double hann = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * (double) (i - a) / (double) (b - a - 1));
                const double s0 = mono[(size_t) i] * hann + c * s1 - s2;
                s2 = s1;
                s1 = s0;
            }

            return 10.0 * std::log10 (juce::jmax (1.0e-20, s1 * s1 + s2 * s2 - c * s1 * s2));
        };

        auto levelAt = [&] (int pitch, double a0, double a1) { return levelAtHz (440.0 * std::pow (2.0, (pitch - 69) / 12.0), a0, a1); };

        auto octaveIsHarmonic = [&] (const voice::Note& n, const voice::Note& m)
        {
            const double a0 = juce::jmax (n.start, m.start) + 0.03, a1 = juce::jmin (n.end, m.end, a0 + 0.4);

            if (a1 - a0 < 0.15)
                return false;

            return levelAt (n.pitch, a0, a1) < levelAt (m.pitch, a0, a1) - 1.0;
        };

        // Notes basic-pitch does not hear: a note played late on the 2nd
        // to 5th harmonic of a held note (C4 over a square C3, G4 over a
        // detuned C3) often comes without a note or only as a faint
        // overtone. The signal has an onset there and the pitch contour of
        // that step rises at once and stays up; over a held note alone it
        // stays flat (the held note's own harmonics do not jump)
        std::vector<voice::Note> notes = v.notes;
        {
            const auto& cf = d.contour;
            const int nb = transcription::Contour::bins, bps = transcription::Contour::binsPerSemitone;

            auto salience = [&] (int pitch, double a, double b)
            {
                const int bin = (pitch - transcription::Contour::lowestMidi) * bps;
                double sum = 0.0;
                int k = 0;

                if (bin < 0 || bin >= nb)
                    return 0.0;

                for (auto f = (size_t) (std::lower_bound (cf.times.begin(), cf.times.end(), a) - cf.times.begin());
                     f < cf.frames.size() && cf.times[f] <= b; ++f)
                    sum += cf.frames[f][(size_t) bin], ++k;

                return k > 0 ? sum / k : 0.0;
            };

            // Which step: a note on the h-th harmonic of the held note adds to
            // its partials k*h, not to the others. Rise of each partial
            // (Goertzel 270 ms before/after), mean over the multiples of h
            // against the mean over the rest — the contour also rises on
            // other steps (G4 over a bright C3 lifts E5 more). Partials that
            // sound neither before nor after (50 dB below the strongest; the
            // even ones of a square) only add noise and do not count
            auto stepScore = [&] (const voice::Note& m, int h, double t)
            {
                const double f0 = 440.0 * std::pow (2.0, (m.pitch - 69) / 12.0);
                std::vector<std::pair<double, double>> lv;   // before, after per partial k = index + 1
                double loudest = -400.0;

                for (int k = 1; k <= 24 && k * f0 < 0.45 * rate; ++k)
                {
                    lv.push_back ({ levelAtHz (k * f0, t - 0.3, t - 0.03), levelAtHz (k * f0, t + 0.04, t + 0.31) });
                    loudest = juce::jmax (loudest, lv.back().first, lv.back().second);
                }

                double on = 0.0, off = 0.0;
                int nOn = 0, nOff = 0;

                for (int k = 1; k <= (int) lv.size(); ++k)
                {
                    const auto [before, after] = lv[(size_t) k - 1];

                    if (juce::jmax (before, after) < loudest - 50.0)
                        continue;

                    const double r = juce::jlimit (-20.0, 30.0, after - before);

                    if (k % h == 0)
                        on += r, ++nOn;
                    else
                        off += r, ++nOff;
                }

                return nOn > 0 && nOff > 0 ? on / nOn - off / nOff : 0.0;
            };

            // Candidates: onset in a held note where the contour of a step
            // rises right after it and stays up (at least 1.4 x and +0.03 —
            // over a held note alone it moves less); the step by the
            // partials and the contour; of several onsets around one entry
            // the strongest onset (SuperFlux also fires on the wobble of a
            // held note, the entry itself is the clear peak)
            struct Cand { double t, strength; voice::Note note; };
            std::vector<Cand> cands;

            for (auto& o : drums::onsets (mono, rate))
            {
                const double t = o.time;
                bool heard = false;

                // basic-pitch heard an entry in the windows before or after
                // (its contour and partials rise there)
                for (auto& n : v.notes)
                    heard = heard || (n.start > t - 0.3 && n.start < t + 0.31 && n.amplitude >= 0.45);

                if (heard)
                    continue;

                for (auto& m : v.notes)
                {
                    if (! (m.start < t - 0.3 && m.end > t + 0.45) || m.amplitude < 0.45)
                        continue;

                    bool rises = false;
                    std::map<int, double> contourUp;   // per step: rise of the contour, dB

                    for (int iv : { 12, 19, 24, 28 })
                    {
                        const int p = m.pitch + iv;
                        const double before = juce::jmax (0.01, salience (p, t - 0.3, t - 0.03));
                        const double after = salience (p, t + 0.04, t + 0.2), stays = salience (p, t + 0.2, t + 0.45);

                        const double up = juce::jmin (after, stays);
                        rises = rises || (up >= 1.4 * before && up - before >= 0.03);
                        contourUp[iv] = 10.0 * std::log10 (juce::jmax (1.0, up / before));
                    }

                    if (! rises)
                        continue;

                    // partials at least 3 dB; among those the contour decides
                    // too (the 15th partial is shared by G4 and E5 over C3)
                    int best = 0;
                    double bestScore = 0.0;

                    for (auto [iv, harmonic] : { std::pair<int, int> { 12, 2 }, { 19, 3 }, { 24, 4 }, { 28, 5 } })
                    {
                        const double sc = stepScore (m, harmonic, t);

                        if (sc >= 3.0 && sc + contourUp[iv] > bestScore)
                            bestScore = sc + contourUp[iv], best = iv;
                    }

                    if (best > 0)
                    {
                        voice::Note h;
                        h.pitch = m.pitch + best;
                        h.start = t;
                        h.end = m.end;
                        h.velDb = (known (m.velDb) ? m.velDb : 0.0) - 6.0;
                        h.amplitude = 0.5;
                        cands.push_back ({ t, o.strength, h });
                    }
                }
            }

            std::stable_sort (cands.begin(), cands.end(), [] (const Cand& a, const Cand& b) { return a.strength > b.strength; });
            std::vector<voice::Note> found;

            for (auto& c : cands)
            {
                bool near = false;

                for (auto& n : found)
                    near = near || std::abs (n.start - c.t) < 0.3;

                if (! near)
                    found.push_back (c.note);
            }

            for (auto& h : found)
            {
                notes.push_back (h);
                Slot* near = nullptr;

                for (auto& sl : slots)
                    if (std::abs (sl.time - h.start) < 0.08 && (near == nullptr || std::abs (sl.time - h.start) < std::abs (near->time - h.start)))
                        near = &sl;

                if (near != nullptr && near->note != '.')
                    near->note = 'x';
            }
        }

        std::set<const voice::Note*> lateOvertones;

        for (auto& n : notes)
            for (auto& m : notes)
            {
                const int iv = n.pitch - m.pitch;
                const bool late = n.start > m.start + 0.05 && n.start < m.end - 0.05 && n.amplitude < m.amplitude;

                // 2nd to 4th harmonic quieter and with an activation below
                // 0.47 — a played note that starts late on these steps
                // (C4/G4/C5 over a held C3) has 0.48-0.78 and stays; the
                // higher harmonics only below 0.45 (see the overtones per
                // attack below) — also the 5th and 6th: in the decay they
                // come at 0.30-0.34, a played E5/G5 over C3 at 0.47-0.76
                const bool lowHarmonic = iv == 12 || iv == 19 || iv == 24;

                if (late && ((lowHarmonic && n.amplitude < 0.47) || (iv > 24 && isHarmonicInterval (iv) && n.amplitude < 0.45)))
                    lateOvertones.insert (&n);
            }

        auto startsAt = [&] (double t)
        {
            for (auto& n : notes)
                if (lateOvertones.count (&n) == 0 && std::abs (n.start - t) < 0.08)
                    return true;

            return false;
        };

        // A single note that starts on the 2nd to 6th harmonic of a held
        // note (C4, G4, C5, E5 or G5 played late over a held C3) is an attack,
        // even where chordHits sees none: it only counts onsets of two pitch
        // classes, and here the overtone filters had the last word. Not a
        // late overtone, not a re-onset of the same pitch (fragment), and at
        // least an eighth at 120 BPM after the held note's start (in a fast
        // strum basic-pitch hears the octave of a string 0.17 s late at
        // activation 0.55 — no attack). Other
        // steps stay with chordHits (an arpeggio C3 E3 G3 is one attack)
        auto lateEntry = [&] (double t)
        {
            for (auto& n : notes)
            {
                if (lateOvertones.count (&n) > 0 || std::abs (n.start - t) >= 0.08)
                    continue;

                bool held = false, fragment = false;

                // m held across n's start — or m starts anew with n and goes
                // on from a note of its pitch that sounded before
                // (basic-pitch breaks the held C3 where the C4 comes in)
                auto goesOn = [&] (const voice::Note& m)
                {
                    for (auto& k : notes)
                        if (&k != &m && k.pitch == m.pitch && k.start < m.start - 0.15 && k.end > m.start - 0.1)
                            return true;

                    return false;
                };

                for (auto& m : notes)
                {
                    if (&m == &n)
                        continue;

                    const int iv = n.pitch - m.pitch;

                    held = held || ((iv == 12 || iv == 19 || iv == 24 || iv == 28 || iv == 31) && m.end > n.start + 0.1
                                    && (m.start < n.start - 0.24 || (std::abs (m.start - n.start) < 0.08 && goesOn (m))));
                    fragment = fragment || (m.pitch == n.pitch && m.start < n.start && m.end > n.start - 0.15);
                }

                if (held && ! fragment)
                    return true;
            }

            return false;
        };

        auto isHitAt = [&] (const Slot& s, bool open)
        {
            return byHits ? (s.hit == 'X' || s.hit == 'x' || (s.note == 'x' && (! open || lateEntry (s.time)))) : s.note == 'x';
        };

        bool open = false;
        const auto core = coreRange (v);
        const bool strum = known (v.staggerMs) && v.staggerMs >= 30.0;
        const bool poly = ! known (v.voices) || v.voices >= 1.5;
        const bool keepOctaves = (bool) cmd.getProperty ("keepOctaves", false);
        std::vector<int> prev;
        std::vector<double> voicesPerHit;
        int hitCount = 0;

        for (size_t i = 0; i < slots.size(); ++i)
        {
            const auto& sl = slots[i];

            if (sl.note == '.')
                open = false;

            if (! isHitAt (sl, open))
                continue;

            // Without chordHits a note onset only counts if a note starts there
            // that is not a late overtone
            if (! byHits && ! startsAt (sl.time) && open)
                continue;

            open = true;

            // End: next attack or rest
            size_t j = i + 1;

            while (j < slots.size() && ! isHitAt (slots[j], true) && slots[j].note != '.')
                ++j;

            const double t0 = sl.time, t1 = j < slots.size() ? slots[j].time : slots.back().time + (slots.size() > 1 ? slots.back().time - slots[slots.size() - 2].time : 0.1);

            // Pitch classes sounding in the window (duration x level) — per pitch class
            // its strongest note: an overtone in the octave above would otherwise lift it
            // so that short chord notes fall below the threshold
            std::array<double, 12> pc {};
            std::map<int, double> tones;
            std::set<int> startsHere, heldOn;   // pitches that start at this attack / sound on from before
            double loudest = -120.0;

            for (auto& n : notes)
            {
                const double ov = juce::jmin (n.end, t1) - juce::jmax (n.start, t0);

                if (ov <= 0.0 || lateOvertones.count (&n) > 0)
                    continue;

                const double vel = known (n.velDb) ? n.velDb : 0.0;
                tones[n.pitch] += ov * std::pow (10.0, vel / 20.0);

                if (std::abs (n.start - t0) < 0.08)
                    loudest = juce::jmax (loudest, vel), startsHere.insert (n.pitch);
                else if (n.start < t0)
                    heldOn.insert (n.pitch);
            }

            // A note that starts at this attack over a held note of the same
            // pitch class (C4/C5 over a held C3) is the attack itself: the
            // held note weighs more in the window, but it is no overtone
            // (the late overtones are out already) and it stays with
            // keepOctaves. Held on: also when basic-pitch starts the held
            // note anew right here
            auto continues = [&] (int q)
            {
                if (heldOn.count (q) > 0)
                    return true;

                for (auto& k : notes)
                    if (k.pitch == q && k.start < t0 - 0.15 && k.end > t0 - 0.1)
                        return startsHere.count (q) > 0;

                return false;
            };

            auto lateOverSame = [&] (int p)
            {
                if (startsHere.count (p) == 0 || continues (p))
                    return false;

                for (auto& [q, wq] : tones)
                    if (q < p && (p - q) % 12 == 0 && continues (q))
                        return true;

                return false;
            };

            // Overtones do not count as a voice of their own: the octave clearly
            // quieter than its fundamental in the window; twelfth, two octaves and
            // two octaves + third that start with a lower note and
            // are detected more weakly (basic-pitch hears the overtone there).
            // weak means: activation below 0.45 — basic-pitch lets
            // overtones through only faintly (0.34-0.44), a played
            // twelfth lies above (0.47-0.74), even if it is detected quieter than
            // its fundamental (ratio 0.6-0.98 as with the
            // overtones: C3 C4 E4 G4 became C E,
            // 2026-10-30). The activation does not depend
            // on the level of the file (-35 dB: same or higher).
            // The same for the higher harmonics (7th to 16th): a sound with
            // a weak fundamental or a square wave gave single high notes
            // (C3 -> A#5/D6, activation 0.31-0.42; played there: 0.65-0.80).
            // The octave: basic-pitch hears the 2nd harmonic of C3 as C4
            // when C5 sounds too (C3 E4 G4 C5, activation 0.48), but a played
            // C4 can lie just as low (0.47-0.59). The audio tells them apart:
            // a played octave adds its own fundamental, so it sounds at least
            // as loud as the note below (saw +3.5 dB, piano +3 dB); the 2nd
            // harmonic alone stays below it (saw -6 dB, organ -2 dB)
            std::set<int> overtones;

            for (auto& n : notes)
                for (auto& m : notes)
                {
                    const int iv = n.pitch - m.pitch;
                    const bool sounding = n.start < t1 && n.end > t0 && m.start < t1 && m.end > t0;

                    if (! sounding || std::abs (n.start - m.start) >= 0.05 || n.amplitude >= m.amplitude)
                        continue;

                    if (isHarmonicInterval (iv) && n.amplitude < 0.45)
                        overtones.insert (n.pitch);
                    else if (iv == 12 && octaveIsHarmonic (n, m) && ! lateOverSame (n.pitch))
                        overtones.insert (n.pitch);
                }

            std::map<int, double> real;   // without overtones, for keepOctaves

            for (auto& [p, w] : tones)
            {
                bool overtone = overtones.count (p) > 0;

                for (auto& [q, wq] : tones)
                    overtone = overtone || (p - q == 12 && w < 0.6 * wq && ! lateOverSame (p));

                if (! overtone)
                    pc[(size_t) (p % 12)] = juce::jmax (pc[(size_t) (p % 12)], w), real[p] = w;
            }

            const double top = *std::max_element (pc.begin(), pc.end());

            if (top <= 0.0)
                continue;

            std::vector<int> order (12);

            for (int k = 0; k < 12; ++k)
                order[(size_t) k] = k;

            std::sort (order.begin(), order.end(), [&] (int a, int b) { return pc[(size_t) a] > pc[(size_t) b]; });

            // Number of voices per attack from the sounding pitch classes, not from
            // the average over the part (field test 1l: four-voice strums
            // became dyads, rounded from 2.4); at most six
            std::vector<int> chord;

            for (int k = 0; k < 12 && chord.size() < 6; ++k)
                if (pc[(size_t) order[(size_t) k]] >= 0.15 * top
                    || (poly && chord.size() < 2 && pc[(size_t) order[(size_t) k]] >= 0.05 * top))   // at least a dyad
                    chord.push_back (order[(size_t) k]);

            voicesPerHit.push_back ((double) chord.size());

            // Voicing: per pitch class the octave within the core register that is
            // closest to the previous chord (first chord: around the middle)
            const double centre = prev.empty() ? 0.5 * (core.first + core.second)
                                               : std::accumulate (prev.begin(), prev.end(), 0.0) / (double) prev.size();
            std::vector<int> pitches;

            // keepOctaves: each note in the octave where it sounds (also
            // octave doublings from half weight on), instead of placed in the core register
            if (keepOctaves)
                for (auto& [p, w] : real)
                    if (std::find (chord.begin(), chord.end(), p % 12) != chord.end()
                        && (w >= 0.5 * pc[(size_t) (p % 12)] || lateOverSame (p)))
                        pitches.push_back (p);

            for (int c : keepOctaves ? std::vector<int>() : chord)
            {
                int best = -1;
                double bestCost = 1.0e9;

                for (int p = juce::jmax (0, core.first - 12); p <= juce::jmin (127, core.second + 12); ++p)
                {
                    if (p % 12 != c || std::find (pitches.begin(), pitches.end(), p) != pitches.end())
                        continue;

                    double cost = std::abs (p - centre);

                    for (int q : prev)
                        cost = juce::jmin (cost, (double) std::abs (p - q) + 0.5);

                    if (p < core.first || p > core.second)
                        cost += 12.0;   // outside the core register only if there is no other way

                    if (cost < bestCost)
                        bestCost = cost, best = p;
                }

                if (best >= 0)
                    pitches.push_back (best);
            }

            std::sort (pitches.begin(), pitches.end());

            // Velocity by attack strength: note level, otherwise X strong / x
            const int vel = loudest > -100.0 ? juce::jlimit (50, 120, (int) std::round (105.0 + 2.0 * loudest))
                                             : sl.hit == 'X' ? 100 : 85;
            const double start = juce::jmax (0.0, t0 + shift);
            const double len = juce::jmax (0.05, (t1 - t0) * 0.97);

            // Strum at most 25 ms and 15 % of the distance to the next
            // attack: the offset measured on separated layers is
            // smeared (field test 1l: 58 ms on eighth-note attacks sounded
            // like passing notes)
            const double strumSec = strum && pitches.size() >= 2 ? juce::jmin (0.001 * v.staggerMs, 0.025, 0.15 * (t1 - t0)) : 0.0;

            for (size_t k = 0; k < pitches.size(); ++k)
            {
                PlayedNote pn;
                pn.pitch = pitches[k];
                pn.start = start + (pitches.size() > 1 ? strumSec * (double) k / (double) (pitches.size() - 1) : 0.0);
                pn.length = juce::jmax (0.05, len - (pn.start - start));
                pn.velocity = vel;
                out.push_back (pn);
            }

            prev = pitches;
            ++hitCount;
        }

        if (out.empty())
            return "no chords found in the source";

        auto o = new juce::DynamicObject();
        o->setProperty ("hits", hitCount);
        o->setProperty ("hitsPerBar", num ((double) hitCount / juce::jmax (1.0, (double) v.bars.size()), 0.1));
        // Voices: median per attack (each attack has its own count)
        std::sort (voicesPerHit.begin(), voicesPerHit.end());
        o->setProperty ("voices", (int) voicesPerHit[voicesPerHit.size() / 2]);
        o->setProperty ("register", voice::noteName (core.first) + juce::String::fromUTF8 ("–") + voice::noteName (core.second));
        o->setProperty ("shiftMs", num (1000.0 * shift, 1.0));
        o->setProperty ("strumMs", strum ? num (juce::jmin (v.staggerMs, 25.0), 1.0) : juce::var (0));
        o->setProperty ("sourceStart", d.src.start);
        o->setProperty ("gridFrom", d.gridFrom);
        o->setProperty ("hitsFrom", byHits ? "chordHits" : "note onsets");
        info = juce::var (o);
        return {};
    }

    // Split a recording using example sounds (guided NMF): examples
    // [{name, file}] per instrument (e.g. layer files of an exposed
    // passage), target one file or several (summed). Per example one
    // file <dir>/split-<name>.wav, plus split-rest.wav.
    juce::var opSplitLayer (DawdContext& ctx, const juce::var& cmd)
    {
        auto* ex = cmd.getProperty ("examples", {}).getArray();

        if (ex == nullptr || ex->size() < 2)
            return resultObj (false, { { "error", juce::String::fromUTF8 ("need examples: [{name, file}, …] — at least two instruments, each alone") } });

        juce::StringArray targets;

        if (auto* tl = cmd.getProperty ("target", {}).getArray())
            for (auto& t : *tl)
                targets.add (t.toString());
        else if (cmd.hasProperty ("target"))
            targets.add (cmd.getProperty ("target", {}).toString());

        if (targets.isEmpty())
            return resultObj (false, { { "error", "need target (a file or a list of files to split)" } });

        juce::StringArray names;
        std::vector<guided::Stereo> sources;

        for (auto& e : *ex)
        {
            const auto name = e.getProperty ("name", {}).toString();
            const auto file = juce::File (e.getProperty ("file", {}).toString());

            if (name.isEmpty() || ! juce::File::createLegalFileName (name).equalsIgnoreCase (name) || name == "rest" || names.contains (name))
                return resultObj (false, { { "error", "each example needs a unique plain name (not 'rest'): " + name } });

            guided::Stereo x;

            if (! file.existsAsFile() || ! loadStereo (ctx, file, x))
                return resultObj (false, { { "error", "no such file: " + file.getFullPathName() } });

            names.add (name);
            sources.push_back (std::move (x));
        }

        guided::Stereo target;
        double rate = 0.0;

        for (auto& t : targets)
        {
            const auto f = juce::File (t);
            std::unique_ptr<juce::AudioFormatReader> r (f.existsAsFile() ? ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (f) : nullptr);
            guided::Stereo x;

            if (r == nullptr || ! loadStereo (ctx, f, x))
                return resultObj (false, { { "error", "no such file: " + t } });

            if (rate == 0.0)
                rate = r->sampleRate;
            else if (std::abs (rate - r->sampleRate) > 1.0)
                return resultObj (false, { { "error", "target files need the same sample rate" } });

            if (target[0].empty())
                target = x;
            else
                for (int c = 0; c < 2; ++c)
                    for (size_t i = 0; i < juce::jmin (target[(size_t) c].size(), x[(size_t) c].size()); ++i)
                        target[(size_t) c][i] += x[(size_t) c][i];
        }

        auto dir = cmd.hasProperty ("dir") ? juce::File (cmd.getProperty ("dir", {}).toString())
                                           : juce::File (targets[0]).getParentDirectory().getChildFile ("split");

        if (cmd.hasProperty ("dir") && ! juce::File::isAbsolutePath (cmd.getProperty ("dir", {}).toString()))
            return resultObj (false, { { "error", "dir must be an absolute path" } });

        std::vector<guided::Stereo> parts;

        if (auto e = guided::split (sources, target, rate, parts); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        dir.createDirectory();
        names.add ("rest");
        juce::Array<juce::var> out;
        double loudest = -120.0;

        for (size_t i = 0; i < parts.size(); ++i)
            if (names[(int) i] != "rest")
                loudest = juce::jmax (loudest, rmsDb (parts[i]));

        for (size_t i = 0; i < parts.size(); ++i)
        {
            const auto f = dir.getChildFile ("split-" + names[(int) i] + ".wav");

            if (! saveStereo (f, parts[i], rate))
                return resultObj (false, { { "error", "cannot write " + f.getFullPathName() } });

            auto o = new juce::DynamicObject();
            o->setProperty ("name", names[(int) i]);
            o->setProperty ("file", f.getFullPathName());
            o->setProperty ("dbFs", num (rmsDb (parts[i]), 0.1));
            o->setProperty ("levelDb", num (rmsDb (parts[i]) - loudest, 0.1));
            out.add (juce::var (o));
        }

        const auto gap = withoutRestDb (parts);
        juce::StringArray hints { juce::String::fromUTF8 ("describe each part on its own (describeVoice/describeTimbre with the file) — the parts are masks of the target, they add up to it; rest holds what no example explains") };

        if (auto h = restHint (gap); h.isNotEmpty())
            hints.add (h);

        return resultObj (true, { { "dir", dir.getFullPathName() }, { "parts", out }, { "withoutRestDb", num (gap, 0.1) },
                                  { "hints", hintVar (hints) } });
    }

    // How many instruments play besides drums, bass and vocals? The
    // range of a file is separated into six stems (other, guitar and keys are
    // the parts besides drums, bass and vocals); per audible part level, role, register,
    // bars, attacks and sound. Field test 1h: pad and struck
    // chords were together in the other stem, the chords 5 dB louder than the
    // pad — no tool showed the ratio. Field test 1i: in the full
    // chorus the model merged pad and chords, in the exposed intro it did not
    // — exposed {start, end} compares with such a passage.
    // Runs as a job (jobStatus): the separation takes minutes.
    namespace
    {
        // The reasons known before the job; "" = can run
        juce::String layersError (DawdContext& ctx, const juce::var& cmd)
        {
            if (! cmd.hasProperty ("file") || ! cmd.hasProperty ("start") || ! cmd.hasProperty ("end"))
                return juce::String::fromUTF8 ("need file, start and end (the part, at most 60 s — the reference or a stem of it)");

            const double start = cmd.getProperty ("start", 0.0), end = cmd.getProperty ("end", 0.0);

            if (end - start > 60.0)
                return juce::String::fromUTF8 ("range too long (at most 60 s) — describe the part, not the song");

            const auto ex = cmd.getProperty ("exposed", {});

            if (! ex.isVoid() && (! ex.isObject() || ! ex.hasProperty ("start") || ! ex.hasProperty ("end")
                                  || (double) ex.getProperty ("end", 0.0) - (double) ex.getProperty ("start", 0.0) > 60.0))
                return juce::String::fromUTF8 ("exposed needs {start, end} (at most 60 s) — a place where the stem plays alone (findRepeats exposed)");

            if (auto e = transcription::available(); e.isNotEmpty())
                return e;

            if (auto e = fileStemsError (ctx, cmd); e.isNotEmpty())
                return e;

            if (ex.isObject())
            {
                auto exRange = ex.clone();
                exRange.getDynamicObject()->setProperty ("file", cmd.getProperty ("file", {}));

                if (auto e = fileStemsError (ctx, exRange); e.isNotEmpty())
                    return "exposed: " + e;
            }

            return {};
        }
    }

    static juce::var layersNow (DawdContext& ctx, const juce::var& cmd, const Progress& progress)
    {
        const double start = cmd.getProperty ("start", 0.0), end = cmd.getProperty ("end", 0.0);
        const auto ex = cmd.getProperty ("exposed", {});
        auto range = cmd.clone();
        range.getDynamicObject()->removeProperty ("exposed");
        Layers6 here;

        if (auto e = describeLayers6 (ctx, range, here, part (progress, 0.0, ex.isObject() ? 0.48 : 1.0)); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        juce::Array<juce::var> layers;
        juce::StringArray roles;

        for (auto& L : here.layers)
        {
            layers.add (L.info);
            roles.add (L.role);
        }

        juce::StringArray h;
        const auto seen = summaries (here);

        if (here.layers.size() >= 2)
            h.add (juce::String ((int) here.layers.size()) + juce::String::fromUTF8 (" instruments besides drums/bass/vocals: ") + seen.joinIntoString ("; ")
                   + juce::String::fromUTF8 (" — build one track per layer, analyse each layer file on its own (describeVoice/describeTimbre/compareVoice against it), and set their balance by levelDb"));
        else if (here.layers.size() == 1)
            h.add (juce::String::fromUTF8 ("one instrument besides drums/bass/vocals: ") + seen[0]
                   + juce::String::fromUTF8 (" — if describeVoice still reports chordHits or layers, the parts share a sound class (the model cannot split them)"));
        else
            h.add (juce::String::fromUTF8 ("nothing besides drums/bass/vocals sounds here"));

        for (int i = 0; i < roles.size(); ++i)
            for (int j = i + 1; j < roles.size(); ++j)
                if (roles[i] == roles[j])
                    h.add (juce::String::fromUTF8 ("two layers with the same role (") + roles[i]
                           + juce::String::fromUTF8 (") — possibly one instrument split across stems: listen before building two tracks"));

        // A layer in only a few bars (e.g. a riff in the pickup) is
        // no substitute for an instrument that plays throughout
        for (auto& L : here.layers)
            if (L.bars.isNotEmpty() && ! L.bars.containsChar (',') && ! L.bars.containsChar ('-'))
                h.add (L.stem + juce::String::fromUTF8 (" sounds in bar ") + L.bars + juce::String::fromUTF8 (" only — a short part, not a layer that plays through"));

        auto res = resultObj (true);
        auto* o = res.getDynamicObject();

        if (ex.isObject())
        {
            // The same separation at the exposed passage: there the model separates
            // more cleanly; if a layer is missing here, it is inside another one
            auto exRange = range.clone();
            exRange.getDynamicObject()->setProperty ("start", ex.getProperty ("start", {}));
            exRange.getDynamicObject()->setProperty ("end", ex.getProperty ("end", {}));
            exRange.getDynamicObject()->removeProperty ("firstDownbeat");

            if (ex.hasProperty ("firstDownbeat"))
                exRange.getDynamicObject()->setProperty ("firstDownbeat", ex.getProperty ("firstDownbeat", {}));

            Layers6 there;

            if (auto e = describeLayers6 (ctx, exRange, there, part (progress, 0.48, 0.96)); e.isNotEmpty())
                return resultObj (false, { { "error", e == "cancelled" ? e : "exposed: " + e } });

            juce::Array<juce::var> exLayers;

            for (auto& L : there.layers)
                exLayers.add (L.info);

            auto eo = new juce::DynamicObject();
            eo->setProperty ("start", ex.getProperty ("start", {}));
            eo->setProperty ("end", ex.getProperty ("end", {}));
            eo->setProperty ("count", (int) there.layers.size());
            eo->setProperty ("layers", exLayers);
            o->setProperty ("exposed", juce::var (eo));

            const auto exSeen = summaries (there);
            bool missing = false;
            juce::String missingNote;

            for (auto& T : there.layers)
            {
                if (! T.held)
                    continue;

                const bool heldHere = std::any_of (here.layers.begin(), here.layers.end(), [] (const Layer6& L) { return L.held; });

                if (heldHere)
                    continue;

                // Where is it here? The layer with the newly struck
                // chords, or the loudest one whose register covers it
                juce::String host;

                for (auto& L : here.layers)
                    if (L.role.startsWith ("re-struck") || host.isEmpty())
                        host = L.stem;

                missing = true;
                missingNote = juce::String::fromUTF8 ("at the exposed place (") + juce::String ((double) ex.getProperty ("start", 0.0), 2) + juce::String::fromUTF8 ("–")
                              + juce::String ((double) ex.getProperty ("end", 0.0), 2) + " s) the part splits into: " + exSeen.joinIntoString ("; ")
                              + juce::String::fromUTF8 (". Here the held layer (") + T.stem + " " + T.role + " " + voice::noteName (T.lowest) + juce::String::fromUTF8 ("–")
                              + voice::noteName (T.highest) + juce::String::fromUTF8 (") has no layer of its own — in the full mix the model merged it")
                              + (host.isNotEmpty() ? juce::String::fromUTF8 (" into '") + host + "'" : juce::String());
                break;
            }

            // Merged: separate with the sounds of the exposed passage
            // (guided NMF) — one file per layer of the exposed passage
            if (missing && there.layers.size() >= 2)
            {
                const auto tag = juce::String ((double) ex.getProperty ("start", 0.0), 3) + "-" + juce::String ((double) ex.getProperty ("end", 0.0), 3);
                const auto splitDir = here.dir.getChildFile ("split " + tag);
                bool splitCached = true;

                for (auto& T : there.layers)
                    splitCached = splitCached && splitDir.getChildFile ("split-" + T.stem + ".wav").existsAsFile();

                splitCached = splitCached && splitDir.getChildFile ("split-rest.wav").existsAsFile();

                if (! splitCached)
                {
                    std::vector<guided::Stereo> sources;
                    guided::Stereo target;

                    for (auto& T : there.layers)
                    {
                        guided::Stereo x;

                        if (! loadStereo (ctx, juce::File (T.file), x))
                            return resultObj (false, { { "error", "cannot read " + T.file } });

                        sources.push_back (std::move (x));
                    }

                    for (auto& L : here.layers)
                    {
                        guided::Stereo x;

                        if (! loadStereo (ctx, juce::File (L.file), x))
                            return resultObj (false, { { "error", "cannot read " + L.file } });

                        if (target[0].empty())
                            target = x;
                        else
                            for (int c = 0; c < 2; ++c)
                                for (size_t i = 0; i < juce::jmin (target[(size_t) c].size(), x[(size_t) c].size()); ++i)
                                    target[(size_t) c][i] += x[(size_t) c][i];
                    }

                    std::vector<guided::Stereo> parts;

                    if (auto e = guided::split (sources, target, separation::sampleRate, parts); e.isNotEmpty())
                        return resultObj (false, { { "error", "split: " + e } });

                    splitDir.createDirectory();

                    for (size_t i = 0; i < parts.size(); ++i)
                    {
                        const auto f = splitDir.getChildFile ("split-" + (i < there.layers.size() ? there.layers[i].stem : juce::String ("rest")) + ".wav");

                        if (! saveStereo (f, parts[i], separation::sampleRate))
                            return resultObj (false, { { "error", "cannot write " + f.getFullPathName() } });
                    }
                }

                // Describe like layers; level relative to the loudest
                juce::StringArray names;

                for (auto& T : there.layers)
                    names.add (T.stem);

                names.add ("rest");
                std::map<juce::String, double> db;
                std::vector<guided::Stereo> splitParts;
                double loudestSplit = -120.0;

                for (auto& n : names)
                {
                    guided::Stereo x;
                    db[n] = loadStereo (ctx, splitDir.getChildFile ("split-" + n + ".wav"), x) ? rmsDb (x) : -120.0;

                    if (n != "rest")
                        loudestSplit = juce::jmax (loudestSplit, db[n]);

                    splitParts.push_back (std::move (x));
                }

                juce::Array<juce::var> splitLayers;
                juce::StringArray splitSeen;

                for (int i = 0; i < names.size(); ++i)
                {
                    if (! progress (0.96 + 0.04 * i / names.size()))
                        return resultObj (false, { { "error", "cancelled" } });

                    Layer6 S;

                    if (auto e = describeLayerFile (ctx, here.spec, names[i], splitDir.getChildFile ("split-" + names[i] + ".wav"), db[names[i]], loudestSplit, S); e.isNotEmpty())
                        return resultObj (false, { { "error", e } });

                    if (i < (int) there.layers.size())
                        S.info.getDynamicObject()->setProperty ("like", there.layers[(size_t) i].stem + " at the exposed place (" + there.layers[(size_t) i].role + ")");
                    else
                        S.info.getDynamicObject()->setProperty ("like", juce::String::fromUTF8 ("rest — what neither sound explains (other parts, bleed)"));

                    splitLayers.add (S.info);

                    if (i < (int) there.layers.size())
                        splitSeen.add (S.summary + " -> " + S.file);
                }

                auto so = new juce::DynamicObject();
                so->setProperty ("dir", splitDir.getFullPathName());
                so->setProperty ("cached", splitCached);
                so->setProperty ("layers", splitLayers);
                const auto gap = withoutRestDb (splitParts);
                so->setProperty ("withoutRestDb", num (gap, 0.1));
                o->setProperty ("split", juce::var (so));
                h.add (missingNote + juce::String::fromUTF8 (". Split with the sounds of the exposed place (split): ") + splitSeen.joinIntoString ("; ")
                       + juce::String::fromUTF8 (" — build one track per split layer, analyse and compare each against its split file (register, voicing, hits come from there; addMidiFromAudio {file: split file, shape: 'chords', bpm, firstDownbeat} writes a re-struck chord layer as played chords), and mix them at their levelDb; split-rest holds what neither sound explains"));

                if (auto rest = restHint (gap); rest.isNotEmpty())
                    h.add (rest);
            }
            else if (missing)
                h.add (missingNote + juce::String::fromUTF8 (". Build it as its own track with register and sound from the exposed layer file, and the re-struck chords as another track; take their balance from the exposed place"));

            if (! missing && there.layers.size() > here.layers.size())
                h.add (juce::String::fromUTF8 ("more layers at the exposed place (") + juce::String ((int) there.layers.size()) + " vs " + juce::String ((int) here.layers.size())
                       + juce::String::fromUTF8 (") — the model merged instruments in the full mix: ") + exSeen.joinIntoString ("; "));
        }
        else if (here.fullMix)
            h.add (juce::String::fromUTF8 ("drums/bass/vocals play here — in a full mix the model may merge instruments (e.g. a pad into re-struck chords): pass exposed {start, end} of a place where this part plays alone (findRepeats exposed) to compare"));

        if (std::any_of (here.layers.begin(), here.layers.end(), [] (const Layer6& L) { return L.stem != "other"; }))
            h.add (juce::String::fromUTF8 ("stem names are the model's classes — a 'guitar' layer may be a synth: go by role, soundsLike and register"));

        if (here.quietRest.isNotEmpty())
            h.add ("other (" + here.quietRest + juce::String::fromUTF8 (" dB) is not counted as a layer: it is what guitar, keys, bass, drums and vocals leave over, and this quiet it is mostly bleed — listen to other.wav if you miss a soft part"));

        if (! here.layers.empty() && here.layers.front().stem == "other" && here.layers.front().levelDb < -doubtfulRestDb)
            h.add ("other (" + juce::String (here.layers.front().levelDb, 1) + juce::String::fromUTF8 (" dB) may be bleed of the other instruments instead of a soft part of its own — listen to its file before you build a track for it"));

        // other has no instrument of its own: parts of guitar and keys end up there
        if (here.layers.size() >= 2 && here.layers.front().stem == "other")
            h.add (juce::String::fromUTF8 ("levelDb compares stems, not instruments: other is what the five instruments leave over and can hold parts of the guitar or keys, so the real balance can be the other way round — compareClasses gives the level per instrument class"));

        o->setProperty ("file", cmd.getProperty ("file", {}));
        o->setProperty ("start", start);
        o->setProperty ("end", end);
        o->setProperty ("dir", here.dir.getFullPathName());
        o->setProperty ("cached", here.cached);
        o->setProperty ("count", (int) here.layers.size());
        o->setProperty ("layers", layers);
        o->setProperty ("others", here.rest);
        o->setProperty ("hints", hintVar (h));
        return res;
    }

    juce::var opDescribeLayers (DawdContext& ctx, const juce::var& cmd)
    {
        if (auto e = layersError (ctx, cmd); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        return startLayerJob (ctx, "describeLayers", [&ctx, cmd = cmd.clone()] (const Progress& p) { return layersNow (ctx, cmd, p); });
    }

    // timeline: false leaves out the CLAP timeline per bar; voice: true
    // adds the playing style (glide, vibrato) — for the plugin profiles
    // (tools/profile_plugin.py measures both per render in one call)
    juce::var opDescribeTimbre (DawdContext& ctx, const juce::var& cmd)
    {
        VoiceData d;

        if (auto e = analyse (ctx, cmd, d, true, (bool) cmd.getProperty ("timeline", true)); e.isNotEmpty())
            return resultObj (false, { { "error", e } });

        auto res = resultObj (true);
        auto* o = res.getDynamicObject();
        describeHead (*o, d);
        o->setProperty ("timbre", timbreVar (d, (bool) cmd.getProperty ("detail", false)));
        o->setProperty ("hints", hintVar (timbreHints (d)));

        if ((bool) cmd.getProperty ("voice", false))
        {
            auto v = voiceSummary (d);
            v.getDynamicObject()->setProperty ("vibratoCents", num (d.v.vibratoCents, 1.0));
            v.getDynamicObject()->setProperty ("vibratoHz", num (d.v.vibratoHz, 0.1));
            o->setProperty ("voice", v);
        }

        return res;
    }

    namespace
    {
        struct Deviation
        {
            double weight = 0.0;
            juce::String what, ref, yours, fix;
            juce::StringArray keys;   // Parameter keywords for suggestions
        };

        // Parameters of your own instrument whose name contains a keyword
        juce::StringArray paramsFor (DawdContext& ctx, const juce::String& plugin, const juce::StringArray& keys)
        {
            juce::StringArray out;

            if (plugin.isEmpty() || keys.isEmpty())
                return out;

            auto* mt = findModuleTrack (*ctx.edit, plugin);
            auto* p = mt != nullptr ? modulePlugin (*mt) : nullptr;

            if (p == nullptr)
                return out;

            for (auto* prm : p->getAutomatableParameters())
            {
                auto name = parameterLabel (*p, *prm);
                auto lower = name.toLowerCase();

                // Surge: scene B is mostly silent — scene A first
                if (lower.startsWith ("b "))
                    continue;

                for (auto& k : keys)
                    if (lower.contains (k))
                    {
                        out.addIfNotAlreadyThere (name);
                        break;
                    }

                if (out.size() >= 4)
                    break;
            }

            for (auto& st : pluginSettings (*p))
                for (auto& k : keys)
                    if (st.name.toLowerCase().contains (k) && out.size() < 5)
                        out.addIfNotAlreadyThere (st.name);

            return out;
        }

        // Control for the glide time: Portamento/Glide, on 4OSC "Legato"
        // (0–500 ms, the pitch glides in this time). A mode switch
        // ("Voice Mode", "Play Mode") does not glide on its own (field test stil-1:
        // compareVoice named "Legato"/"Voice Mode", the agent searched for "Glide",
        // found nothing and took 4OSC for having no portamento)
        juce::StringArray glideTimeParams (DawdContext& ctx, const juce::String& plugin)
        {
            juce::StringArray out;
            auto* mt = plugin.isNotEmpty() ? findModuleTrack (*ctx.edit, plugin) : nullptr;
            auto* p = mt != nullptr ? modulePlugin (*mt) : nullptr;

            if (p == nullptr)
                return out;

            for (auto* prm : p->getAutomatableParameters())
            {
                auto name = parameterLabel (*p, *prm);
                auto lower = name.toLowerCase();

                if (lower.startsWith ("b ") || lower.contains ("mode") || lower.contains (" on") || lower.contains ("enable"))
                    continue;

                if (lower.contains ("portamento") || lower.contains ("glide") || (lower.contains ("legato") && (prm->getLabel().trim() == "ms" || prm->getCurrentValueAsString().trim().endsWith ("ms"))))
                    out.addIfNotAlreadyThere (name);
            }

            return out;
        }

        juce::String pitchList (const std::vector<int>& ps)
        {
            juce::StringArray s;

            for (auto p : ps)
                s.addIfNotAlreadyThere (voice::noteName (p));

            return s.joinIntoString (" ");
        }

        // Level per 16th and bar (maximum of 10-ms RMS in the slot, dB) —
        // for the comparison independent of the detected notes
        std::map<int, std::vector<double>> slotLevels (const VoiceData& d)
        {
            std::map<int, std::vector<double>> out;
            const auto& st = d.src.stereo;

            if (! d.v.hasGrid || st.empty() || st[0].empty())
                return out;

            const double rate = AnalysisSource::stereoRate;
            const size_t n = st[0].size(), hop = (size_t) (0.01 * rate);
            std::vector<double> env;

            for (size_t i = 0; i + hop <= n; i += hop)
            {
                double q = 0.0;

                for (size_t k = i; k < i + hop; ++k)
                    for (auto& c : st)
                        q += (double) c[k] * c[k];

                env.push_back (10.0 * std::log10 (q / (double) (hop * st.size()) + 1.0e-12));
            }

            for (auto& b : d.v.bars)
            {
                std::vector<double> lv (16, -120.0);

                for (int k = 0; k < 16; ++k)
                {
                    const double a = b.start + (b.end - b.start) * k / 16.0, e = b.start + (b.end - b.start) * (k + 1) / 16.0;

                    for (auto f = (long) (a / 0.01); f < (long) (e / 0.01); ++f)
                        if (f >= 0 && f < (long) env.size())
                            lv[(size_t) k] = juce::jmax (lv[(size_t) k], env[(size_t) f]);
                }

                out[b.bar] = lv;
            }

            return out;
        }

        std::vector<Deviation> compare (const VoiceData& r, const VoiceData& y)
        {
            std::vector<Deviation> out;
            const auto& rv = r.v;
            const auto& yv = y.v;
            auto f1 = [] (double v) { return known (v) ? juce::String (v, 2) : juce::String ("?"); };
            auto ms = [] (double v) { return known (v) ? juce::String (juce::roundToInt (v)) + " ms" : juce::String ("?"); };

            if (rv.notes.empty() || yv.notes.empty())
                return out;

            // Pair bars by time from the start of the range, not by
            // number: each side counts from its own first downbeat
            // (field test 1l: reference with firstDownbeat from the chorus,
            // own track from the bar before — "bar 5" compared shifted bars)
            auto yourBarAt = [&yv] (double t) -> const voice::Bar*
            {
                for (auto& b : yv.bars)
                    if (std::abs (b.start - t) < 0.25 * (b.end - b.start))
                        return &b;

                return nullptr;
            };

            // Articulation: held level and mean dip depth per
            // bar (steady — counted gaps and note counts already flip
            // between two renders of the same project, field test 1d)
            {
                auto art = [] (const voice::Voice& v)
                {
                    return "level held " + juce::String (juce::roundToInt ((known (v.sustainShare) ? v.sustainShare : 0.0) * 100)) + "% of the bar, dips "
                           + juce::String (known (v.dipDb) ? v.dipDb : 0.0, 1) + " dB, re-attacks " + juce::String (known (v.attackDbPerBeat) ? v.attackDbPerBeat : 0.0, 1) + " dB/beat";
                };
                const double dh = known (rv.sustainShare) && known (yv.sustainShare) ? rv.sustainShare - yv.sustainShare : 0.0;
                const double dd = known (rv.dipDb) && known (yv.dipDb) ? yv.dipDb - rv.dipDb : 0.0;
                const double ra = known (rv.attackDbPerBeat) ? rv.attackDbPerBeat : 0.0, ya = known (yv.attackDbPerBeat) ? yv.attackDbPerBeat : 0.0;
                const double da = ya - ra;
                const bool attacksDiffer = std::abs (da) >= 4.0 && juce::jmax (ra, ya) >= 2.0 * juce::jmax (0.5, juce::jmin (ra, ya));

                if (std::abs (dh) >= 0.2 || std::abs (dd) >= 3.0 || attacksDiffer)
                    out.push_back ({ std::abs (dh) * 4.0 + std::abs (dd) * 0.3 + (attacksDiffer ? std::abs (da) * 0.15 : 0.0), "articulation", art (rv), art (yv),
                                     dh > 0 || dd > 0 || da > 0 ? juce::String::fromUTF8 ("hold each note until the next onset (setMidiNotes lengths), fewer re-attacks; legato mode or a longer release")
                                                      : juce::String::fromUTF8 ("shorten the notes (staccato), leave gaps"),
                                     { "release", "play mode", "voice mode" } });
            }

            // Grids shifted against each other: the level curve per 16th fits
            // clearly better when offset by a few slots (field test 1f:
            // project grid from 0, music one 16th later, firstDownbeat
            // 0.135 only for the reference — every bar was compared shifted)
            {
                const auto rl = slotLevels (r), yl = slotLevels (y);
                std::vector<double> ra, ya;

                for (auto& [bar, lv] : rl)
                    if (auto it = yl.find (bar); it != yl.end())
                        for (int k = 0; k < 16; ++k)
                            ra.push_back (lv[(size_t) k]), ya.push_back (it->second[(size_t) k]);

                auto corr = [&] (int shift)
                {
                    double mx = 0, my = 0, sxy = 0, sxx = 0, syy = 0;
                    int n = 0;

                    for (int i = 0; i < (int) ra.size(); ++i)
                        if (const int j = i + shift; j >= 0 && j < (int) ya.size())
                            mx += ra[(size_t) i], my += ya[(size_t) j], ++n;

                    if (n < 16)
                        return 0.0;

                    mx /= n, my /= n;

                    for (int i = 0; i < (int) ra.size(); ++i)
                        if (const int j = i + shift; j >= 0 && j < (int) ya.size())
                            sxy += (ra[(size_t) i] - mx) * (ya[(size_t) j] - my), sxx += (ra[(size_t) i] - mx) * (ra[(size_t) i] - mx),
                            syy += (ya[(size_t) j] - my) * (ya[(size_t) j] - my);

                    return sxx > 0 && syy > 0 ? sxy / std::sqrt (sxx * syy) : 0.0;
                };

                if (ra.size() >= 32)
                {
                    const double c0 = corr (0);
                    int best = 0;
                    double cb = c0;

                    for (int sft = -4; sft <= 4; ++sft)
                        if (const double c = corr (sft); c > cb)
                            cb = c, best = sft;

                    if (best != 0 && cb >= 0.5 && cb - c0 >= 0.15)
                        out.push_back ({ 4.0, "grids do not line up", "bar 1 on the reference grid",
                                         juce::String (std::abs (best)) + juce::String::fromUTF8 (" 16th(s) ") + (best > 0 ? "later" : "earlier")
                                             + " (level per 16th matches " + juce::String (cb, 2) + " shifted vs " + juce::String (c0, 2) + ")",
                                         juce::String::fromUTF8 ("the bars of both sides are compared shifted — give firstDownbeat for both sides (or move your clips) so bar 1 lines up; every per-bar result below is off until then"), {} });
                }
            }

            // Gaps: the reference sounds, your own track is almost silent —
            // per 16th paired by bar, level against the mean offset
            // of both sides (field test 1e: two missing bass notes, half a
            // second of silence; note detection had not found the notes
            // in the reference either, "no deviation")
            {
                const auto rl = slotLevels (r), yl = slotLevels (y);
                std::vector<double> diffs;
                double refPeak = -120.0;

                for (auto& [bar, lv] : rl)
                    for (auto v : lv)
                        refPeak = juce::jmax (refPeak, v);

                for (auto& [bar, lv] : rl)
                    if (auto it = yl.find (bar); it != yl.end())
                        for (int k = 0; k < 16; ++k)
                            if (lv[(size_t) k] > refPeak - 30.0 && it->second[(size_t) k] > -80.0)
                                diffs.push_back (it->second[(size_t) k] - lv[(size_t) k]);

                if (diffs.size() >= 16)
                {
                    std::sort (diffs.begin(), diffs.end());
                    const double offset = diffs[diffs.size() / 2];
                    juce::StringArray gaps;
                    int gapSlots = 0;
                    const double slotSec = r.bpm > 0.0 ? 15.0 / r.bpm : 0.12;

                    for (auto& [bar, lv] : rl)
                    {
                        auto it = yl.find (bar);

                        if (it == yl.end())
                            continue;

                        for (int k = 0; k < 16;)
                        {
                            int e = k;

                            while (e < 16 && lv[(size_t) e] > refPeak - 30.0 && it->second[(size_t) e] - offset < lv[(size_t) e] - 15.0)
                                ++e;

                            if (e - k >= 2)
                            {
                                gaps.add ("bar " + juce::String (bar) + " beat " + juce::String (1.0 + k / 4.0, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".")
                                          + " (" + juce::String (juce::roundToInt ((e - k) * slotSec * 1000.0)) + " ms)");
                                gapSlots += e - k;
                            }

                            k = juce::jmax (e, k + 1);
                        }
                    }

                    if (! gaps.isEmpty())
                        out.push_back ({ 2.5 + 0.1 * gapSlots, "silent where the reference sounds", "sounds there",
                                         gaps.size() > 4 ? gaps.joinIntoString (", ", 0, 4) + " (+" + juce::String (gaps.size() - 4) + " more)" : gaps.joinIntoString (", "),
                                         juce::String::fromUTF8 ("notes are missing or end too early there — the note detection can miss held reference notes, so check those beats in the reference (describeVoice with start/end, detail) and fill them (setMidiNotes)"), {} });
                }
            }

            // Instrumentation over time: the reference changes the sound at one point
            // (an instrument comes in or leaves), your own
            // track does not — or the other way round (paired by time, +-1 bar)
            {
                const double barSec = ! yv.bars.empty() ? yv.bars.front().end - yv.bars.front().start : 2.0;

                auto near = [barSec] (const std::vector<VoiceData::Change>& cs, double t)
                {
                    for (auto& c : cs)
                        if (std::abs (c.time - t) <= 1.25 * barSec)
                            return true;

                    return false;
                };

                // Bar number of your own track at the same time
                auto yourBar = [&yourBarAt] (const VoiceData::Change& c)
                {
                    auto* b = yourBarAt (c.time);
                    return b != nullptr ? b->bar : c.bar;
                };

                auto txt = [] (const VoiceData::Change& c, int bar)
                {
                    return "bar " + juce::String (bar) + (c.more.isEmpty() ? juce::String() : " (more " + c.more.joinIntoString (", ") + ")");
                };

                if (! r.timeline.empty() && ! y.timeline.empty())
                {
                    for (auto& c : r.changes)
                        if (! near (y.changes, c.time))
                        {
                            out.push_back ({ 1.5, "sound changes over time", "changes at " + txt (c, yourBar (c)), "no change there",
                                             juce::String::fromUTF8 ("in the reference an instrument enters or leaves at bar ") + juce::String (yourBar (c))
                                                 + juce::String::fromUTF8 (" — describe the reference's bars before and after separately (describeVoice/describeTimbre with start/end) and build the second part on its own track"), {} });
                            break;
                        }

                    for (auto& c : y.changes)
                        if (! near (r.changes, c.time))
                        {
                            out.push_back ({ 1.0, "sound changes over time", "no change there", "changes at " + txt (c, c.bar),
                                             juce::String::fromUTF8 ("yours changes its sound at bar ") + juce::String (c.bar) + juce::String::fromUTF8 (", the reference does not — check that bar"), {} });
                            break;
                        }
                }
            }

            // Chord attacks over held notes: the reference has a
            // second part that strikes chords with rests, your own track
            // clearly fewer chord attacks
            {
                const auto& rc = r.v.chordHits;
                const auto& yc = y.v.chordHits;
                const double rp = known (rc.perBar) ? rc.perBar : 0.0;
                // both sides counted from the audio (2026-10-25, Q5-a:
                // counted from the MIDI notes, your own track reported missing attacks
                // against its own render — Surge)
                const double yp = known (yc.perBar) ? yc.perBar : 0.0;

                if (rc.layer && yp < 0.6 * rp)
                    out.push_back ({ 2.5, "chord hits over the held notes",
                                     juce::String (rp, 1) + juce::String::fromUTF8 (" chord hits/bar (") + juce::String (rc.hiddenPerBar, 1) + " hidden in held notes)",
                                     juce::String (yp, 1) + " chord hits/bar",
                                     juce::String::fromUTF8 ("the reference re-strikes chords with pauses over its held notes — a second instrument. Build it on its own track: describeVoice on the reference shows bars[].hits (X = hit) and hitTones; keep the pad held. Compare the hits track and the pad together (render both) — each alone misses the other"), {} });
            }

            // Rhythmic part under the notes (pulses): the reference re-strikes
            // sounding notes in 16ths, your own track does not
            // (or the other way round) — note comparison and articulation do not see that
            {
                const auto& rp = rv.pulse;
                const auto& yp = yv.pulse;
                auto txt = [] (const voice::Pulse& p)
                {
                    if (! p.layer)
                        return juce::String ("none (the onsets follow the notes)");

                    return juce::String (p.perBar, 1) + " onsets/bar" + (p.layer ? " on " + p.grid : juce::String())
                           + (p.layer && p.heldShare < 0.5 && known (p.decayMs) ? ", decay ~" + juce::String (juce::roundToInt (p.decayMs)) + " ms" : juce::String())
                           + (p.layer && p.chord.isNotEmpty() ? ", tones " + p.chord : juce::String());
                };
                const double rc = rp.layer ? rp.perBar : 0.0, yc = yp.layer ? yp.perBar : 0.0;

                if (rp.layer && yc < 0.6 * rc)
                    out.push_back ({ 3.0, "rhythmic part under the notes", txt (rp), txt (yp),
                                     juce::String::fromUTF8 ("the reference re-strikes its tones in a pulse that the notes do not show — add a second track with short notes on the pulse pattern (describeVoice on the reference: bars[].pulse, pulseTones), short amp envelope (decay ~")
                                         + (known (rp.decayMs) ? juce::String (juce::roundToInt (rp.decayMs)) : juce::String ("150")) + " ms, sustain low)", { "decay", "sustain" } });
                else if (yp.layer && rc < 0.6 * yc)
                    out.push_back ({ 2.0, "rhythmic part under the notes", txt (rp), txt (yp),
                                     juce::String::fromUTF8 ("yours re-strikes in a pulse the reference does not have — hold the notes instead (longer notes, no repeated hits, no gate/tremolo)"), {} });
                else if (rp.layer && yp.layer && known (rp.decayMs) && known (yp.decayMs)
                         && juce::jmax (rp.decayMs, yp.decayMs) >= 2.0 * juce::jmin (rp.decayMs, yp.decayMs) && std::abs (rp.decayMs - yp.decayMs) >= 60.0)
                    out.push_back ({ 1.0, "pulse decay", txt (rp), txt (yp),
                                     yp.decayMs > rp.decayMs ? juce::String ("shorter pulses: lower decay/sustain of the amp envelope") : juce::String ("longer pulses: more decay/sustain"),
                                     { "decay", "sustain" } });
            }

            // Register
            if (const int dp = (int) std::round (yv.meanPitch - rv.meanPitch); std::abs (dp) >= 5)
                out.push_back ({ std::abs (dp) / 5.0, "register", voice::noteName (rv.lowest) + juce::String::fromUTF8 ("–") + voice::noteName (rv.highest),
                                 voice::noteName (yv.lowest) + juce::String::fromUTF8 ("–") + voice::noteName (yv.highest),
                                 "transpose by " + juce::String (-dp) + " semitones" + (std::abs (std::abs (dp) - 12) <= 2 ? " (an octave)" : ""), {} });

            // Carrying notes per bar (sounding duration x level, the notes that
            // make up 80 % of it) — paired by bar number
            {
                auto main = [] (const voice::Bar& b)
                {
                    auto w = b.weights;
                    std::sort (w.begin(), w.end(), [] (auto& x, auto& y) { return x.second > y.second; });
                    double total = 0.0, acc = 0.0;

                    for (auto& [p, x] : w)
                        total += x;

                    std::vector<int> out;

                    for (auto& [p, x] : w)
                    {
                        if (acc >= 0.8 * total || out.size() >= 4)
                            break;

                        out.push_back (p);
                        acc += x;
                    }

                    return out;
                };

                juce::StringArray bars;
                double weight = 0.0;

                for (auto& rb : rv.bars)
                {
                    auto yit = yourBarAt (rb.start);

                    if (yit == nullptr || rb.bar < 1 || yit->bar < 1 || bars.size() >= 4)
                        continue;

                    // Message in the counting of your own track (that is where you change things)
                    const auto barTxt = "bar " + juce::String (yit->bar) + (yit->bar != rb.bar ? " (ref bar " + juce::String (rb.bar) + ")" : juce::String());

                    auto rm = main (rb), ym = main (*yit);

                    if (rm.empty() || ym.empty())
                        continue;

                    // Weighted pitch-class profile (cosine): two almost equally
                    // heavy secondary notes would otherwise flip the set
                    std::array<double, 12> rp {}, yp {};

                    for (auto& [p, x] : rb.weights) rp[(size_t) (p % 12)] += x;
                    for (auto& [p, x] : yit->weights) yp[(size_t) (p % 12)] += x;

                    double dot = 0.0, nr = 0.0, ny = 0.0;

                    for (size_t k = 0; k < 12; ++k)
                        dot += rp[k] * yp[k], nr += rp[k] * rp[k], ny += yp[k] * yp[k];

                    const double cosine = nr > 0.0 && ny > 0.0 ? dot / std::sqrt (nr * ny) : 1.0;
                    const double oct = (double) ym[0] - (double) rm[0];   // most carrying note

                    if (cosine < 0.6)
                        bars.add (barTxt + ": ref " + pitchList (rm) + " / yours " + pitchList (ym)), weight += 0.6;
                    else if (std::abs (oct) >= 9.0 && rm[0] % 12 == ym[0] % 12)
                        bars.add (barTxt + ": " + voice::noteName (ym[0]) + " instead of " + voice::noteName (rm[0])), weight += 0.4;
                }

                if (! bars.isEmpty())
                    out.push_back ({ juce::jmin (2.5, weight), "main notes per bar", "", "", bars.joinIntoString ("; "), {} });
            }

            // Voices and spacing
            if (const double dv = yv.voices - rv.voices; std::abs (dv) >= 0.6)
                out.push_back ({ std::abs (dv), "voicing", voicesText (rv.voices), voicesText (yv.voices),
                                 dv > 0 ? juce::String::fromUTF8 ("drop chord tones — fewer simultaneous notes") : juce::String ("add chord tones"), {} });

            if (known (rv.staggerMs) && rv.staggerMs >= 40.0 && (! known (yv.staggerMs) || yv.staggerMs < 20.0))
                out.push_back ({ 1.0, "chord onsets", "staggered ~" + ms (rv.staggerMs), known (yv.staggerMs) ? "block (" + ms (yv.staggerMs) + ")" : juce::String ("no chords"),
                                 "offset the voices by ~" + ms (rv.staggerMs) + juce::String::fromUTF8 (" (lower voice first or strum) instead of block chords"), {} });

            // Pitch contour
            if (rv.glideShare - yv.glideShare >= 0.2)
                out.push_back ({ 1.0 + 3.0 * (rv.glideShare - yv.glideShare), "glide",
                                 juce::String (juce::roundToInt (rv.glideShare * 100)) + "% of legato note changes, ~" + ms (rv.glideMs),
                                 juce::String (juce::roundToInt (yv.glideShare * 100)) + "%",
                                 juce::String::fromUTF8 ("portamento ~") + ms (rv.glideMs) + juce::String::fromUTF8 (" (mono/legato fingered mode slides only between overlapping notes) or pitch bends into the notes"),
                                 { "portamento", "glide", "play mode", "voice mode", "legato" } });
            else if (yv.glideShare - rv.glideShare >= 0.2)
                out.push_back ({ 1.0 + 2.0 * (yv.glideShare - rv.glideShare), "glide", juce::String (juce::roundToInt (rv.glideShare * 100)) + "%",
                                 juce::String (juce::roundToInt (yv.glideShare * 100)) + "% of legato note changes slide", "turn portamento off", { "portamento", "glide" } });

            if (rv.vibratoShare - yv.vibratoShare >= 0.25)
                out.push_back ({ 1.0, "vibrato", juce::String (juce::roundToInt (rv.vibratoCents)) + " c @ " + juce::String (rv.vibratoHz, 1) + " Hz", "none",
                                 "add vibrato (LFO to pitch ~" + juce::String (rv.vibratoHz, 1) + " Hz)", { "vibrato", "lfo" } });

            if (known (rv.tuneCents) && known (yv.tuneCents) && std::abs (rv.tuneCents - yv.tuneCents) > 15.0)
                out.push_back ({ 0.7, "tuning", juce::String (juce::roundToInt (rv.tuneCents)) + " c", juce::String (juce::roundToInt (yv.tuneCents)) + " c",
                                 "fine-tune by " + juce::String (juce::roundToInt (rv.tuneCents - yv.tuneCents)) + " cents", { "fine", "tune" } });

            if (known (rv.swellDb) && known (yv.swellDb) && rv.swellDb - yv.swellDb >= 2.5)
                out.push_back ({ 0.8, "dynamics", "swells +" + juce::String (rv.swellDb, 1) + " dB after the attack", juce::String (yv.swellDb, 1) + " dB",
                                 "slower amp/filter attack or a volume swell per note", { "attack" } });

            // Rhythm: onsets per bar
            {
                auto onsets = [] (const voice::Voice& v)
                {
                    std::vector<double> c;

                    for (auto& b : v.bars)
                        c.push_back ((double) b.pattern.retainCharacters ("x").length());

                    std::sort (c.begin(), c.end());
                    return c.empty() ? 0.0 : c[c.size() / 2];
                };

                const double ro = onsets (rv), yo = onsets (yv);

                if (ro > 0 && yo > 0 && std::abs (yo - ro) >= 2.0 && (yo / ro >= 1.6 || ro / yo >= 1.6))
                    out.push_back ({ juce::jmin (2.0, std::abs (std::log2 (yo / ro))), "rhythm", juce::String (ro, 0) + " onsets/bar",
                                     juce::String (yo, 0) + " onsets/bar", yo > ro ? juce::String ("play fewer, longer notes") : juce::String ("play more onsets"), {} });
            }

            if (! r.timbre || ! y.timbre)
                return out;

            const auto& rt = r.tb;
            const auto& yt = y.tb;

            // Envelope only from at least three notes with a clear onset per side
            const bool envOk = rt.envelopeNotes >= 3 && yt.envelopeNotes >= 3;

            if (envOk && known (rt.attackMs) && known (yt.attackMs) && std::abs (rt.attackMs - yt.attackMs) >= 15.0
                && juce::jmax (rt.attackMs, yt.attackMs) >= 2.0 * juce::jmax (1.0, juce::jmin (rt.attackMs, yt.attackMs)))
                out.push_back ({ 1.2, "attack", ms (rt.attackMs), ms (yt.attackMs), "amp envelope attack ~" + ms (rt.attackMs), { "attack" } });

            if (envOk && known (rt.sustainDb) && known (yt.sustainDb) && std::abs (rt.sustainDb - yt.sustainDb) >= 6.0)
                out.push_back ({ 0.8, "sustain", juce::String (rt.sustainDb, 1) + " dB", juce::String (yt.sustainDb, 1) + " dB",
                                 rt.sustainDb > yt.sustainDb ? juce::String ("raise sustain / longer decay") : juce::String ("lower sustain, shorter decay"), { "sustain", "decay" } });

            if (envOk && known (rt.releaseMs) && known (yt.releaseMs) && std::abs (rt.releaseMs - yt.releaseMs) >= 150.0)
                out.push_back ({ 0.6, "release", ms (rt.releaseMs), ms (yt.releaseMs), "release ~" + ms (rt.releaseMs), { "release" } });

            // Brightness from the long-term spectrum of both sides (V1)
            if (known (rt.longTermCentroidHz) && known (yt.longTermCentroidHz) && rt.longTermCentroidHz > 0 && yt.longTermCentroidHz > 0)
                if (const double oct = std::log2 (yt.longTermCentroidHz / rt.longTermCentroidHz); std::abs (oct) >= 0.5)
                    out.push_back ({ std::abs (oct) * 1.5, "brightness", juce::String (juce::roundToInt (rt.longTermCentroidHz)) + " Hz centroid (long-term spectrum)",
                                     juce::String (juce::roundToInt (yt.longTermCentroidHz)) + " Hz", oct > 0 ? juce::String ("darker: filter cutoff down") : juce::String ("brighter: filter cutoff up"),
                                     { "cutoff", "filter", "bright" } });

            // Cut-through: attack, presence, roughness (field test 1k: the
            // chords did not cut through — soft, clean, without upper mids)
            // for the CLAP class below: if soft attack or roughness differ,
            // the label alone leads to the wrong sound
            juce::StringArray traits, tries;
            const bool attackOff = known (rt.transientDb) && known (yt.transientDb) && std::abs (rt.transientDb - yt.transientDb) >= 3.0;

            if (attackOff && rt.transientDb > yt.transientDb)
                traits.add ("struck harder"), tries.add ("a sharper attack (plucked/picked, MDA Transient)");
            else if (attackOff)
                traits.add ("softer"), tries.add ("a softer attack");

            if (attackOff)
                out.push_back ({ 1.1, "attack strength", juce::String (rt.transientDb, 1) + " dB transient", juce::String (yt.transientDb, 1) + " dB",
                                 rt.transientDb > yt.transientDb
                                     ? juce::String::fromUTF8 ("harder hits: shorter amp attack and decay to a lower sustain, a transient shaper (MDA Transient: attack up), a compressor with slower attack (lets the hit through), or a plucked/picked sound")
                                     : juce::String::fromUTF8 ("softer hits: longer amp attack, a compressor with fast attack, or less transient (MDA Transient: attack down)"),
                                 { "attack", "decay", "sustain" } });

            // Presence and roughness only if the highs are audible on one
            // side (package 13: 4OSC renders of the same state scattered
            // by 3 dB at -85 dB; the flatness of a silent band is noise)
            const bool highsHeard = ! (known (rt.presenceDb) && known (yt.presenceDb)) || juce::jmax (rt.presenceDb, yt.presenceDb) >= -60.0;

            if (known (rt.presenceDb) && known (yt.presenceDb) && highsHeard && std::abs (rt.presenceDb - yt.presenceDb) >= 3.0)
                out.push_back ({ 0.6, "presence", juce::String (rt.presenceDb, 1) + " dB at 1-5 kHz", juce::String (yt.presenceDb, 1) + " dB",
                                 rt.presenceDb > yt.presenceDb
                                     ? "more presence: EQ +" + juce::String (juce::roundToInt (rt.presenceDb - yt.presenceDb)) + juce::String::fromUTF8 (" dB around 2–4 kHz (or less below 500 Hz); drive adds upper harmonics")
                                     : "less presence: EQ -" + juce::String (juce::roundToInt (yt.presenceDb - rt.presenceDb)) + juce::String::fromUTF8 (" dB around 2–4 kHz"),
                                 { "high", "mid", "gain" } });

            // relative: twice as rough counts, even if the flatness stays
            // small (field test 1k: reference 0.12 against 0.05 — distorted against clean)
            const bool roughOff = highsHeard && known (rt.roughness) && known (yt.roughness) && std::abs (rt.roughness - yt.roughness) >= 0.04
                                  && juce::jmax (rt.roughness, yt.roughness) >= 1.8 * juce::jmax (0.01, juce::jmin (rt.roughness, yt.roughness));

            if (roughOff && rt.roughness > yt.roughness)
                traits.add ("rougher"), tries.add ("drive (Overdrive after the preset, or a driven synth / distorted guitar preset)");
            else if (roughOff)
                traits.add ("cleaner"), tries.add ("less drive");

            if (roughOff)
                out.push_back ({ 1.3, "roughness", juce::String (rt.roughness, 2) + " (2-8 kHz flatness)", juce::String (yt.roughness, 2),
                                 rt.roughness > yt.roughness
                                     ? juce::String::fromUTF8 ("rougher/driven: drive or distortion (MDA Overdrive, MDA Bandisto, Surge XT Effects distortion/waveshaper, 4OSC Distortion), or a noise/detuned layer")
                                     : juce::String::fromUTF8 ("cleaner: less drive/distortion, fewer detuned voices"),
                                 { "drive", "dist", "noise" } });

            if (known (rt.slopeDbOct) && known (yt.slopeDbOct) && std::abs (rt.slopeDbOct - yt.slopeDbOct) >= 4.0)
                out.push_back ({ 0.7, "overtones", rt.wave + " " + juce::String (rt.slopeDbOct, 1) + " dB/oct", yt.wave + " " + juce::String (yt.slopeDbOct, 1) + " dB/oct",
                                 "oscillator shape / filter slope toward " + rt.wave, { "osc", "shape", "wave" } });

            if (known (rt.noteSweepOct) && known (yt.noteSweepOct) && std::abs (rt.noteSweepOct - yt.noteSweepOct) >= 0.4)
                out.push_back ({ 0.8, "filter envelope", juce::String (rt.noteSweepOct, 1) + " oct per note", juce::String (yt.noteSweepOct, 1) + " oct",
                                 rt.noteSweepOct > yt.noteSweepOct ? juce::String ("more filter envelope amount (closes within the note)") : juce::String ("less filter envelope"),
                                 { "env amount", "filter eg", "envelope" } });

            if (known (rt.barSweepOct) && known (yt.barSweepOct) && std::abs (rt.barSweepOct - yt.barSweepOct) >= 0.3)
                out.push_back ({ 0.8, "filter over the part", juce::String (rt.barSweepOct, 1) + " oct", juce::String (yt.barSweepOct, 1) + " oct",
                                 "automate the cutoff across the bars (automation)", { "cutoff" } });

            if (known (rt.correlation) && known (yt.correlation) && std::abs (rt.correlation - yt.correlation) >= 0.3)
                out.push_back ({ std::abs (rt.correlation - yt.correlation) * 2.5, "stereo width", "correlation " + f1 (rt.correlation), "correlation " + f1 (yt.correlation),
                                 rt.correlation < yt.correlation ? juce::String::fromUTF8 ("wider: unison detune with stereo spread, stereo chorus — or two takes panned") : juce::String ("narrower: less unison/chorus, toward mono"),
                                 { "unison", "detune", "width", "spread", "chorus" } });

            if (known (rt.widthWobbleDb) && known (yt.widthWobbleDb) && rt.widthWobbleDb - yt.widthWobbleDb >= 1.5)
                out.push_back ({ 0.7, "chorus", juce::String::fromUTF8 ("width moves ±") + juce::String (rt.widthWobbleDb, 1) + " dB", juce::String (yt.widthWobbleDb, 1) + " dB",
                                 "add chorus/ensemble", { "chorus" } });

            // Detune: width of the partials (cents) instead of level beating
            // (2026-10-27)
            if (known (rt.detuneCents) && known (yt.detuneCents) && std::abs (rt.detuneCents - yt.detuneCents) >= 5.0
                && juce::jmax (rt.detuneCents, yt.detuneCents) >= 8.0)
                out.push_back ({ 0.6, "detune", juce::String::fromUTF8 ("partials ±") + juce::String (juce::roundToInt (rt.detuneCents)) + " cents",
                                 juce::String::fromUTF8 ("±") + juce::String (juce::roundToInt (yt.detuneCents)) + " cents",
                                 rt.detuneCents > yt.detuneCents ? juce::String ("detune oscillators / unison voices (or add chorus)")
                                                                 : juce::String ("less detune / fewer unison voices or chorus"),
                                 { "detune", "unison", "chorus" } });

            if (known (rt.tailSec) != known (yt.tailSec) || (known (rt.tailSec) && known (yt.tailSec) && std::abs (rt.tailSec - yt.tailSec) >= 0.5))
                if (known (rt.tailSec) && (! known (yt.tailSec) || rt.tailSec > yt.tailSec))
                    out.push_back ({ 0.6, "tail", juce::String (rt.tailSec, 1) + " s", known (yt.tailSec) ? juce::String (yt.tailSec, 1) + " s" : juce::String ("none"),
                                     "more reverb or a longer release", { "reverb", "release" } });

            // Reverb: decay and level of the tail; width of the tail (stereo reverb)
            if (known (rt.rt60Sec) && known (yt.rt60Sec) && std::abs (rt.rt60Sec - yt.rt60Sec) >= juce::jmax (0.3, 0.3 * rt.rt60Sec))
                out.push_back ({ 0.6, "reverb time", "RT60 " + juce::String (rt.rt60Sec, 1) + " s", "RT60 " + juce::String (yt.rt60Sec, 1) + " s",
                                 rt.rt60Sec > yt.rt60Sec ? juce::String ("longer reverb (room size/decay) or release") : juce::String ("shorter reverb or release"),
                                 { "decay", "size", "room", "release" } });

            if (known (rt.tailDb) && known (yt.tailDb) && std::abs (rt.tailDb - yt.tailDb) >= 6.0)
                out.push_back ({ 0.6, "reverb level", "tail " + juce::String (rt.tailDb, 1) + " dB", juce::String (yt.tailDb, 1) + " dB",
                                 rt.tailDb > yt.tailDb ? juce::String ("more reverb (wet) or a longer release") : juce::String ("less reverb (wet)"),
                                 { "wet", "mix", "reverb", "release" } });

            // Without a measurable tail on your own side (dry) it counts as
            // not wider than the note
            if (known (rt.tailCorrelation) && known (rt.noteCorrelation)
                && (rt.noteCorrelation - rt.tailCorrelation)
                       - (known (yt.tailCorrelation) && known (yt.noteCorrelation) ? yt.noteCorrelation - yt.tailCorrelation : 0.0) >= 0.3)
                out.push_back ({ 0.5, "reverb width", "tail correlation " + f1 (rt.tailCorrelation) + " (notes " + f1 (rt.noteCorrelation) + ")",
                                 known (yt.tailCorrelation) ? f1 (yt.tailCorrelation) + " (notes " + f1 (yt.noteCorrelation) + ")" : juce::String ("no tail"),
                                 "a stereo reverb (the tail spreads wider than the dry notes)", { "reverb", "width" } });

            // Delay: distance and feedback
            if (known (rt.echoMs) && ! known (yt.echoMs))
                out.push_back ({ 0.8, "delay", juce::String ((int) rt.echoMs) + " ms, " + juce::String (rt.echoFeedbackDb, 1) + " dB per repeat", "none",
                                 "add a delay (time " + juce::String ((int) rt.echoMs) + " ms)", { "delay", "time", "feedback" } });
            else if (! known (rt.echoMs) && known (yt.echoMs))
                out.push_back ({ 0.6, "delay", "none", juce::String ((int) yt.echoMs) + " ms", "remove the delay (or less feedback/wet)", { "delay", "wet" } });
            else if (known (rt.echoMs) && known (yt.echoMs))
            {
                if (std::abs (rt.echoMs - yt.echoMs) >= juce::jmax (15.0, 0.1 * rt.echoMs))
                    out.push_back ({ 0.7, "delay time", juce::String ((int) rt.echoMs) + " ms", juce::String ((int) yt.echoMs) + " ms",
                                     "set the delay time to " + juce::String ((int) rt.echoMs) + " ms", { "time", "delay" } });

                if (std::abs (rt.echoFeedbackDb - yt.echoFeedbackDb) >= 3.0)
                    out.push_back ({ 0.5, "delay feedback", juce::String (rt.echoFeedbackDb, 1) + " dB per repeat", juce::String (yt.echoFeedbackDb, 1) + " dB",
                                     rt.echoFeedbackDb > yt.echoFeedbackDb ? juce::String ("more feedback (repeats fade slower)") : juce::String ("less feedback"),
                                     { "feedback" } });
            }

            // Class only with a clear margin: both sides see their top
            // clearly ahead of the top of the other (CLAP values lie close,
            // a narrow change already flips between two renders)
            if (r.classScores.size() == (size_t) classLabels().size() && y.classScores.size() == r.classScores.size())
            {
                auto top = [] (const std::vector<float>& v) { return (size_t) (std::max_element (v.begin(), v.end()) - v.begin()); };
                const auto rt0 = top (r.classScores), yt0 = top (y.classScores);

                // Roughness and attack weigh more than the label (field test
                // 1l: "string ensemble" led to clean strings, the
                // reference was rough like a synth with drive)
                const auto cls = classLabels()[(int) rt0];
                const auto fix = traits.isEmpty()
                    ? juce::String ("findPresets {like: reference} for the class")
                    : "sounds like " + cls + ", but is " + traits.joinIntoString (" and ") + " than yours"
                          + juce::String::fromUTF8 (" — findPresets {like} follows the label, not that: try a variant with ")
                          + tries.joinIntoString (" and ") + ", then compare again";

                if (rt0 != yt0 && y.classScores[yt0] - y.classScores[rt0] >= 0.02f && r.classScores[rt0] - r.classScores[yt0] >= 0.02f)
                    out.push_back ({ 0.5, "instrument (CLAP)", cls + " " + juce::String (r.classScores[rt0], 2),
                                     classLabels()[(int) yt0] + " " + juce::String (y.classScores[yt0], 2), fix, {} });
            }

            return out;
        }
    }

    juce::var opCompareVoice (DawdContext& ctx, const juce::var& cmd)
    {
        auto refSpec = cmd.getProperty ("reference", {});

        if (! refSpec.isObject() || ! (refSpec.hasProperty ("file") || refSpec.hasProperty ("track")))
            return resultObj (false, { { "error", juce::String::fromUTF8 ("reference needs {file, start?, end?, bpm?, firstDownbeat?} or a track of the project {track, section? | start?/end?}") } });

        const bool withTimbre = (bool) cmd.getProperty ("timbre", true);
        VoiceData r, y;

        // Own side: the command itself (file or mix/track/section),
        // without the fields of the reference
        auto own = cmd.clone();

        for (auto key : { "reference", "timbre", "limit", "detail" })
            own.getDynamicObject()->removeProperty (key);

        refSpec = refSpec.clone();
        juce::StringArray gridHints;
        shareGrid (ctx, own, refSpec, gridHints);

        // Pitch range above applies to both sides (2026-10-24,
        // V2; field test 1h: comparison per register); one in reference
        // applies only there and takes precedence
        auto ranged = [] (const juce::var& v) { return v.hasProperty ("minPitch") || v.hasProperty ("maxPitch"); };
        const bool referenceOnly = ranged (refSpec) && ! ranged (own);

        for (auto key : { "minPitch", "maxPitch" })
            if (own.hasProperty (key) && ! refSpec.hasProperty (key))
                refSpec.getDynamicObject()->setProperty (key, own.getProperty (key, {}));

        // External instrument in the mix: second render, spread as a hint
        // (2026-10-27, A; 2026-10-26)
        y.src.wantSpread = r.src.wantSpread = true;

        if (auto e = analyse (ctx, own, y, withTimbre); e.isNotEmpty())
            return resultObj (false, { { "error", "yours: " + e } });

        // Reference file without end: as long as your own side (like compareReference)
        auto ref = refSpec.clone();

        if (ref.hasProperty ("file") && ! ref.hasProperty ("end"))
        {
            const double from = (double) ref.getProperty ("start", 0.0);
            std::unique_ptr<juce::AudioFormatReader> reader (
                ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (juce::File (ref.getProperty ("file", {}).toString())));

            if (reader != nullptr)
                ref.getDynamicObject()->setProperty ("end", juce::jmin ((double) reader->lengthInSamples / reader->sampleRate, from + (y.src.end - y.src.start)));
        }

        if (auto e = analyse (ctx, ref, r, withTimbre); e.isNotEmpty())
            return resultObj (false, { { "error", "reference: " + e } });

        if (y.v.notes.empty())
            return resultObj (false, { { "error", juce::String::fromUTF8 ("your side is silent in this range — no notes to compare (analyze {track} shows the level)") } });

        auto devs = compare (r, y);
        std::sort (devs.begin(), devs.end(), [] (auto& a, auto& b) { return a.weight > b.weight; });
        const int limit = juce::jlimit (1, 20, (int) cmd.getProperty ("limit", 8));
        juce::Array<juce::var> list;

        for (auto& dv : devs)
        {
            if (list.size() >= limit)
                break;

            auto o = new juce::DynamicObject();
            o->setProperty ("what", dv.what);

            if (dv.ref.isNotEmpty())
            {
                o->setProperty ("ref", dv.ref);
                o->setProperty ("yours", dv.yours);
            }

            o->setProperty ("fix", dv.fix);

            auto ps = paramsFor (ctx, y.plugin, dv.keys);

            // Glide only with a control for the glide time; its name
            // and unit in fix (4OSC: "Legato" is the glide time)
            if (dv.what == "glide" && y.plugin.isNotEmpty() && findModuleTrack (*ctx.edit, y.plugin) != nullptr)
            {
                const auto times = glideTimeParams (ctx, y.plugin);
                const bool add = dv.keys.contains ("legato");

                if (times.isEmpty())
                {
                    ps.clear();

                    if (add)
                        o->setProperty ("fix", dv.fix + juce::String::fromUTF8 (" — this instrument has no glide-time knob: pitch bends into the notes (setControllers) or an instrument with portamento"));
                }
                else
                {
                    for (int i = times.size(); --i >= 0;)
                    {
                        ps.removeString (times[i]);
                        ps.insert (0, times[i]);
                    }

                    o->setProperty ("fix", dv.fix + juce::String::fromUTF8 (" — glide time here: ") + times.joinIntoString (", ")
                                    + (add ? juce::String::fromUTF8 (" (ms); the mode must let notes glide (mono/legato)") : juce::String::fromUTF8 (" to 0")));
                }
            }

            if (! ps.isEmpty())
                o->setProperty ("params", juce::var (ps));

            list.add (juce::var (o));
        }

        auto side = [&] (const VoiceData& d)
        {
            auto s = voiceSummary (d);
            describeAnalysisSource (*s.getDynamicObject(), d.src);

            if (d.v.hasGrid)
                s.getDynamicObject()->setProperty ("gridFrom", d.gridFrom);

            if (! d.classes.isEmpty())
                s.getDynamicObject()->setProperty ("soundsLike", d.classes[0]);

            if (d.plugin.isNotEmpty())
                s.getDynamicObject()->setProperty ("instrument", d.plugin);

            return s;
        };

        auto res = resultObj (true, { { "reference", side (r) }, { "yours", side (y) }, { "deviations", list } });

        // Range only in reference: compares one register with everything
        if (referenceOnly)
            res.getDynamicObject()->setProperty ("note", juce::String::fromUTF8 ("minPitch/maxPitch inside reference narrow only the reference — put them at the top level to narrow both sides to one register"));

        // Clipping (2026-10-25): a 16/24-bit render clips above 0 dBFS,
        // the distortion brings ghost notes below and above the notes,
        // onsets and noise — against its own render
        // compareVoice reported register, voices and rhythm. Only a hint: the
        // deviations are in the audio.
        juce::StringArray hints (gridHints);

        for (auto* d : { &r, &y })
        {
            const juce::String who = d == &r ? "reference" : "yours";

            if (d->src.clipRuns >= 3)
                hints.add (who + " clips: " + juce::String (d->src.clipRuns)
                           + juce::String::fromUTF8 (" flat peaks at 0 dBFS — clipping adds tones below and above the notes, onsets and noise; register, voicing, rhythm, overtones and presence can come from it. Compare unclipped audio (lower the level before rendering, or render with bitDepth 32)"));
            else if (d->src.file.isEmpty() && d->src.peak > 1.0f)
                hints.add (who + " peaks at +" + juce::String (juce::Decibels::gainToDecibels (d->src.peak), 1)
                           + juce::String::fromUTF8 (" dBFS — measured unclipped (float), but a 16/24-bit render clips there: lower the level before you render it as a reference"));
        }

        for (auto* d : { &r, &y })
            if (auto h = spreadHint (d->src, d == &r ? "reference" : "yours"); h.isNotEmpty())
                hints.add (h);

        if (devs.empty())
            hints.add (juce::String::fromUTF8 ("no clear deviation in articulation, pitch, voicing, rhythm or sound"));

        if (! hints.isEmpty())
            res.getDynamicObject()->setProperty ("hints", hintVar (hints));

        if (! devs.empty() && (bool) cmd.getProperty ("detail", false))
        {
            res.getDynamicObject()->setProperty ("referenceBars", barsVar (r, 16));
            res.getDynamicObject()->setProperty ("yourBars", barsVar (y, 16));
        }

        return res;
    }
}

namespace dawd
{
    // All tracks against their stems in one call (field test 1d: per round
    // three calls with path, offsets, BPM and downbeat): pairs [{track, file,
    // drums?}], shared reference fields in reference {start?, end?, bpm?,
    // firstDownbeat?}, own side like compareVoice (section, start/end).
    // Per track the most important deviations (limit, default 3) and the level
    // of both sides. Drum stems ("drums" in the file name or drums: true)
    // go through compareDrums (field tests 1f-1k: read as a bass line).
    juce::var opCompareStems (DawdContext& ctx, const juce::var& cmd)
    {
        auto* pairs = cmd.getProperty ("pairs", {}).getArray();

        if (pairs == nullptr || pairs->isEmpty())
            return resultObj (false, { { "error", "need pairs: [{track, file}]" } });

        auto shared = cmd.getProperty ("reference", {});
        const bool sharedGrid = shared.isObject() && (shared.hasProperty ("bpm") || shared.hasProperty ("firstDownbeat"));
        std::vector<juce::var> rows ((size_t) pairs->size());
        juce::StringArray detected;

        auto isDrums = [] (const juce::var& pr)
        {
            return pr.hasProperty ("drums") ? (bool) pr.getProperty ("drums", false)
                                            : juce::File (pr.getProperty ("file", {}).toString()).getFileNameWithoutExtension().containsIgnoreCase ("drum");
        };

        // Without a reference grid, the grid of the drum pair applies to all pairs
        // (2026-10-24, D1; field tests 1i/1l: each stem estimated
        // its own, patterns paired shifted by bars) — the first
        // drum pair therefore runs first
        int drumPair = -1;

        if (! sharedGrid)
            for (int i = 0; i < pairs->size() && drumPair < 0; ++i)
                if (isDrums (pairs->getReference (i)))
                    drumPair = i;

        std::vector<int> order;

        if (drumPair >= 0)
            order.push_back (drumPair);

        for (int i = 0; i < pairs->size(); ++i)
            if (i != drumPair)
                order.push_back (i);

        juce::var grid;   // {file, start, bpm, firstDownbeat, beatsPerBar, gridFrom} of the drum pair
        int adopted = 0;

        for (auto i : order)
        {
            auto& pr = pairs->getReference (i);

            if (! pr.hasProperty ("track") || ! pr.hasProperty ("file"))
                return resultObj (false, { { "error", "each pair needs track and file" } });

            auto ref = shared.isObject() ? shared.clone() : juce::var (new juce::DynamicObject());
            auto* ro = ref.getDynamicObject();
            ro->setProperty ("file", pr.getProperty ("file", {}));

            // Own window per pair (field test 1l: full-song stems and
            // layer files from 0 in one call). A shared
            // firstDownbeat keeps its distance to start.
            if (pr.hasProperty ("start") && ! pr.hasProperty ("firstDownbeat") && ro->hasProperty ("firstDownbeat"))
                ro->setProperty ("firstDownbeat", (double) ro->getProperty ("firstDownbeat") - (double) ro->getProperty ("start")
                                                     + (double) pr.getProperty ("start", 0.0));

            for (auto key : { "start", "end", "bpm", "firstDownbeat", "beatsPerBar" })
                if (pr.hasProperty (key))
                    ro->setProperty (key, pr.getProperty (key, {}));

            // Grid of the drums, the downbeat at the same distance to start
            if (grid.isObject() && ! ro->hasProperty ("bpm") && ! ro->hasProperty ("firstDownbeat"))
            {
                ro->setProperty ("bpm", grid.getProperty ("bpm", {}));
                ro->setProperty ("beatsPerBar", grid.getProperty ("beatsPerBar", {}));
                ro->setProperty ("firstDownbeat", (double) ref.getProperty ("start", 0.0)
                                                     + (double) grid.getProperty ("firstDownbeat", 0.0) - (double) grid.getProperty ("start", 0.0));
                ++adopted;
            }

            // Resolve the track name here: the direct call does not go through
            // executeOp (field test 1e: "Bass" was read as 0, all
            // pairs measured the same track)
            auto track = pr.getProperty ("track", {});

            if (track.isString() && ! track.toString().containsOnly ("-0123456789"))
            {
                const int idx = ctx.edit != nullptr ? trackIndexFor (*ctx.edit, track.toString()) : -1;

                if (idx < 0)
                    return resultObj (false, { { "error", "no such track: " + track.toString() } });

                track = idx;
            }

            auto one = cmd.clone();
            auto* o = one.getDynamicObject();
            o->removeProperty ("pairs");
            o->setProperty ("reference", ref);
            o->setProperty ("track", track);

            if (! cmd.hasProperty ("limit"))
                o->setProperty ("limit", 3);

            const bool drums = isDrums (pr);

            if (drums)
            {
                o->removeProperty ("timbre");
                o->removeProperty ("detail");
            }

            auto r = drums ? opCompareDrums (ctx, one) : opCompareVoice (ctx, one);
            auto row = new juce::DynamicObject();
            row->setProperty ("track", pr.getProperty ("track", {}));
            row->setProperty ("file", pr.getProperty ("file", {}));

            if (! (bool) r.getProperty ("ok", false))
                row->setProperty ("error", r.getProperty ("error", {}));
            else
            {
                auto ys = r.getProperty ("yours", {}), rs = r.getProperty ("reference", {});
                row->setProperty ("compared", drums ? "drums" : "voice");

                if (! drums)
                {
                    row->setProperty ("yours", ys.getProperty ("role", {}));
                    row->setProperty ("reference", rs.getProperty ("role", {}));
                }

                if (ys.hasProperty ("rmsDb") && rs.hasProperty ("rmsDb"))
                {
                    const double yd = ys.getProperty ("rmsDb", 0.0), rd = rs.getProperty ("rmsDb", 0.0);
                    auto lv = new juce::DynamicObject();
                    lv->setProperty ("reference", rd);
                    lv->setProperty ("yours", yd);
                    lv->setProperty ("diff", std::round ((yd - rd) * 10.0) / 10.0);
                    row->setProperty ("levelDb", juce::var (lv));
                }

                row->setProperty ("deviations", r.getProperty ("deviations", {}));

                if (ys.hasProperty ("renderSpread"))
                    row->setProperty ("renderSpread", ys.getProperty ("renderSpread", {}));

                // Hints of the comparison per pair (2026-10-25): "reference
                // clips …" / "yours peaks at …" apply to the sides of this
                // pair and explain its deviations
                if (r.hasProperty ("hints"))
                    row->setProperty ("hints", r.getProperty ("hints", {}));

                if (i == drumPair && rs.hasProperty ("bpm"))
                    grid = juce::var (resultObj (true, { { "file", pr.getProperty ("file", {}) }, { "start", rs.getProperty ("start", 0.0) },
                                                         { "bpm", rs.getProperty ("bpm", {}) }, { "firstDownbeat", rs.getProperty ("firstDownbeat", {}) },
                                                         { "beatsPerBar", rs.getProperty ("beatsPerBar", 4) }, { "gridFrom", rs.getProperty ("gridFrom", {}) } }));

                if (rs.getProperty ("gridFrom", {}).toString() == "detected")
                    detected.add (juce::File (pr.getProperty ("file", {}).toString()).getFileName());
            }

            rows[(size_t) i] = juce::var (row);
        }

        juce::Array<juce::var> out;

        for (auto& row : rows)
            out.add (row);

        auto res = resultObj (true, { { "tracks", out } });
        juce::StringArray hints;

        if (adopted > 0)
        {
            const auto drumsFile = juce::File (grid.getProperty ("file", {}).toString()).getFileName();
            auto g = grid.clone();
            g.getDynamicObject()->removeProperty ("ok");
            g.getDynamicObject()->removeProperty ("start");
            g.getDynamicObject()->setProperty ("from", "drums");
            res.getDynamicObject()->setProperty ("grid", g);
            detected.removeString (drumsFile);
            hints.add ("bar grid of the drums pair (" + drumsFile + ", " + grid.getProperty ("gridFrom", {}).toString() + ": "
                       + grid.getProperty ("bpm", {}).toString() + " BPM, firstDownbeat " + grid.getProperty ("firstDownbeat", {}).toString()
                       + juce::String::fromUTF8 (") used for all pairs — if bar 1 is off, pass reference {bpm, firstDownbeat} from detectTempo of the full mix"));
        }

        // Without a grid each reference estimates its own (field test 1i: compared
        // shifted by two bars, without a warning)
        if (! detected.isEmpty())
            hints.add ("bar grid of the reference detected per stem (" + detected.joinIntoString (", ")
                       + juce::String::fromUTF8 (") — patterns can pair up shifted by beats or bars: pass reference {bpm, firstDownbeat} from detectTempo of the drums stem or the full mix"));

        if (! hints.isEmpty())
            res.getDynamicObject()->setProperty ("hints", hintVar (hints));

        return res;
    }

    namespace
    {
        // Onsets (>= 40 ms apart) in seconds from the downbeat
        std::vector<double> onsetTimes (const VoiceData& d, double firstDownbeat)
        {
            std::vector<double> out;
            double last = -1.0e9;

            for (auto& n : d.v.notes)
                if (n.start - last >= 0.04)
                    out.push_back (n.start - firstDownbeat), last = n.start;

            return out;
        }

        // Share of shared onsets (per reference onset one of your own
        // within 40 ms), own side placed shift seconds earlier
        // — rounded to 16ths, an onset near the boundary already flipped
        // into the neighbouring slot at 5 ms offset
        double onsetMatch (const std::vector<double>& r, const std::vector<double>& y, double shift)
        {
            if (r.empty() || y.empty())
                return 0.0;

            int hits = 0;

            for (double t : r)
            {
                auto it = std::lower_bound (y.begin(), y.end(), t + shift - 0.04);
                hits += it != y.end() && *it <= t + shift + 0.04 ? 1 : 0;
            }

            return (double) hits / (double) juce::jmax (r.size(), y.size());
        }
    }

    // Cross-check: your own export and the reference section go through
    // the same separation (six stems, with exposed the guided separation with the
    // sounds of the exposed passage of the original) and are compared layer by layer
    // — notes/attacks, rhythm (shared onsets, best
    // shift), sound and level share of the whole. Separation artefacts hit
    // both sides equally; if a layer sounds different after separation,
    // the approach for this part was wrong (2026-10-19).
    // Runs as a job (jobStatus) like describeLayers.
    static juce::var separatedNow (DawdContext& ctx, const juce::var& cmd, const Progress& progress)
    {
        const auto ref = cmd.getProperty ("reference", {});
        const double refStart = ref.getProperty ("start", 0.0);
        const double bpm = ref.getProperty ("bpm", 120.0);
        const double refFd = (double) ref.getProperty ("firstDownbeat", refStart) - refStart;            // relative to the section
        const double yourFd = cmd.hasProperty ("firstDownbeat") ? (double) cmd.getProperty ("firstDownbeat", 0.0)
                                                                 : refFd;                                   // Export starts at the section
        // 1. reference: layers (with exposed separated guided)
        auto layersRes = layersNow (ctx, ref, part (progress, 0.0, 0.5));

        if (! (bool) layersRes.getProperty ("ok", false))
        {
            const auto e = layersRes.getProperty ("error", {}).toString();
            return resultObj (false, { { "error", e == "cancelled" ? e : "reference: " + e } });
        }

        const auto refDir = juce::File (layersRes.getProperty ("dir", {}).toString());
        const auto split = layersRes.getProperty ("split", {});
        juce::StringArray names;
        std::map<juce::String, juce::String> refFiles;

        if (split.isObject())
            for (auto& l : *split.getProperty ("layers", {}).getArray())
                names.add (l["stem"].toString()), refFiles[l["stem"].toString()] = l["file"].toString();
        else
            for (auto& l : *layersRes.getProperty ("layers", {}).getArray())
                names.add (l["stem"].toString()), refFiles[l["stem"].toString()] = l["file"].toString();

        for (auto n : { "bass", "drums" })
            names.add (n), refFiles[n] = refDir.getChildFile (juce::String (n) + ".wav").getFullPathName();

        // 2. export: the same separation
        auto expCmd = cmd.clone();
        expCmd.getDynamicObject()->removeProperty ("reference");
        juce::File expDir;
        bool expCached = false;

        if (auto e = fileStemsNow (ctx, expCmd, expDir, expCached, part (progress, 0.5, 0.9)); e.isNotEmpty())
            return resultObj (false, { { "error", e == "cancelled" ? e : "your file: " + e } });

        std::map<juce::String, juce::String> yourFiles;

        for (auto n : { "bass", "drums" })
            yourFiles[n] = expDir.getChildFile (juce::String (n) + ".wav").getFullPathName();

        if (split.isObject())
        {
            // separate with the sounds of the exposed passage of the ORIGINAL
            const auto exposed = layersRes.getProperty ("exposed", {});
            std::vector<guided::Stereo> sources;
            juce::StringArray exStems;

            for (auto& l : *exposed.getProperty ("layers", {}).getArray())
            {
                guided::Stereo x;

                if (! loadStereo (ctx, juce::File (l["file"].toString()), x))
                    return resultObj (false, { { "error", "cannot read " + l["file"].toString() } });

                sources.push_back (std::move (x));
                exStems.add (l["stem"].toString());
            }

            guided::Stereo target;

            for (auto& l : *layersRes.getProperty ("layers", {}).getArray())
            {
                guided::Stereo x;

                if (! loadStereo (ctx, expDir.getChildFile (l["stem"].toString() + ".wav"), x))
                    continue;

                if (target[0].empty())
                    target = x;
                else
                    for (int c = 0; c < 2; ++c)
                        for (size_t i = 0; i < juce::jmin (target[(size_t) c].size(), x[(size_t) c].size()); ++i)
                            target[(size_t) c][i] += x[(size_t) c][i];
            }

            std::vector<guided::Stereo> parts;

            if (auto e = guided::split (sources, target, separation::sampleRate, parts); e.isNotEmpty())
                return resultObj (false, { { "error", "split of your file: " + e } });

            const auto splitDir = expDir.getChildFile ("split like reference");
            splitDir.createDirectory();

            for (size_t i = 0; i < parts.size(); ++i)
            {
                const auto n = i < (size_t) exStems.size() ? exStems[(int) i] : juce::String ("rest");
                const auto f = splitDir.getChildFile ("split-" + n + ".wav");

                if (! saveStereo (f, parts[i], separation::sampleRate))
                    return resultObj (false, { { "error", "cannot write " + f.getFullPathName() } });

                yourFiles[n] = f.getFullPathName();
            }
        }
        else
            for (auto& n : names)
                if (! yourFiles.count (n))
                    yourFiles[n] = expDir.getChildFile (n + ".wav").getFullPathName();

        // Level share of the whole (all six stems of the side)
        auto totalDb = [&] (const juce::File& dir)
        {
            double sq = 0.0;

            for (auto* n : separation::stemNamesSong)
            {
                guided::Stereo x;

                if (loadStereo (ctx, dir.getChildFile (juce::String (n) + ".wav"), x))
                    sq += std::pow (10.0, rmsDb (x) / 10.0);
            }

            return 10.0 * std::log10 (sq + 1.0e-12);
        };

        const double refTotal = totalDb (refDir), yourTotal = totalDb (expDir);
        juce::Array<juce::var> pairs;
        juce::StringArray worst;

        for (auto& n : names)
        {
            if (! progress (0.9 + 0.1 * names.indexOf (n) / names.size()))
                return resultObj (false, { { "error", "cancelled" } });

            // A silent stem has no file
            guided::Stereo rx, yx;
            const bool haveR = loadStereo (ctx, juce::File (refFiles[n]), rx), haveY = loadStereo (ctx, juce::File (yourFiles[n]), yx);

            const double rLevel = rmsDb (rx) - refTotal, yLevel = rmsDb (yx) - yourTotal;
            auto o = new juce::DynamicObject();
            o->setProperty ("name", n);
            o->setProperty ("referenceFile", refFiles[n]);
            o->setProperty ("yourFile", yourFiles[n]);
            o->setProperty ("levelDb", juce::var (resultObj (true, { { "reference", haveR ? num (rLevel, 0.1) : juce::var() }, { "yours", haveY ? num (yLevel, 0.1) : juce::var() } })));
            juce::StringArray issues;

            if (std::abs (yLevel - rLevel) >= 3.0)
                issues.add (juce::String (yLevel > rLevel ? "too loud" : "too quiet") + " by " + juce::String (std::abs (yLevel - rLevel), 1) + " dB in the mix");

            if (rLevel < -40.0 && yLevel < -40.0)
            {
                o->setProperty ("verdict", "silent on both sides");
                pairs.add (juce::var (o));
                continue;
            }

            if (! haveR || ! haveY)
            {
                const juce::String only (haveR ? "silent in your file" : "only in your file, silent in the reference");
                o->setProperty ("verdict", "differs: " + only);
                worst.add (n + ": " + only);
                pairs.add (juce::var (o));
                continue;
            }

            juce::Array<juce::var> devList;

            if (n == "drums")
            {
                auto dc = new juce::DynamicObject();
                dc->setProperty ("reference", juce::var (resultObj (true, { { "file", refFiles[n] }, { "bpm", bpm }, { "firstDownbeat", refFd } })));
                dc->setProperty ("file", yourFiles[n]);
                dc->setProperty ("bpm", bpm);
                dc->setProperty ("firstDownbeat", yourFd);
                dc->setProperty ("limit", 4);
                auto dr = opCompareDrums (ctx, juce::var (dc));

                // Patterns in compareDrums already fluctuate at 5 ms offset
                // (calibration 2026-10-19): only sound and level go into the verdict
                if (auto* dl = dr.getProperty ("deviations", {}).getArray())
                    for (auto& d : *dl)
                    {
                        devList.add (d);
                        const auto w = d["what"].toString();

                        if (! w.contains ("pattern") && ! w.contains ("timing") && w != "open hat")
                            issues.add (w);
                    }
            }
            else
            {
                auto spec = [&] (const juce::String& f, double fd)
                {
                    return juce::var (resultObj (true, { { "file", f }, { "bpm", bpm }, { "firstDownbeat", fd } }));
                };

                VoiceData r, y;

                if (auto e = analyse (ctx, spec (refFiles[n], refFd), r, true); e.isNotEmpty())
                    return resultObj (false, { { "error", e } });

                if (auto e = analyse (ctx, spec (yourFiles[n], yourFd), y, true); e.isNotEmpty())
                    return resultObj (false, { { "error", e } });

                // Rhythm: shared onsets, best shift
                const auto ro = onsetTimes (r, refFd), yo = onsetTimes (y, yourFd);
                const double six = 15.0 / juce::jmax (1.0, bpm);
                const double m0 = onsetMatch (ro, yo, 0.0);
                int bestShift = 0;
                double best = m0;

                for (int sh = -2; sh <= 2; ++sh)
                    if (onsetMatch (ro, yo, sh * six) > best + 0.1)
                        best = onsetMatch (ro, yo, sh * six), bestShift = sh;

                auto oo = new juce::DynamicObject();
                oo->setProperty ("reference", (int) ro.size());
                oo->setProperty ("yours", (int) yo.size());
                oo->setProperty ("match", num (m0));
                oo->setProperty ("bestShift16", bestShift);
                oo->setProperty ("bestMatch", num (best));
                o->setProperty ("onsets", juce::var (oo));

                if (bestShift != 0)
                    issues.add ("onsets " + juce::String (std::abs (bestShift)) + " 16th(s) " + (bestShift > 0 ? "late" : "early") + " (match " + juce::String (m0, 2) + " -> " + juce::String (best, 2) + " shifted)");
                else if (m0 < 0.5 && ! ro.empty())
                    issues.add ("rhythm: only " + juce::String (juce::roundToInt (m0 * 100)) + "% of the onsets line up");

                auto devs = compare (r, y);
                std::sort (devs.begin(), devs.end(), [] (auto& a, auto& b) { return a.weight > b.weight; });

                for (size_t i = 0; i < devs.size() && i < 5; ++i)
                {
                    devList.add (juce::var (resultObj (true, { { "what", devs[i].what }, { "ref", devs[i].ref }, { "yours", devs[i].yours }, { "fix", devs[i].fix } })));

                    // If the onsets match within the measurement scatter
                    // (calibration: same audio shifted 5 ms 0.6-0.8),
                    // rhythm messages from compareVoice do not count
                    const bool rhythmic = devs[i].what.contains ("onset") || devs[i].what.contains ("hits") || devs[i].what == "rhythm";

                    if (devs[i].weight >= 1.0 && ! (rhythmic && m0 >= 0.6))
                        issues.add (devs[i].what);
                }
            }

            o->setProperty ("deviations", devList);
            o->setProperty ("verdict", issues.isEmpty() ? juce::String ("matches") : "differs: " + issues.joinIntoString ("; "));

            if (! issues.isEmpty())
                worst.add (n + ": " + issues.joinIntoString ("; "));

            pairs.add (juce::var (o));
        }

        juce::StringArray h;
        h.add (worst.isEmpty() ? juce::String::fromUTF8 ("all layers match after the same separation")
                               : juce::String::fromUTF8 ("after the same separation these layers differ — work on the first one, then run compareSeparated again: ") + worst.joinIntoString (" | "));
        h.add (juce::String::fromUTF8 ("both sides went through the same separation, so bleed and smearing hit both alike: a layer that differs here sounds different in the mix; your firstDownbeat defaults to the reference's (your export starts where the part starts)"));
        return resultObj (true, { { "file", cmd.getProperty ("file", {}) }, { "split", split.isObject() }, { "pairs", pairs }, { "hints", hintVar (h) } });
    }

    juce::var opCompareSeparated (DawdContext& ctx, const juce::var& cmd)
    {
        const auto ref = cmd.getProperty ("reference", {});

        if (! cmd.hasProperty ("file") || ! ref.isObject() || ! ref.hasProperty ("file") || ! ref.hasProperty ("start") || ! ref.hasProperty ("end"))
            return resultObj (false, { { "error", juce::String::fromUTF8 ("need file (your export) and reference {file, start, end, bpm?, firstDownbeat?, exposed?}") } });

        if (! ref.hasProperty ("bpm"))
            return resultObj (false, { { "error", juce::String::fromUTF8 ("need reference.bpm (and firstDownbeat) — the rhythm is compared on the 16th grid") } });

        if (auto e = layersError (ctx, ref); e.isNotEmpty())
            return resultObj (false, { { "error", "reference: " + e } });

        if (auto e = fileStemsError (ctx, cmd); e.isNotEmpty())
            return resultObj (false, { { "error", "your file: " + e } });

        return startLayerJob (ctx, "compareSeparated", [&ctx, cmd = cmd.clone()] (const Progress& p) { return separatedNow (ctx, cmd, p); });
    }
}

// Measurement for matchSound/tuneSound (ops/SoundMatch.cpp, header SoundMatch.h)
namespace dawd
{
    namespace
    {
        // High-pass like in analyse (minPitch): two semitones below, 4th order
        void highPass (std::vector<std::vector<float>>& stereo, double hz)
        {
            for (auto& ch : stereo)
                for (int pass = 0; pass < 2; ++pass)
                {
                    juce::IIRFilter hp;
                    hp.setCoefficients (juce::IIRCoefficients::makeHighPass (AnalysisSource::stereoRate, hz));
                    hp.processSamples (ch.data(), (int) ch.size());
                }
        }
    }

    juce::String measureSoundReference (DawdContext& ctx, const juce::var& spec, MeasuredSound& out)
    {
        VoiceData d;

        if (auto e = analyse (ctx, spec, d, true, false, &out.clap); e.isNotEmpty())
            return e;

        if (d.highPassHz > 0.0)
            highPass (d.src.stereo, d.highPassHz);

        out.src = std::move (d.src);
        out.v = std::move (d.v);
        out.tb = d.tb;
        out.classes = d.classes;
        out.bpm = d.bpm;
        out.gridFrom = d.gridFrom;
        return {};
    }

    std::vector<float> hitVector (const std::vector<std::vector<float>>& stereo, const std::vector<voice::Note>& notes, double hitSec,
                                  juce::StringArray& classes)
    {
        const double rate = AnalysisSource::stereoRate;
        const auto len = (size_t) (hitSec * rate), fade = juce::jmin (len / 4, (size_t) (0.005 * rate));
        std::vector<double> starts;

        for (auto& n : notes)
            starts.push_back (n.start);

        std::sort (starts.begin(), starts.end());
        std::vector<std::vector<float>> hits (stereo.size());
        double last = -1.0;

        for (auto t : starts)
        {
            const auto from = (size_t) (juce::jmax (0.0, t) * rate);

            // simultaneous notes are one hit; a hit cut off by the end does not count
            if (t - last <= 0.03 || stereo.empty() || from + len > stereo[0].size())
                continue;

            last = t;

            for (size_t c = 0; c < stereo.size(); ++c)
                for (size_t i = 0; i < len; ++i)
                    hits[c].push_back (stereo[c][from + i] * (float) juce::jmin (1.0, (double) juce::jmin (i, len - 1 - i) / (double) fade));
        }

        std::vector<float> scores, vec;
        classes = classify (hits, rate, scores, &vec);
        return vec;
    }

    juce::String measureSoundCandidate (DawdContext& ctx, const MeasuredSound& ref, const juce::File& file, MeasuredSound& out, double hitSec)
    {
        auto spec = new juce::DynamicObject();
        spec->setProperty ("file", file.getFullPathName());
        out.src.want22k = transcription::available().isEmpty();
        out.src.wantMono = false;
        out.src.wantStereo = true;

        if (auto e = loadAnalysisSource (ctx, juce::var (spec), out.src); e.isNotEmpty())
            return e;

        // own notes only for glide and tuning (without grid)
        if (out.src.want22k)
        {
            transcription::Options o;
            juce::String err;
            transcription::Contour contour;
            auto notes = transcription::transcribe (out.src.audio22k, o, err, &contour);

            if (err.isNotEmpty())
                return err;

            out.v = voice::describeVoice (notes, contour, out.src.stereo, AnalysisSource::stereoRate, {});
        }

        // Sound at the notes of the reference — the same spots on both sides
        out.tb = voice::describeTimbre (ref.v, out.src.stereo, AnalysisSource::stereoRate);
        out.bpm = ref.bpm;

        if (hitSec > 0.0)
        {
            out.clap = hitVector (out.src.stereo, ref.v.notes, hitSec, out.classes);
            return {};
        }

        std::vector<float> scores;
        out.classes = classify (out.src.stereo, AnalysisSource::stereoRate, scores, &out.clap);
        return {};
    }
}
