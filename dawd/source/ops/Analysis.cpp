#include "Ops.h"
#include "AnalysisSource.h"
#include "../DrumAnalysis.h"
#include "../MusicAnalysis.h"
#include "../Progress.h"
#include "../Transcription.h"
#include "../VoiceAnalysis.h"
#include "../EngineHelpers.h"

#include <set>

// Music analysis for agents (family processing, read-only): what a human
// hears out — tempo, meter, later key, chords, structure. The source is a
// file (reference, original) or the own mix, so that original and remake
// are measured with the same tool. The signal processing is in
// MusicAnalysis.cpp.
namespace dawd
{
    namespace
    {
        double round3 (double v) { return std::round (v * 1000.0) / 1000.0; }
        double round2 (double v) { return std::round (v * 100.0) / 100.0; }
        double round1 (double v) { return std::round (v * 10.0) / 10.0; }

        // Hits from the new drum detector (DrumAnalysis): mono 44.1 kHz
        // from the source's stereo, grid from bpm/downbeat
        std::vector<drums::NoteHit> drumHitsOf (const AnalysisSource& src, double bpm, double firstDownbeat, int beatsPerBar, double minLevelDb = -100.0)
        {
            std::vector<float> mono;

            if (! src.stereo.empty())
            {
                mono.resize (src.stereo[0].size());

                for (size_t i = 0; i < mono.size(); ++i)
                    mono[i] = src.stereo.size() > 1 ? 0.5f * (src.stereo[0][i] + src.stereo[1][i]) : src.stereo[0][i];
            }

            return drums::noteHits (drums::describe (mono, AnalysisSource::stereoRate, bpm > 0 ? bpm : 120.0, firstDownbeat, beatsPerBar), minLevelDb);
        }

        juce::var timesFrom (const std::vector<double>& ts, double offset)
        {
            juce::Array<juce::var> out;

            for (auto t : ts)
                out.add (round3 (t + offset));

            return out;
        }

        // "100, 100 → 130, 130": the tempos of the curve for hints
        juce::String tempoParts (const analysis::TempoResult& t)
        {
            juce::StringArray parts;

            for (auto& s : t.curve)
                parts.add (juce::String (round1 (s.bpm)) + (s.ramps() ? juce::String::fromUTF8 (" → ") + juce::String (round1 (s.bpmEnd)) : juce::String()));

            return parts.joinIntoString (", ");
        }

        // Spans of the tempo curve for reading (analysis::detectTempoCurve)
        juce::var tempoSpans (const analysis::TempoResult& t, double offset)
        {
            juce::Array<juce::var> spans;

            for (auto& s : t.curve)
            {
                auto o = new juce::DynamicObject();
                o->setProperty ("start", round3 (s.start + offset));
                o->setProperty ("end", round3 (s.end + offset));
                o->setProperty ("startBar", round2 (s.startBar));
                o->setProperty ("bars", round2 (s.bars));
                o->setProperty ("bpm", round1 (s.bpm));
                o->setProperty ("bpmEnd", round1 (s.bpmEnd));
                o->setProperty ("ramp", s.ramps());
                spans.add (juce::var (o));
            }

            return spans;
        }

        // For detectKey, analyzeStructure and analyzeHarmony: the curve and
        // what it means for the reply (nothing with a steady tempo)
        void noteTempoCurve (juce::DynamicObject& o, const analysis::TempoResult& t, double offset, juce::StringArray& hints)
        {
            if (t.curve.empty())
                return;

            o.setProperty ("tempoCurve", tempoSpans (t, offset));
            hints.add ("the tempo changes (" + tempoParts (t) + " BPM, tempoCurve): bars and beats follow it, bpm is only the mean");
        }

        // One section to build: whole bars, constant or gliding from bpm to
        // bpmEnd within seconds
        struct TempoPiece
        {
            juce::String name;
            double bars = 0.0, bpm = 0.0, bpmEnd = 0.0, seconds = 0.0;
            bool ramps() const { return bpm != bpmEnd; }
        };

        // Commands that build the pieces as sections: addSection for each,
        // then updateSection for the ramps. A ramp ends at the tempo of the
        // next section (a last one gets a bar named endName for that). The
        // engine plays a ramp in steps (secondsForBars); its start tempo is
        // set so that the section lasts as long as in the source, so every
        // bar line lies on the recording.
        void addTempoCommands (juce::Array<juce::var>& commands, const std::vector<TempoPiece>& pieces, int beatsPerBar, const juce::String& endName)
        {
            std::vector<double> bpm (pieces.size());

            for (size_t i = pieces.size(); i-- > 0;)
            {
                const auto& p = pieces[i];
                bpm[i] = p.bpm;

                if (! p.ramps())
                    continue;

                double lo = p.bpm * 0.8, hi = p.bpm * 1.25;

                for (int k = 0; k < 40; ++k)
                {
                    SectionTempo st;
                    st.bpm = 0.5 * (lo + hi);
                    st.bpmEnd = i + 1 < pieces.size() ? bpm[i + 1] : p.bpmEnd;
                    st.num = beatsPerBar;
                    st.ramp = true;
                    (secondsForBars (st, p.bars) > p.seconds ? lo : hi) = st.bpm;
                }

                bpm[i] = 0.5 * (lo + hi);
            }

            auto add = [&] (const juce::String& name, double bars, double tempo)
            {
                auto o = new juce::DynamicObject();
                o->setProperty ("op", "addSection");
                o->setProperty ("name", name);
                o->setProperty ("bars", bars);
                o->setProperty ("bpm", round2 (tempo));
                o->setProperty ("timeSig", juce::String (beatsPerBar) + "/4");
                commands.add (juce::var (o));
            };

            for (size_t i = 0; i < pieces.size(); ++i)
                add (pieces[i].name, pieces[i].bars, bpm[i]);

            if (! pieces.empty() && pieces.back().ramps())
                add (endName, 1, pieces.back().bpmEnd);

            for (auto& p : pieces)
                if (p.ramps())
                {
                    auto o = new juce::DynamicObject();
                    o->setProperty ("op", "updateSection");
                    o->setProperty ("name", p.name);
                    o->setProperty ("ramp", true);
                    o->setProperty ("bars", p.bars);
                    commands.add (juce::var (o));
                }
        }

        // The curve for detectTempo: spans and the commands that build them
        // as sections, on whole bars from the first downbeat
        void describeTempoCurve (juce::DynamicObject& o, const analysis::TempoResult& t, double offset)
        {
            juce::Array<juce::var> commands;
            std::vector<TempoPiece> pieces;

            if (const double pickup = t.downbeats.front(); pickup > 0.05)
            {
                auto c = new juce::DynamicObject();
                c->setProperty ("op", "addSection");
                c->setProperty ("name", "Pickup");
                c->setProperty ("length", round3 (pickup));
                commands.add (juce::var (c));
            }

            for (size_t i = 0; i < t.curve.size(); ++i)
            {
                const auto& s = t.curve[i];

                // From bar 1 on, the last one filled up to a whole bar
                const double before = juce::jmax (0.0, 1.0 - s.startBar), glide = (s.bpmEnd - s.bpm) / s.bars;
                TempoPiece p;
                p.name = "Tempo " + juce::String (i + 1);
                p.bars = s.bars - before;

                if (i + 1 == t.curve.size())
                    p.bars = juce::jmax (1.0, s.ramps() ? std::round (p.bars) : std::ceil (p.bars - 0.01));

                p.bpm = s.bpm + glide * before;
                p.bpmEnd = p.bpm + glide * p.bars;

                if (p.ramps())
                    p.seconds = 60.0 * p.bars * t.beatsPerBar / (p.bpmEnd - p.bpm) * std::log (p.bpmEnd / p.bpm);

                pieces.push_back (p);
            }

            addTempoCommands (commands, pieces, t.beatsPerBar, "Tempo " + juce::String (pieces.size() + 1));
            o.setProperty ("tempoCurve", tempoSpans (t, offset));
            o.setProperty ("sectionCommands", commands);
        }

        // Bars [first, first + bars) of a part as pieces, cut where the tempo
        // curve has a corner: "verse 1", "verse 1b", "verse 1c" …
        void addPartPieces (std::vector<TempoPiece>& pieces, const analysis::TempoResult& t, const juce::String& name, int first, int bars)
        {
            std::set<int> cuts { first, first + bars };
            auto cut = [&] (double bar) { if (bar > first && bar < first + bars) cuts.insert ((int) bar); };
            cut (std::floor (t.curve.front().startBar + 0.01));

            for (size_t i = 1; i < t.curve.size(); ++i)
                cut (std::round (t.curve[i].startBar));

            cut (std::ceil (t.curve.back().endBar() - 0.01));
            int n = 0;

            for (auto it = cuts.begin(); std::next (it) != cuts.end(); ++it, ++n)
            {
                const int from = *it, to = *std::next (it);
                const auto& s = t.spanAt (0.5 * (from + to));
                TempoPiece p;
                p.name = n == 0 ? name : name + juce::String::charToString ((juce::juce_wchar) ('a' + juce::jmin (25, n)));
                p.bars = to - from;
                p.seconds = t.timeOfBar (to) - t.timeOfBar (from);
                p.bpm = s.bpmAt (from);
                p.bpmEnd = s.bpmAt (to);

                if (! p.ramps())
                    p.bpm = p.bpmEnd = 60.0 * p.bars * t.beatsPerBar / p.seconds;

                pieces.push_back (p);
            }
        }
    }

    // Drum names of extractGroove: kick | snare | hat (closed and open) |
    // hatClosed | hatOpen (the names from describeDrums)
    static const std::map<juce::String, int>& grooveNotes()
    {
        static const std::map<juce::String, int> notes { { "kick", 36 }, { "snare", 38 }, { "hat", 42 }, { "hatClosed", 42 }, { "hatOpen", 46 } };
        return notes;
    }

    // Tempo, beats, meter and downbeat. Times in seconds of the source
    // (file or song). Compact by default; detail: true returns all
    // beats and downbeats (for long songs hundreds of numbers).
    // Groove of a recording (e.g. the reference's drum stem): hits
    // (detectDrumHits) in the bar grid from detectTempo, per grid slot in the bar
    // the mean deviation from the straight grid (share of the grid, +
    // later) and the strength. quantizeClip {groove} applies that to notes.
    static juce::var grooveResult (const juce::var& cmd, const AnalysisSource& src, double grid, const juce::String& only)
    {
        const auto& notes = grooveNotes();
        auto features = progress::part (0.0, 0.25, [&] { return analysis::computeFeatures (src.audio); });
        analysis::TempoResult t;
        juce::String gridFrom;

        if (auto err = analysisGrid (cmd, src, features, t, gridFrom); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (! t.valid || t.beats.size() < 4 || t.downbeats.empty())
            return resultObj (false, { { "error", juce::String::fromUTF8 ("no steady pulse found — need a few bars with clear beats (or pass bpm + firstDownbeat)") } });

        auto hits = progress::part (0.3, 1.0, [&] { return drumHitsOf (src, t.bpm, t.downbeats.front(), t.beatsPerBar); });

        // Second -> beat via the detected beats (piecewise linear,
        // follows small tempo fluctuations); beat 0 = first downbeat
        const auto& b = t.beats;
        auto beatAt = [&b] (double sec)
        {
            size_t i = 1;

            while (i + 1 < b.size() && b[i] < sec)
                ++i;

            return (double) (i - 1) + (sec - b[i - 1]) / (b[i] - b[i - 1]);
        };

        const double bar0 = beatAt (t.downbeats.front());
        const int slotsPerBar = juce::jmax (1, (int) std::round (t.beatsPerBar / grid));
        std::vector<std::vector<double>> offsets ((size_t) slotsPerBar), levels ((size_t) slotsPerBar);
        int used = 0;

        for (auto& h : hits)
        {
            if (only.isNotEmpty() && h.note != notes.at (only) && ! (only == "hat" && h.note == 46))
                continue;

            auto pos = (beatAt (h.time) - bar0) / grid;
            auto slot = (long) std::llround (pos);
            auto inBar = (int) (((slot % slotsPerBar) + slotsPerBar) % slotsPerBar);
            offsets[(size_t) inBar].push_back (pos - (double) slot);
            levels[(size_t) inBar].push_back (h.strength);
            ++used;
        }

        if (used < 4)
            return resultObj (false, { { "error", "too few hits for a groove (" + juce::String (used) + ")" } });

        // The reference is the quarters: their mean position is zero. That removes the
        // fixed offset between beat grid and onset detection (otherwise
        // the whole groove would be ~15 ms too late)
        {
            std::vector<double> onBeat;
            const int perBeat = juce::jmax (1, (int) std::round (1.0 / grid));

            for (int k = 0; k < slotsPerBar; k += perBeat)
                onBeat.insert (onBeat.end(), offsets[(size_t) k].begin(), offsets[(size_t) k].end());

            if (! onBeat.empty() && std::abs (grid * perBeat - 1.0) < 1.0e-6)
            {
                std::nth_element (onBeat.begin(), onBeat.begin() + (long) onBeat.size() / 2, onBeat.end());
                auto ref = onBeat[onBeat.size() / 2];

                for (auto& o : offsets)
                    for (auto& x : o)
                        x -= ref;
            }
        }

        const double gridMs = grid * 60000.0 / t.bpm;
        juce::Array<juce::var> slots;

        for (int k = 0; k < slotsPerBar; ++k)
        {
            auto& o = offsets[(size_t) k];
            auto obj = new juce::DynamicObject();
            obj->setProperty ("slot", k);
            obj->setProperty ("count", (int) o.size());

            if (! o.empty())
            {
                auto med = o;
                std::nth_element (med.begin(), med.begin() + (long) med.size() / 2, med.end());
                auto m = med[med.size() / 2];
                double lvl = 0.0;

                for (auto l : levels[(size_t) k])
                    lvl += l / (double) levels[(size_t) k].size();

                obj->setProperty ("offset", round3 (m));
                obj->setProperty ("offsetMs", round1 (m * gridMs));
                obj->setProperty ("level", round2 (lvl));
            }

            slots.add (juce::var (obj));
        }

        // Swing: how much later the odd slots lie than the even ones
        // (medians — single double hits pull a mean away)
        std::vector<double> oddOff, evenOff;

        for (int k = 0; k < slotsPerBar; ++k)
            for (auto o : offsets[(size_t) k])
                (k % 2 ? oddOff : evenOff).push_back (o);

        auto med = [] (std::vector<double> v) { std::nth_element (v.begin(), v.begin() + (long) v.size() / 2, v.end()); return v[v.size() / 2]; };
        const int nOdd = (int) oddOff.size(), nEven = (int) evenOff.size();
        const double odd = nOdd > 0 ? med (oddOff) * nOdd : 0.0, even = nEven > 0 ? med (evenOff) * nEven : 0.0;

        auto res = resultObj (true);
        auto* r = res.getDynamicObject();
        describeAnalysisSource (*r, src);
        r->setProperty ("bpm", round1 (t.bpm));
        r->setProperty ("beatsPerBar", t.beatsPerBar);
        r->setProperty ("firstDownbeat", round3 (t.downbeats.front() + src.start));
        r->setProperty ("gridFrom", gridFrom);
        r->setProperty ("grid", grid);
        r->setProperty ("hits", used);
        r->setProperty ("swing", nOdd > 0 && nEven > 0 ? juce::var (round2 (odd / nOdd - even / nEven)) : juce::var());
        r->setProperty ("slots", slots);
        return res;
    }

    juce::var opExtractGroove (DawdContext& ctx, const juce::var& cmd)
    {
        double grid = 0.25;

        if (auto err = parseGrid (cmd.getProperty ("grid", "1/16"), grid); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        // "" = all
        auto only = cmd.getProperty ("instrument", {}).toString();

        if (only.isNotEmpty() && grooveNotes().count (only) == 0)
            return resultObj (false, { { "error", "instrument must be kick, snare, hat, hatClosed or hatOpen" } });

        auto source = std::make_shared<AnalysisSource>();
        source->wantStereo = true;   // drum detector needs 44.1 kHz

        if (auto err = openAnalysisSource (ctx, cmd, *source); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return runAnalysis (ctx, "extractGroove", cmd, source, [cmd = cmd.clone(), grid, only] (AnalysisSource& src) { return grooveResult (cmd, src, grid, only); });
    }

    static juce::var tempoResult (const juce::var& cmd, const AnalysisSource& src)
    {
        auto features = progress::part (0.0, 0.7, [&] { return analysis::computeFeatures (src.audio); });
        auto t = progress::part (0.7, 1.0, [&] { return analysis::detectTempoCurve (features); });
        auto res = resultObj (true);
        auto* o = res.getDynamicObject();
        describeAnalysisSource (*o, src);

        if (! t.valid)
        {
            o->setProperty ("bpm", juce::var());
            o->setProperty ("hints", juce::Array<juce::var> { features.duration < 4.0
                                                                  ? "too short for tempo detection (need at least 4 s)"
                                                                  : "no steady pulse found (no clear onsets)" });
            return res;
        }

        juce::Array<juce::var> candidates;

        for (auto& c : t.candidates)
            candidates.add (resultObj (true, { { "bpm", round1 (c.bpm) }, { "score", round2 (c.score) } }));

        for (auto& c : candidates)
            c.getDynamicObject()->removeProperty ("ok");

        o->setProperty ("bpm", round1 (t.bpm));
        o->setProperty ("confidence", round2 (t.confidence));
        o->setProperty ("candidates", candidates);
        o->setProperty ("timeSig", juce::String (t.beatsPerBar) + "/4");
        o->setProperty ("beatsPerBar", t.beatsPerBar);
        o->setProperty ("meterConfidence", round2 (t.meterConfidence));
        o->setProperty ("firstBeat", round3 (t.beats.front() + src.start));
        o->setProperty ("firstDownbeat", t.downbeats.empty() ? juce::var() : juce::var (round3 (t.downbeats.front() + src.start)));
        o->setProperty ("beatCount", (int) t.beats.size());
        o->setProperty ("bars", (int) t.downbeats.size());
        o->setProperty ("maxDriftMs", round1 (t.maxDriftMs));

        if (! t.curve.empty())
            describeTempoCurve (*o, t, src.start);

        if ((bool) cmd.getProperty ("detail", false))
        {
            o->setProperty ("beats", timesFrom (t.beats, src.start));
            o->setProperty ("downbeats", timesFrom (t.downbeats, src.start));
        }

        juce::StringArray hints;

        if (t.confidence < 0.4)
            hints.add (juce::String::fromUTF8 ("weak pulse — treat the tempo as a guess, check the candidates"));

        // Half/double tempo almost as good: the classic octave error
        for (size_t i = 1; i < t.candidates.size(); ++i)
        {
            auto ratio = t.candidates[i].bpm / t.bpm;

            if (t.candidates[i].score > 0.85 && (std::abs (ratio - 2.0) < 0.06 || std::abs (ratio - 0.5) < 0.015))
                hints.add ((ratio > 1 ? "double time " : "half time ") + juce::String (round1 (t.candidates[i].bpm))
                           + juce::String::fromUTF8 (" BPM fits almost as well — pick by feel (where the snare/backbeat sits)"));
        }

        // Beats per bar of the bar probe, not a fixed 4: the meter (timeSig)
        // comes from the accents and may differ
        if (t.fromBars)
        {
            juce::String h = juce::String::fromUTF8 ("the strongest rhythm is not the beat (syncopated parts, no drums) — the tempo comes from the bar repetition, ")
                           + juce::String (t.fromBarsBeats) + " beats per bar";

            if (t.fromBarsBeats != t.beatsPerBar)
                h << juce::String::fromUTF8 (" — the accents point to ") << t.beatsPerBar << "/4; if that is the meter, the tempo is "
                  << juce::String (round1 (t.bpm * t.beatsPerBar / t.fromBarsBeats)) << " BPM";

            hints.add (h);
        }

        if (t.straightened)
            hints.add (juce::String::fromUTF8 ("the beat tracking followed syncopated hits — the onsets sit on a straight 16th grid, so the grid is straight (played in time)"));

        if (t.snapped)
            hints.add (juce::String::fromUTF8 ("the beat tracking followed syncopated hits in places — almost all beats sit on one straight grid, so the grid is straight (played in time)"));

        if (! t.curve.empty())
        {
            hints.add ("the tempo changes (" + tempoParts (t) + juce::String::fromUTF8 (" BPM, tempoCurve): bpm is only the mean and beats drift up to ")
                       + juce::String (round1 (t.maxDriftMs)) + juce::String::fromUTF8 (" ms from a straight grid — batch {commands: sectionCommands} builds the curve as sections at the end of the song; analyzeStructure, detectKey and analyzeHarmony follow it too, for the other analysis ops pass bpm + firstDownbeat of one steady part with its start/end"));
        }
        else if (t.maxDriftMs > 40.0)
            hints.add ("beats drift up to " + juce::String (round1 (t.maxDriftMs))
                       + juce::String::fromUTF8 (" ms from a straight grid — tempo changes or played freely"));

        if (t.meterConfidence < 0.3)
            hints.add (juce::String::fromUTF8 ("bar start (downbeat) uncertain — ") + juce::String (t.beatsPerBar) + "/4 is a guess");

        // No backbeat as counter-check (decision 2026-10-29)
        if (t.phaseUncertain)
            hints.add (juce::String::fromUTF8 ("beat phase uncertain — no snare backbeat found and the offbeat eighths are almost as strong as the beats, so the grid may sit half a beat off (typical for an intro without drums); run detectTempo over a longer range that includes the drums and use its bpm/firstDownbeat for this part"));
        else if (! t.phaseShifted && ! t.phaseKept && t.offbeatVote > 0.1)
            hints.add (juce::String::fromUTF8 ("beat phase uncertain — the grid may sit half a beat off (syncopation); detectTempo on the drums stem (separateStems) is more reliable"));

        // Field test 2 (remix-1, house): the hats on "and" spoke for
        // shifting, backbeat or kick on every beat spoke against it
        if (t.phaseKept)
            hints.add (juce::String::fromUTF8 ("hats or bass sit between the beats (offbeat, as in house) — the grid stays on the kick and the snare/clap backbeat"));

        // Without backbeat the shift came only from hats/chords — with
        // a kick on every beat (house) it would be wrong
        if (t.phaseShifted && t.backbeatVote >= 0.2)
            hints.add (juce::String::fromUTF8 ("the strongest hits sit between the beats (syncopated kick/bass) — beats follow the snare backbeat, hats and chord changes instead; check firstDownbeat by ear-proxy (detectKey chords on bar starts)"));
        else if (t.phaseShifted)
            hints.add (juce::String::fromUTF8 ("the grid sits half a beat away from the strongest hits — hats and chord changes put the beat there, no snare backbeat confirms it; if the kick plays on every beat (four-on-the-floor), the kick is the beat: use firstBeat/firstDownbeat half a beat earlier or later"));

        juce::Array<juce::var> hintList;

        for (auto& h : hints)
            hintList.add (h);

        o->setProperty ("hints", hintList);
        return res;
    }

    juce::var opDetectTempo (DawdContext& ctx, const juce::var& cmd)
    {
        auto source = std::make_shared<AnalysisSource>();

        if (auto err = openAnalysisSource (ctx, cmd, *source); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return runAnalysis (ctx, "detectTempo", cmd, source, [cmd = cmd.clone()] (AnalysisSource& src) { return tempoResult (cmd, src); });
    }

    // Key and chords: key with alternatives and scale, chords per
    // beat smoothed (with bar/beat if there is a pulse), summary
    // by share. Times in seconds of the source.
    static juce::var keyResult (const juce::var& cmd, const AnalysisSource& src)
    {
        auto features = progress::part (0.0, 0.7, [&] { return analysis::computeFeatures (src.audio); });
        analysis::TempoResult tempo;
        juce::String gridFrom;

        if (auto err = analysisGrid (cmd, src, features, tempo, gridFrom, true); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        auto k = progress::part (0.9, 1.0, [&] { return analysis::detectKey (features, tempo.valid ? tempo.beats : std::vector<double> {}); });
        auto res = resultObj (true);
        auto* o = res.getDynamicObject();
        describeAnalysisSource (*o, src);

        if (! k.valid)
        {
            o->setProperty ("key", juce::var());
            o->setProperty ("hints", juce::Array<juce::var> { "no tonal content found (silence or noise only)" });
            return res;
        }

        auto& best = k.keys.front();
        const bool flats = analysis::keyUsesFlats (best.tonic, best.minor);
        auto keyName = [] (const analysis::KeyCandidate& c)
        {
            return analysis::pitchName (c.tonic, analysis::keyUsesFlats (c.tonic, c.minor)) + (c.minor ? " minor" : " major");
        };

        o->setProperty ("key", keyName (best));
        o->setProperty ("tonic", analysis::pitchName (best.tonic, flats));
        o->setProperty ("mode", best.minor ? "minor" : "major");
        o->setProperty ("confidence", round2 (k.confidence));

        juce::Array<juce::var> alts;

        for (size_t i = 1; i < k.keys.size() && alts.size() < 3; ++i)
        {
            auto a = new juce::DynamicObject();
            a->setProperty ("key", keyName (k.keys[i]));
            a->setProperty ("score", round2 (k.keys[i].score));
            alts.add (juce::var (a));
        }

        o->setProperty ("alternatives", alts);

        juce::Array<juce::var> scale;

        for (auto iv : best.minor ? std::vector<int> { 0, 2, 3, 5, 7, 8, 10 } : std::vector<int> { 0, 2, 4, 5, 7, 9, 11 })
            scale.add (analysis::pitchName (best.tonic + iv, flats));

        o->setProperty ("scale", scale);

        // Chords, with bar/beat (1-based) from the downbeat if there is a pulse
        const auto& types = analysis::chordTypes();
        const bool grid = tempo.valid && ! tempo.downbeats.empty();
        std::map<juce::String, double> share;
        juce::Array<juce::var> chords;
        double heard = 0.0;

        for (auto& c : k.chords)
        {
            auto name = c.root < 0 ? juce::String ("N") : analysis::pitchName (c.root, flats) + types[(size_t) c.type].suffix;
            auto co = new juce::DynamicObject();
            co->setProperty ("start", round3 (c.start + src.start));
            co->setProperty ("end", round3 (c.end + src.start));
            co->setProperty ("chord", name);

            if (grid)
            {
                auto [bar, beat] = barBeatAt (tempo, c.start);
                co->setProperty ("bar", bar);
                co->setProperty ("beat", beat);

                if (bar < 1)
                    co->setProperty ("pickup", true);   // before the first downbeat
            }

            co->setProperty ("confidence", round2 (c.confidence));
            chords.add (juce::var (co));

            if (c.root >= 0)
            {
                share[name] += c.end - c.start;
                heard += c.end - c.start;
            }
        }

        o->setProperty ("chords", chords);

        std::vector<std::pair<juce::String, double>> sorted (share.begin(), share.end());
        std::sort (sorted.begin(), sorted.end(), [] (auto& a, auto& b) { return a.second > b.second; });
        juce::Array<juce::var> summary;

        for (size_t i = 0; i < sorted.size() && i < 8; ++i)
        {
            auto so = new juce::DynamicObject();
            so->setProperty ("chord", sorted[i].first);
            so->setProperty ("share", round2 (heard > 0 ? sorted[i].second / heard : 0.0));
            summary.add (juce::var (so));
        }

        o->setProperty ("summary", summary);

        if (grid)
        {
            o->setProperty ("bpm", round1 (tempo.bpm));
            o->setProperty ("firstDownbeat", round3 (tempo.downbeats.front() + src.start));
            o->setProperty ("gridFrom", gridFrom);
        }

        juce::StringArray hints;
        noteTempoCurve (*o, tempo, src.start, hints);

        if (k.confidence < 0.4)
            hints.add (juce::String::fromUTF8 ("key is ambiguous — check the alternatives and the chords"));

        if (k.keys.size() > 1 && analysis::isRelativeKey (best, k.keys[1]) && best.score - k.keys[1].score < 0.1)
            hints.add (keyName (k.keys[1]) + juce::String::fromUTF8 (" shares the same notes (relative key) — the chords tell which is home"));

        // Next key other than the relative key a fifth away and
        // close behind: the scales differ in one note
        for (size_t i = 1; i < k.keys.size(); ++i)
        {
            if (analysis::isRelativeKey (best, k.keys[i]))
                continue;

            auto steps = (k.keys[i].tonic - best.tonic + 12) % 12;

            if (k.keys[i].minor == best.minor && (steps == 5 || steps == 7) && best.score - k.keys[i].score < 0.1)
                hints.add (keyName (k.keys[i]) + juce::String::fromUTF8 (" is a fifth away and close — its scale differs by one note; check that note and where the melody comes to rest"));

            break;
        }

        if (! grid)
            hints.add (juce::String::fromUTF8 ("no steady pulse — chords are in 0.5 s steps, without bar/beat (pass bpm + firstDownbeat for a grid)"));
        else if (gridFrom == "detected")
            hints.add (juce::String::fromUTF8 ("bars come from a tempo guessed on this source — on a stem pass bpm + firstDownbeat from detectTempo of the full mix"));

        juce::Array<juce::var> hintList;

        for (auto& h : hints)
            hintList.add (h);

        o->setProperty ("hints", hintList);
        return res;
    }

    juce::var opDetectKey (DawdContext& ctx, const juce::var& cmd)
    {
        auto source = std::make_shared<AnalysisSource>();

        if (auto err = openAnalysisSource (ctx, cmd, *source); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return runAnalysis (ctx, "detectKey", cmd, source, [cmd = cmd.clone()] (AnalysisSource& src) { return keyResult (cmd, src); });
    }

    // Structure: parts with a letter (equal parts equal), role
    // guess, bar count, energy 1..5, chord progression; plus tempo and key
    // and ready addSection commands for batch (song skeleton like the source).
    // detail: true returns the features per bar.
    static juce::var structureResult (const juce::var& cmd, const AnalysisSource& src)
    {
        auto features = progress::part (0.0, 0.7, [&] { return analysis::computeFeatures (src.audio); });
        analysis::TempoResult tempo;
        juce::String gridFrom = "detected";

        // Give the grid (field test 2: on a vocal stem 139 BPM, 3/4,
        // 149 bars) — bpm + firstDownbeat like in the other analysis ops;
        // without them estimated as before, also on the own mix
        if (cmd.hasProperty ("bpm") || cmd.hasProperty ("firstDownbeat"))
        {
            if (auto err = analysisGrid (cmd, src, features, tempo, gridFrom); err.isNotEmpty())
                return resultObj (false, { { "error", err } });
        }
        else
            tempo = progress::part (0.7, 0.9, [&] { return analysis::detectTempoCurve (features); });

        auto key = progress::part (0.9, 0.95, [&] { return analysis::detectKey (features, tempo.valid ? tempo.beats : std::vector<double> {}); });
        auto st = progress::part (0.95, 1.0, [&] { return analysis::analyzeStructure (src.audio, features, tempo, key); });
        auto res = resultObj (true);
        auto* o = res.getDynamicObject();
        describeAnalysisSource (*o, src);

        if (! st.valid)
        {
            o->setProperty ("sections", juce::Array<juce::var>());
            o->setProperty ("hints", juce::Array<juce::var> { "too short or silent for a structure (need a few bars)" });
            return res;
        }

        const bool flats = key.valid && analysis::keyUsesFlats (key.keys.front().tonic, key.keys.front().minor);
        const auto& types = analysis::chordTypes();
        auto chordName = [&] (int idx)
        {
            if (idx < 0 || idx >= (int) key.chords.size() || key.chords[(size_t) idx].root < 0)
                return juce::String ("N");

            auto& c = key.chords[(size_t) idx];
            return analysis::pitchName (c.root, flats) + types[(size_t) c.type].suffix;
        };

        const juce::String timeSig = juce::String (tempo.beatsPerBar) + "/4";

        if (st.grid)
        {
            o->setProperty ("bpm", round1 (tempo.bpm));
            o->setProperty ("timeSig", timeSig);
            // Start of bar 1 (after a pickup) — fits startBar
            auto bar1 = st.bars.size() > 1 && st.bars.front().pickup ? st.bars[1].start : st.bars.front().start;
            o->setProperty ("firstDownbeat", round3 (bar1 + src.start));
            o->setProperty ("gridFrom", gridFrom);
        }

        if (key.valid)
            o->setProperty ("key", analysis::pitchName (key.keys.front().tonic, flats) + (key.keys.front().minor ? " minor" : " major"));

        const bool pickup = st.bars.front().pickup;
        o->setProperty ("bars", (int) st.bars.size() - (pickup ? 1 : 0));

        juce::Array<juce::var> sections, commands;
        std::vector<TempoPiece> pieces;   // only with a tempo curve
        std::map<juce::String, int> roleCount;

        for (auto& sg : st.segments)
        {
            auto so = new juce::DynamicObject();
            auto label = juce::String::charToString ((juce::juce_wchar) ('A' + juce::jmin (25, sg.label)));
            so->setProperty ("label", label);
            so->setProperty ("role", sg.role);
            so->setProperty ("start", round3 (sg.start + src.start));
            so->setProperty ("end", round3 (sg.end + src.start));

            if (st.grid)
            {
                // Bar 1 = first downbeat; a pickup is bar 0
                so->setProperty ("startBar", sg.firstBar + (pickup ? 0 : 1));
                so->setProperty ("bars", st.bars[(size_t) sg.firstBar].pickup ? 0 : sg.numBars);
            }

            so->setProperty ("energy", sg.energy);
            so->setProperty ("rmsDb", round1 (sg.rmsDb));

            // Chord progression: one chord per bar, repeats merged
            juce::StringArray prog;

            for (int b = sg.firstBar; b < sg.firstBar + sg.numBars; ++b)
            {
                auto name = chordName (st.bars[(size_t) b].chord);

                if (prog.isEmpty() || prog[prog.size() - 1] != name)
                    prog.add (name);
            }

            so->setProperty ("chords", prog.joinIntoString (" "));
            sections.add (juce::var (so));

            auto n = ++roleCount[sg.role];

            if (! tempo.curve.empty() && ! st.bars[(size_t) sg.firstBar].pickup)
            {
                addPartPieces (pieces, tempo, sg.role + " " + juce::String (n), (int) std::round (tempo.barAt (sg.start)), sg.numBars);
                continue;
            }

            auto cmdObj = new juce::DynamicObject();
            cmdObj->setProperty ("op", "addSection");
            cmdObj->setProperty ("name", sg.role + " " + juce::String (n));

            if (st.grid && ! st.bars[(size_t) sg.firstBar].pickup)
            {
                cmdObj->setProperty ("bars", sg.numBars);
                cmdObj->setProperty ("bpm", round1 (tempo.bpm));
                cmdObj->setProperty ("timeSig", timeSig);
            }
            else
                cmdObj->setProperty ("length", round3 (sg.end - sg.start));

            commands.add (juce::var (cmdObj));
        }

        addTempoCommands (commands, pieces, tempo.beatsPerBar, "end");
        o->setProperty ("sections", sections);
        o->setProperty ("sectionCommands", commands);

        if ((bool) cmd.getProperty ("detail", false))
        {
            juce::Array<juce::var> bars;

            for (size_t b = 0; b < st.bars.size(); ++b)
            {
                auto& bi = st.bars[b];
                auto bo = new juce::DynamicObject();
                bo->setProperty ("bar", (int) b + (pickup ? 0 : 1));
                bo->setProperty ("start", round3 (bi.start + src.start));
                bo->setProperty ("rmsDb", round1 (bi.rmsDb));
                bo->setProperty ("low", round1 (bi.bandsDb[0]));
                bo->setProperty ("mid", round1 (bi.bandsDb[1]));
                bo->setProperty ("high", round1 (bi.bandsDb[2]));
                bo->setProperty ("density", round2 (bi.density));
                bo->setProperty ("chord", chordName (bi.chord));
                bars.add (juce::var (bo));
            }

            o->setProperty ("barDetail", bars);
        }

        juce::StringArray hints;
        noteTempoCurve (*o, tempo, src.start, hints);
        const bool drifts = tempo.curve.empty() && tempo.maxDriftMs > 40.0;

        if (! st.grid)
            hints.add (juce::String::fromUTF8 ("no steady pulse — sections are in 2 s blocks, without bars"));

        hints.add (juce::String::fromUTF8 ("roles are a guess from repetition and energy — listen with analyze/compareReference per section"));

        // Name doubts about the grid like detectTempo (field test 1e: the
        // bar start lay a 16th off that of the drum stem, without a hint)
        if (st.grid)
        {
            juce::StringArray doubt;

            if (tempo.phaseUncertain)
                doubt.add (juce::String::fromUTF8 ("no snare backbeat — the beats may sit half a beat off; take the grid from a part with drums"));
            else if (tempo.phaseShifted || (tempo.offbeatVote > 0.1 && ! tempo.phaseKept))
                doubt.add ("the beats may sit half a beat off");

            if (tempo.meterConfidence < 0.3)
                doubt.add ("the downbeat is a guess");

            if (drifts)
                doubt.add ("the beats drift " + juce::String (round1 (tempo.maxDriftMs)) + " ms");

            if (! doubt.isEmpty())
                hints.add ("bar start uncertain (" + doubt.joinIntoString (", ")
                           + juce::String::fromUTF8 (") — check firstDownbeat with detectTempo/describeDrums on the drums stem (a snare beside 2/4 names the corrected one) before building bars on it"));

            // Tempo itself uncertain (field test 2: vocal stem 139 BPM, 3/4,
            // 149 bars — only "bar start uncertain"): on stems and parts
            // without drums give the grid of the whole mix
            if (gridFrom == "detected" && (tempo.confidence < 0.4 || tempo.fromBars || drifts))
                hints.add (juce::String::fromUTF8 ("tempo, meter and bar count are guessed on this source (")
                           + (tempo.confidence < 0.4 ? juce::String ("weak pulse") : tempo.fromBars ? juce::String ("no clear beat, tempo from the bar repetition") : juce::String ("drifting beats"))
                           + juce::String::fromUTF8 (") — on a stem or a part without drums pass bpm + firstDownbeat from detectTempo of the full mix"));

            // Bars before the first detected downbeat are calculated backwards
            // (field test 2: bar 1 at 0.18 s, detectTempo said 26.7 s)
            const double bar1 = st.bars.size() > 1 && pickup ? st.bars[1].start : st.bars.front().start;

            if (gridFrom == "detected" && ! tempo.downbeats.empty() && tempo.downbeats.front() - bar1 > 0.5 * st.barLength)
                hints.add ("bars before " + juce::String (round3 (tempo.downbeats.front() + src.start))
                           + juce::String::fromUTF8 (" s (the first downbeat found, detectTempo firstDownbeat) are counted back on the same grid — no beats were tracked there"));
        }

        if (pickup)
            hints.add ("pickup before bar 1 (" + juce::String (round3 ((st.bars.size() > 1 ? st.bars[1].start : st.firstDownbeat) + src.start))
                       + juce::String::fromUTF8 (" s) — its command uses length in seconds"));

        // No part comes back (field test 3: before, everything was then called
        // "chorus"): the roles only say the position
        {
            std::map<int, int> labels;

            for (auto& sg : st.segments)
                if (! st.bars[(size_t) sg.firstBar].pickup)
                    ++labels[sg.label];

            if (labels.size() >= 3 && std::none_of (labels.begin(), labels.end(), [] (auto& l) { return l.second > 1; }))
                hints.add (juce::String::fromUTF8 ("no part comes back with the same chords — roles only say where a part sits; findRepeats {start, end} of one part looks for its repeats"));
        }

        juce::Array<juce::var> hintList;

        for (auto& h : hints)
            hintList.add (h);

        o->setProperty ("hints", hintList);
        return res;
    }

    juce::var opAnalyzeStructure (DawdContext& ctx, const juce::var& cmd)
    {
        auto source = std::make_shared<AnalysisSource>();

        if (auto err = openAnalysisSource (ctx, cmd, *source); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return runAnalysis (ctx, "analyzeStructure", cmd, source, [cmd = cmd.clone()] (AnalysisSource& src) { return structureResult (cmd, src); });
    }

    // Harmony view (Flow UI component Harmony): chroma over time in columns,
    // key with scale, chords and sections in one pass — the same analysis as
    // detectKey and analyzeStructure, shaped for drawing. chroma[col][pc]
    // 0..1 (C = 0), the loudest pitch class of a column = 1, scaled down by
    // the loudness of the column (silence = 0).
    static juce::var harmonyResult (const juce::var& cmd, const AnalysisSource& src)
    {
        auto features = progress::part (0.0, 0.7, [&] { return analysis::computeFeatures (src.audio); });
        analysis::TempoResult tempo;
        juce::String gridFrom = "detected";

        if (cmd.hasProperty ("bpm") || cmd.hasProperty ("firstDownbeat"))
        {
            if (auto err = analysisGrid (cmd, src, features, tempo, gridFrom); err.isNotEmpty())
                return resultObj (false, { { "error", err } });
        }
        else
            tempo = progress::part (0.7, 0.9, [&] { return analysis::detectTempoCurve (features); });

        auto key = progress::part (0.9, 0.95, [&] { return analysis::detectKey (features, tempo.valid ? tempo.beats : std::vector<double> {}); });
        auto st = progress::part (0.95, 1.0, [&] { return analysis::analyzeStructure (src.audio, features, tempo, key); });
        auto res = resultObj (true);
        auto* o = res.getDynamicObject();
        describeAnalysisSource (*o, src);
        const double length = src.audio.sampleRate > 0 ? (double) src.audio.samples.size() / src.audio.sampleRate : 0.0;
        o->setProperty ("length", round3 (length));

        // Chroma: energy-weighted mean of the frames per column
        const int columns = juce::jlimit (16, 1024, (int) cmd.getProperty ("columns", 256));
        const int n = (int) features.chroma.size();
        std::vector<std::array<double, 12>> cols ((size_t) columns);
        std::vector<double> colEnergy ((size_t) columns, 0.0);

        for (int i = 0; i < n && features.chromaFps > 0.0 && length > 0.0; ++i)
        {
            const auto c = juce::jlimit (0, columns - 1, (int) (i / features.chromaFps / length * columns));
            const double e = features.chromaEnergy[(size_t) i];

            for (int p = 0; p < 12; ++p)
                cols[(size_t) c][(size_t) p] += features.chroma[(size_t) i][(size_t) p] * e;

            colEnergy[(size_t) c] += e;
        }

        const double maxEnergy = colEnergy.empty() ? 0.0 : *std::max_element (colEnergy.begin(), colEnergy.end());
        juce::Array<juce::var> chroma;

        for (int c = 0; c < columns; ++c)
        {
            auto& col = cols[(size_t) c];
            const double mx = *std::max_element (col.begin(), col.end());
            const double level = maxEnergy > 1e-9 && colEnergy[(size_t) c] > 0.02 * maxEnergy ? std::sqrt (colEnergy[(size_t) c] / maxEnergy) : 0.0;
            juce::Array<juce::var> row;

            for (int p = 0; p < 12; ++p)
                row.add (mx > 1e-12 ? round2 (col[(size_t) p] / mx * level) : 0.0);

            chroma.add (row);
        }

        o->setProperty ("columns", columns);
        o->setProperty ("chroma", chroma);

        const bool flats = key.valid && analysis::keyUsesFlats (key.keys.front().tonic, key.keys.front().minor);

        if (key.valid)
        {
            auto& best = key.keys.front();
            o->setProperty ("key", analysis::pitchName (best.tonic, flats) + (best.minor ? " minor" : " major"));
            o->setProperty ("tonic", analysis::pitchName (best.tonic, flats));
            o->setProperty ("mode", best.minor ? "minor" : "major");
            o->setProperty ("confidence", round2 (key.confidence));
            juce::Array<juce::var> scale;

            for (auto iv : best.minor ? std::vector<int> { 0, 2, 3, 5, 7, 8, 10 } : std::vector<int> { 0, 2, 4, 5, 7, 9, 11 })
                scale.add ((best.tonic + iv) % 12);

            o->setProperty ("scalePcs", scale);
        }
        else
            o->setProperty ("key", juce::var());

        juce::Array<juce::var> names;

        for (int p = 0; p < 12; ++p)
            names.add (analysis::pitchName (p, flats));

        o->setProperty ("pitchNames", names);

        // Chords: neighbours with the same name merged
        const auto& types = analysis::chordTypes();
        juce::Array<juce::var> chords;

        for (auto& c : key.chords)
        {
            auto name = c.root < 0 ? juce::String ("N") : analysis::pitchName (c.root, flats) + types[(size_t) c.type].suffix;

            if (auto* last = chords.isEmpty() ? nullptr : chords.getReference (chords.size() - 1).getDynamicObject();
                last != nullptr && last->getProperty ("chord").toString() == name)
            {
                last->setProperty ("end", round3 (c.end + src.start));
                continue;
            }

            auto co = new juce::DynamicObject();
            co->setProperty ("start", round3 (c.start + src.start));
            co->setProperty ("end", round3 (c.end + src.start));
            co->setProperty ("chord", name);
            chords.add (juce::var (co));
        }

        o->setProperty ("chords", chords);

        // Sections like analyzeStructure, bars from bar 1 (a pickup is bar 0)
        juce::Array<juce::var> sections, downbeats;

        if (st.valid)
        {
            const bool pickup = st.bars.front().pickup;

            for (auto& sg : st.segments)
            {
                auto so = new juce::DynamicObject();
                so->setProperty ("label", juce::String::charToString ((juce::juce_wchar) ('A' + juce::jmin (25, sg.label))));
                so->setProperty ("role", sg.role);
                so->setProperty ("start", round3 (sg.start + src.start));
                so->setProperty ("end", round3 (sg.end + src.start));

                if (st.grid)
                {
                    so->setProperty ("startBar", sg.firstBar + (pickup ? 0 : 1));
                    so->setProperty ("bars", st.bars[(size_t) sg.firstBar].pickup ? 0 : sg.numBars);
                }

                so->setProperty ("energy", sg.energy);
                sections.add (juce::var (so));
            }

            if (st.grid)
            {
                for (auto& b : st.bars)
                    if (! b.pickup)
                        downbeats.add (round3 (b.start + src.start));

                o->setProperty ("bpm", round1 (tempo.bpm));
                o->setProperty ("timeSig", juce::String (tempo.beatsPerBar) + "/4");
                o->setProperty ("gridFrom", gridFrom);
            }
        }

        o->setProperty ("sections", sections);
        o->setProperty ("downbeats", downbeats);

        juce::StringArray hints;
        noteTempoCurve (*o, tempo, src.start, hints);

        if (! key.valid)
            hints.add ("no tonal content found (silence or noise only)");
        else if (key.confidence < 0.4)
            hints.add (juce::String::fromUTF8 ("key is ambiguous — detectKey lists the alternatives"));

        if (! st.valid)
            hints.add ("too short or silent for a structure (need a few bars)");
        else if (! st.grid)
            hints.add (juce::String::fromUTF8 ("no steady pulse — sections are in 2 s blocks, without bars"));

        juce::Array<juce::var> hintList;

        for (auto& h : hints)
            hintList.add (h);

        o->setProperty ("hints", hintList);
        return res;
    }

    juce::var opAnalyzeHarmony (DawdContext& ctx, const juce::var& cmd)
    {
        auto source = std::make_shared<AnalysisSource>();

        if (auto err = openAnalysisSource (ctx, cmd, *source); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return runAnalysis (ctx, "analyzeHarmony", cmd, source, [cmd = cmd.clone()] (AnalysisSource& src) { return harmonyResult (cmd, src); });
    }

    namespace
    {
        // What audioToMidi/addMidiFromAudio know besides the notes
        struct NoteExtras
        {
            transcription::Options options;
            bool legato = false, bends = false;
            int merged = 0, joined = 0;          // legato: merged fragments, lengthened notes
            transcription::Contour contour;      // bends
            std::vector<int> velocities;         // per note (level at onset, drums: strength)
            juce::String hint;                   // no notes: what sounds outside minPitch..maxPitch
        };

        // Detect notes for audioToMidi/addMidiFromAudio: load the source,
        // basic-pitch, mode (polyphonic, melody = top voice, bass =
        // lowest), range. With legato: fragments of held notes
        // merged and notes tied up to the next onset;
        // bends: the contour too. Notes always keep their octave
        // (keepOctaves applies to shape chords). Error text in err.
        // prepareNotes checks the command and says what src must load,
        // notesOf detects (on any thread), notesFromSource does all in one go.
        juce::String prepareNotes (const juce::var& cmd, AnalysisSource& src, NoteExtras& extras)
        {
            auto& o = extras.options;
            auto mode = cmd.getProperty ("mode", "polyphonic").toString();

            if (mode != "polyphonic" && mode != "melody" && mode != "bass" && mode != "drums")
                return "mode must be polyphonic, melody, bass or drums";

            extras.legato = (bool) cmd.getProperty ("legato", false);
            extras.bends = (bool) cmd.getProperty ("bends", false);
            src.ml = true;   // audio -> MIDI: group A of the licence block, also mode drums

            if (mode == "drums" && (extras.legato || extras.bends))
                return "legato and bends need pitched notes (not mode drums)";

            if (mode == "drums")
            {
                src.wantStereo = true;
                const auto sens = (double) cmd.getProperty ("sensitivity", 1.0);
                return sens <= 0.0 || sens > 4.0 ? "sensitivity must be 0..4 (default 1)" : "";
            }

            if (auto err = transcription::available(); err.isNotEmpty())
                return err;

            o.minPitch = (int) cmd.getProperty ("minPitch", mode == "melody" ? 48 : 21);
            o.maxPitch = (int) cmd.getProperty ("maxPitch", mode == "bass" ? 60 : 108);
            o.onsetThreshold = (double) cmd.getProperty ("onsetThreshold", 0.5);
            o.frameThreshold = (double) cmd.getProperty ("frameThreshold", 0.3);
            o.minNoteMs = (double) cmd.getProperty ("minNoteMs", 127.7);

            if (o.minPitch < 0 || o.maxPitch > 127 || o.minPitch > o.maxPitch)
                return "need 0 <= minPitch <= maxPitch <= 127";

            src.want22k = true;
            src.wantMono = false;

            return {};
        }

        std::vector<transcription::Note> notesOf (const juce::var& cmd, const AnalysisSource& src, juce::String& err, NoteExtras& extras)
        {
            const auto mode = cmd.getProperty ("mode", "polyphonic").toString();

            // Drums: onsets per band (own signal processing, no
            // model) as GM notes 36 kick, 38 snare, 42 closed hi-hat,
            // 46 open hi-hat — fits the Drum Kit; sensitivity > 1 finds
            // quieter hits
            if (mode == "drums")
            {
                const auto sens = (double) cmd.getProperty ("sensitivity", 1.0);
                std::vector<transcription::Note> drums;

                // New detector (field test 1d: the old one found 0 snares, kicks
                // half bass crosstalk); grid only for the
                // summary per grid slot — from the source's tempo.
                // sensitivity sets the level floor per instrument (relative to
                // its loudest hit): 1 = -12 dB (no ghost notes), 2 = -24 dB
                // (ghost notes come along), 0.5 = -6 dB (accents only)
                auto t = progress::part (0.0, 0.3, [&] { return analysis::detectTempo (analysis::computeFeatures (src.audio)); });

                // An open hat rings as noise: a bump in its tail reads as a
                // second, quieter hat hit ~90 ms later. Hat hits within 150 ms
                // after an open hat and below 60 % of its strength are its
                // tail (a closed hat that chokes it is struck, not quieter)
                double openAt = -1.0, openStrength = 0.0;

                const auto hits = progress::part (0.3, 1.0, [&]
                {
                    return drumHitsOf (src, t.valid ? t.bpm : 120.0, t.valid && ! t.downbeats.empty() ? t.downbeats.front() : 0.0, t.valid ? t.beatsPerBar : 4, -12.0 * sens);
                });

                for (auto& h : hits)
                {
                    const bool hat = h.note == 42 || h.note == 46;

                    if (hat && openAt >= 0.0 && h.time - openAt < 0.15 && h.strength < 0.6 * openStrength)
                        continue;

                    if (h.note == 46)
                    {
                        openAt = h.time;
                        openStrength = h.strength;
                    }

                    drums.push_back ({ h.time, h.time + 0.1, h.note, 0.3 + 0.7 * h.strength });
                }

                for (auto& n : drums)
                    extras.velocities.push_back (juce::jlimit (1, 127, (int) std::round (127.0 * n.amplitude)));

                return drums;
            }

            // without fake notes in digital silence (field test 1i, like describeVoice)
            auto notes = voice::soundingNotes (transcription::transcribe (src.audio22k, extras.options, err, extras.bends ? &extras.contour : nullptr),
                                               src.audio22k, 22050.0);

            // Decay re-struck at the next onset (plucked note:
            // split notes, in melody the higher decay won)
            voice::joinRingSplits (notes, src.audio22k, 22050.0);

            // Held notes break into fragments (field test 1c: vibrato
            // and swells read as eighth stabs) — merge before the
            // overtone filter, like describeVoice
            if (extras.legato)
                notes = voice::mergedFragments (notes, src.audio22k, 22050.0, extras.merged);

            // Overtones as ghost notes: on the 2nd to 17th partial (octave,
            // twelfth, two octaves, major third, fifth, minor seventh,
            // three octaves above, then rounded to semitones; low
            // plucked, the 9th and 17th come as a note) of a louder note that
            // covers them in time for more than half, and clearly
            // quieter — removed (can be switched off). The plucked note has a strong
            // 7th partial (A4 -> G7). If it starts at the same time (30 ms), is
            // quieter and ends after less than 60 % of the length, that is
            // enough: high partials decay faster (plucked E5 -> E6)
            if (! (bool) cmd.getProperty ("keepHarmonics", false))
            {
                std::vector<transcription::Note> kept;

                auto isPartial = [] (int iv)
                {
                    return iv == 12 || iv == 19 || iv == 24 || iv == 28 || iv == 31 || iv == 34 || iv == 36
                           || iv == 38 || iv == 40 || iv == 42 || iv == 43 || iv == 44 || iv == 46 || iv == 47 || iv == 48 || iv == 49;
                };

                auto covers = [] (const transcription::Note& n, const transcription::Note& m)
                {
                    return juce::jmin (n.end, m.end) - juce::jmax (n.start, m.start) > 0.5 * (n.end - n.start);
                };

                for (auto& n : notes)
                {
                    bool ghost = false;

                    // a partial that several sounding notes share is heard
                    // more strongly — there the activation does not count
                    int fundamentals = 0;

                    for (auto& m : notes)
                        if (isPartial (n.pitch - m.pitch) && covers (n, m))
                            ++fundamentals;

                    for (auto& m : notes)
                    {
                        auto iv = n.pitch - m.pitch;

                        const bool partial = isPartial (iv);
                        const bool dying = std::abs (n.start - m.start) <= 0.03 && n.amplitude < m.amplitude
                                           && n.end - n.start < 0.6 * (m.end - m.start);

                        // on the 2nd to 4th partial the ratio alone does not
                        // separate: a played G4 over C3 comes at 0.72 x the
                        // bass, like an overtone — a played note there has an
                        // activation from 0.48, the overtones of one note up to
                        // 0.46 (the 5th/6th of a high line come stronger: A4 -> E7)
                        const bool lowPartial = iv == 12 || iv == 19 || iv == 24;
                        const bool quieter = n.amplitude < 0.75 * m.amplitude && (! lowPartial || n.amplitude < 0.47 || fundamentals > 1);

                        if (partial && (quieter || dying) && covers (n, m))
                            ghost = true;
                    }

                    if (! ghost)
                        kept.push_back (n);
                }

                notes = kept;
            }

            // Repeated notes heard as one long note; after the overtone
            // filter, which needs the long fundamental to cover its overtones
            voice::splitRepeats (notes, src.audio22k, 22050.0);

            // One voice: sorted by onset; onsets within 30 ms
            // count as simultaneous — of those the highest (melody) or
            // lowest (bass) stays; each note ends where the next begins. So
            // octave jumps are kept and a decaying note does not delete
            // a new one (field test 1: "dropouts" in the bass)
            if (mode != "polyphonic" && ! notes.empty())
            {
                const bool top = mode == "melody";
                std::sort (notes.begin(), notes.end(), [] (auto& a, auto& b) { return a.start < b.start; });
                std::vector<transcription::Note> line;

                for (size_t i = 0; i < notes.size();)
                {
                    auto best = notes[i];
                    size_t j = i + 1;

                    for (; j < notes.size() && notes[j].start - notes[i].start < 0.03; ++j)
                        if (top ? notes[j].pitch > best.pitch : notes[j].pitch < best.pitch)
                            best = notes[j];

                    if (! line.empty() && line.back().end > best.start)
                        line.back().end = best.start;

                    // A note cut by its successor to below 60 ms was a
                    // snippet (attack of the next one) — it gives way
                    if (line.empty() || line.back().end - line.back().start > 0.06)
                        line.push_back (best);
                    else
                        line.back() = best;

                    i = j;
                }

                notes = line;
            }

            // Tied: up to the next onset, 20 ms beyond
            if (extras.legato)
                extras.joined = voice::joinLegato (notes, src.audio22k, 22050.0, 0.02);

            // Nothing in the range: say what sounds outside it (a bass with
            // mode melody, which starts at C3)
            if (notes.empty() && err.isEmpty() && (extras.options.minPitch > 21 || extras.options.maxPitch < 108))
            {
                auto all = extras.options;
                all.minPitch = 21;
                all.maxPitch = 108;
                juce::String ignored;
                int lo = 127, hi = 0;

                for (auto& n : voice::soundingNotes (transcription::transcribe (src.audio22k, all, ignored), src.audio22k, 22050.0))
                    lo = juce::jmin (lo, n.pitch), hi = juce::jmax (hi, n.pitch);

                if (lo <= hi)
                    extras.hint = "no notes from " + voice::noteName (extras.options.minPitch) + " to " + voice::noteName (extras.options.maxPitch)
                                  + ", but the source has notes from " + voice::noteName (lo) + " to " + voice::noteName (hi)
                                  + (lo < extras.options.minPitch ? juce::String::fromUTF8 (" — use mode bass or set minPitch") : juce::String::fromUTF8 (" — set maxPitch"));
            }

            // Velocity from the level at onset instead of the model's activation
            extras.velocities = voice::onsetVelocities (notes, src.audio22k, 22050.0);
            return notes;
        }

        std::vector<transcription::Note> notesFromSource (DawdContext& ctx, const juce::var& cmd, AnalysisSource& src, juce::String& err,
                                                          NoteExtras& extras)
        {
            if ((err = prepareNotes (cmd, src, extras)).isNotEmpty() || (err = loadAnalysisSource (ctx, cmd, src)).isNotEmpty())
                return {};

            return notesOf (cmd, src, err, extras);
        }

        // bends: per note the pitch curve (cents against its semitone); a
        // note with glide starts at the start of the glide
        std::vector<std::vector<std::pair<double, double>>> bendsOf (std::vector<transcription::Note>& notes, const NoteExtras& extras)
        {
            std::vector<std::vector<std::pair<double, double>>> out (notes.size());

            if (! extras.bends)
                return out;

            std::vector<double> onset;

            for (auto& n : notes)
                onset.push_back (n.start);

            for (size_t i = 0; i < notes.size(); ++i)
            {
                double from = notes[i].start;
                out[i] = voice::pitchBends (notes[i], extras.contour, from);

                if (! out[i].empty())
                    notes[i].start = juce::jmax (0.0, juce::jmin (notes[i].start, from));
            }

            // The contour of a note sees neighbours up to two semitones away:
            // its curve ends where such a neighbour starts afterwards (otherwise
            // end and next glide lay twice in the pitch bend)
            for (size_t i = 0; i < notes.size(); ++i)
            {
                if (out[i].empty())
                    continue;

                double cut = notes[i].end;

                for (size_t j = 0; j < notes.size(); ++j)
                    if (j != i && notes[j].start > notes[i].start + 0.05 && std::abs (notes[j].pitch - notes[i].pitch) <= 2)
                        cut = juce::jmin (cut, notes[j].start);

                auto& c = out[i];
                c.erase (std::remove_if (c.begin(), c.end(), [cut] (auto& p) { return p.first >= cut; }), c.end());
                double lo = 1.0e9, hi = -1.0e9;

                for (auto& [t, v] : c)
                    lo = juce::jmin (lo, v), hi = juce::jmax (hi, v);

                if (c.empty() || hi - lo < 15.0)
                    c.clear(), notes[i].start = onset[i];
            }

            return out;
        }

        // A pitch bend applies to the whole channel: only one line (no
        // two notes overlap more than 150 ms — glide and legato may)
        bool singleLine (const std::vector<transcription::Note>& notes)
        {
            for (size_t i = 0; i < notes.size(); ++i)
                for (size_t j = i + 1; j < notes.size(); ++j)
                    if (juce::jmin (notes[i].end, notes[j].end) - juce::jmax (notes[i].start, notes[j].start) > 0.15)
                        return false;

            return true;
        }

        void addLegatoInfo (juce::DynamicObject& o, const NoteExtras& extras)
        {
            if (extras.legato)
            {
                o.setProperty ("fragmentsMerged", extras.merged);
                o.setProperty ("legatoJoined", extras.joined);
            }
        }
    }

    // Audio -> MIDI (read-only): notes from a file or the mix, times in
    // seconds of the source; with a pulse (detectTempo) also in beats from the
    // first downbeat. Up to 2000 notes, plus a summary.
    static juce::var notesResult (const juce::var& cmd, const AnalysisSource& src, NoteExtras& extras)
    {
        juce::String err;
        auto notes = notesOf (cmd, src, err, extras);

        if (err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        const auto bends = bendsOf (notes, extras);
        auto res = resultObj (true);
        auto* o = res.getDynamicObject();
        describeAnalysisSource (*o, src);
        juce::Array<juce::var> list;
        int lo = 127, hi = 0, bent = 0;

        for (size_t i = 0; i < notes.size(); ++i)
        {
            const auto& n = notes[i];
            lo = juce::jmin (lo, n.pitch);
            hi = juce::jmax (hi, n.pitch);
            bent += bends[i].empty() ? 0 : 1;

            if (list.size() >= 2000)
                continue;

            auto no = new juce::DynamicObject();
            no->setProperty ("pitch", n.pitch);
            no->setProperty ("start", round3 (n.start + src.start));
            no->setProperty ("length", round3 (n.end - n.start));
            no->setProperty ("velocity", extras.velocities[i]);

            // [second, cents against the semitone] — time like start
            if (! bends[i].empty())
            {
                juce::Array<juce::var> pts;

                for (auto& [t, c] : bends[i])
                    pts.add (juce::Array<juce::var> { round3 (t + src.start), juce::roundToInt (c) });

                no->setProperty ("bend", pts);
            }

            list.add (juce::var (no));
        }

        o->setProperty ("count", (int) notes.size());
        addLegatoInfo (*o, extras);

        if (extras.bends)
            o->setProperty ("bentNotes", bent);

        if (! notes.empty())
        {
            o->setProperty ("lowest", lo);
            o->setProperty ("highest", hi);
        }

        o->setProperty ("notes", list);

        if (extras.hint.isNotEmpty())
            o->setProperty ("hints", juce::Array<juce::var> { extras.hint });

        if (notes.size() > 2000)
            o->setProperty ("hints", juce::Array<juce::var> { juce::String::fromUTF8 ("more than 2000 notes — only the first 2000 are listed; use start/end or addMidiFromAudio") });

        return res;
    }

    juce::var opAudioToMidi (DawdContext& ctx, const juce::var& cmd)
    {
        const auto shape = cmd.getProperty ("shape", "notes").toString();

        if (shape != "notes" && shape != "chords")
            return resultObj (false, { { "error", "shape must be notes or chords" } });

        if (shape == "chords" && ((bool) cmd.getProperty ("legato", false) || (bool) cmd.getProperty ("bends", false)))
            return resultObj (false, { { "error", "legato and bends apply to shape notes (chords already hold to the next hit)" } });

        if (shape == "chords")
        {
            return analysePlayedChords (ctx, "audioToMidi", cmd, [] (const std::vector<PlayedNote>& played, const juce::var& info)
            {
                const double s0 = (double) info.getProperty ("sourceStart", 0.0);
                juce::Array<juce::var> list;

                for (auto& n : played)
                {
                    auto no = new juce::DynamicObject();
                    no->setProperty ("pitch", n.pitch);
                    no->setProperty ("start", round3 (n.start + s0));
                    no->setProperty ("length", round3 (n.length));
                    no->setProperty ("velocity", n.velocity);
                    list.add (juce::var (no));
                }

                return resultObj (true, { { "shape", "chords" }, { "count", (int) played.size() }, { "notes", list }, { "chords", info } });
            });
        }

        auto source = std::make_shared<AnalysisSource>();
        auto extras = std::make_shared<NoteExtras>();

        auto err = prepareNotes (cmd, *source, *extras);

        if (err.isEmpty())
            err = openAnalysisSource (ctx, cmd, *source);

        if (err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        return runAnalysis (ctx, "audioToMidi", cmd, source, [cmd = cmd.clone(), extras] (AnalysisSource& src) { return notesResult (cmd, src, *extras); });
    }

    // Audio -> MIDI directly into the song: detects the notes (source like
    // audioToMidi) and puts them as a MIDI clip into a section (insertSection,
    // insertTrack like track in addMidiClip, clip start insertStart/insertStartBeat in
    // the section) — notes relative to the start of the source. collect action.
    juce::var opAddMidiFromAudio (DawdContext& ctx, const juce::var& cmd)
    {
        auto sectionName = cmd.getProperty ("insertSection", {}).toString();
        auto* section = findSection (*ctx.edit, sectionName);

        if (section == nullptr)
            return resultObj (false, { { "error", sectionName.isEmpty() ? juce::String ("need insertSection (the section to put the clip in)")
                                                                         : "no such section: " + sectionName } });

        const auto shape = cmd.getProperty ("shape", "notes").toString();

        if (shape != "notes" && shape != "chords")
            return resultObj (false, { { "error", "shape must be notes or chords" } });

        // Via addMidiClip, so that track/lane rules, trimming and the action
        // run exactly the same
        juce::Array<juce::var> list;
        juce::var chordInfo;
        int count = 0;
        NoteExtras extras;
        std::vector<std::vector<std::pair<double, double>>> bends;
        std::vector<double> starts;
        bool line = false;
        const double bendRange = (double) cmd.getProperty ("bendRange", 2.0);

        if (bendRange < 1.0 || bendRange > 48.0)
            return resultObj (false, { { "error", "bendRange must be 1..48 semitones (the synth's pitch-bend range, default 2)" } });

        if (shape == "chords")
        {
            std::vector<PlayedNote> played;

            if (auto e = playedChords (ctx, cmd, played, chordInfo); e.isNotEmpty())
                return resultObj (false, { { "error", e } });

            for (auto& n : played)
            {
                auto no = new juce::DynamicObject();
                no->setProperty ("pitch", n.pitch);
                no->setProperty ("start", n.start);
                no->setProperty ("length", n.length);
                no->setProperty ("velocity", n.velocity);
                list.add (juce::var (no));
            }

            count = (int) played.size();
        }
        else
        {
            AnalysisSource src;
            juce::String err;
            auto notes = notesFromSource (ctx, cmd, src, err, extras);

            if (err.isNotEmpty())
                return resultObj (false, { { "error", err } });

            if (notes.empty())
                return resultObj (false, { { "error", extras.hint.isNotEmpty() ? extras.hint : juce::String ("no notes found in the source") } });

            bends = bendsOf (notes, extras);

            for (size_t i = 0; i < notes.size(); ++i)
            {
                const auto& n = notes[i];
                auto no = new juce::DynamicObject();
                no->setProperty ("pitch", n.pitch);
                no->setProperty ("start", juce::jmax (0.0, n.start));
                no->setProperty ("length", juce::jmax (0.01, n.end - n.start));
                no->setProperty ("velocity", extras.velocities[i]);
                list.add (juce::var (no));
            }

            count = (int) notes.size();
            line = singleLine (notes);
            starts.clear();

            for (auto& n : notes)
                starts.push_back (juce::jmax (0.0, n.start));
        }

        auto add = new juce::DynamicObject();
        add->setProperty ("track", cmd.getProperty ("insertTrack", -1));
        add->setProperty ("section", sectionName);

        if (cmd.hasProperty ("insertStart"))
            add->setProperty ("start", cmd.getProperty ("insertStart", 0.0));

        // Clip position in beats, notes in seconds: addMidiClip rejects mixing
        // (field test 1d) — here it is wanted, the position is converted
        if (cmd.hasProperty ("insertStartBeat"))
        {
            auto* sec = findSection (*ctx.edit, sectionName);

            if (sec == nullptr)
                return resultObj (false, { { "error", "no such section: " + sectionName } });

            const double s0 = sec->getPosition().getStart().inSeconds();
            add->setProperty ("start", beatsToSeconds (*ctx.edit, s0, (double) cmd.getProperty ("insertStartBeat", 0.0)));
        }

        add->setProperty ("notes", list);

        if (cmd.hasProperty ("name"))
            add->setProperty ("name", cmd.getProperty ("name", {}));

        if (cmd.hasProperty ("newLane"))
            add->setProperty ("newLane", cmd.getProperty ("newLane", {}));

        auto r = opAddMidiClip (ctx, juce::var (add));

        if ((bool) r.getProperty ("ok", false))
        {
            auto* ro = r.getDynamicObject();
            ro->setProperty ("transcribed", count);
            addLegatoInfo (*ro, extras);

            if (shape == "chords")
                ro->setProperty ("chords", chordInfo);

            // Pitch bend into the clip (one line, one channel): bend points of the
            // notes, a note without bend resets to the center
            if (extras.bends)
            {
                const double clipStart = (double) r.getProperty ("start", 0.0);
                juce::Array<juce::var> pts;
                int last = 0, bent = 0;
                const double clipLength = (double) r.getProperty ("length", 0.0);
                auto add = [&] (double t, int v)
                {
                    if (t >= clipLength - 0.001)
                        return;

                    auto p = new juce::DynamicObject();
                    p->setProperty ("beat", secondsToBeats (*ctx.edit, clipStart, juce::jmax (0.0, t)));
                    p->setProperty ("value", v);
                    pts.add (juce::var (p));
                    last = v;
                };

                for (size_t i = 0; line && i < bends.size(); ++i)
                {
                    if (bends[i].empty())
                    {
                        if (last != 0)
                            add (starts[i], 0);

                        continue;
                    }

                    ++bent;

                    for (auto& [t, c] : bends[i])
                        add (t, juce::jlimit (-8192, 8191, juce::roundToInt (c / (100.0 * bendRange) * 8192.0)));
                }

                ro->setProperty ("bentNotes", bent);

                if (! line)
                    ro->setProperty ("hints", juce::Array<juce::var> { juce::String::fromUTF8 ("pitch bends not written: notes overlap (a bend moves every note on the channel) — use mode melody or bass for one line") });
                else if (! pts.isEmpty())
                {
                    auto sc = new juce::DynamicObject();
                    sc->setProperty ("track", r.getProperty ("track", -1));
                    sc->setProperty ("name", r.getProperty ("name", {}));
                    sc->setProperty ("controller", "pitchBend");
                    sc->setProperty ("points", pts);
                    auto br = opSetControllers (ctx, juce::var (sc));

                    if (! (bool) br.getProperty ("ok", false))
                        return resultObj (false, { { "error", "clip added, pitch bends failed: " + br.getProperty ("error", {}).toString() } });

                    ro->setProperty ("pitchBendPoints", pts.size());
                    ro->setProperty ("bendRange", bendRange);
                }
            }

            // Drums onto a new track: it plays the built-in Drum Kit at once
            // (the notes are in its GM layout) and is called "Drums" if that
            // name is free — after the clip, so a failed clip leaves no track
            if (cmd.getProperty ("mode", {}).toString() == "drums" && (int) cmd.getProperty ("insertTrack", -1) < 0)
            {
                const auto group = (int) r.getProperty ("laneOf", -1);
                auto pick = new juce::DynamicObject();
                pick->setProperty ("track", group);
                pick->setProperty ("instrument", "Drum Kit");
                auto pr = opPickInstrument (ctx, juce::var (pick));

                if (! (bool) pr.getProperty ("ok", false))
                    return resultObj (false, { { "error", "clip added, Drum Kit failed: " + pr.getProperty ("error", {}).toString() } });

                ro->setProperty ("instrument", "Drum Kit");

                if (checkTrackName (*ctx.edit, group, "Drums").isEmpty())
                {
                    auto rn = new juce::DynamicObject();
                    rn->setProperty ("track", group);
                    rn->setProperty ("name", "Drums");

                    if ((bool) opRenameTrack (ctx, juce::var (rn)).getProperty ("ok", false))
                        ro->setProperty ("trackName", "Drums");
                }
            }
        }

        return r;
    }
}


namespace dawd
{
    namespace
    {
        // stems from findRepeats: the folder as text (<name>.wav in it) or
        // the files one by one — {drums: file, …} or the stems from jobStatus
        // [{stem, file}]. Field test 1l: an agent gave the object, the
        // answer named "Object 0x…" as the folder.
        juce::String stemFiles (const juce::var& v, std::map<juce::String, juce::File>& out)
        {
            const char* names[] = { "drums", "bass", "other", "vocals" };

            if (v.isString())
            {
                for (auto* name : names)
                    if (auto file = juce::File (v.toString()).getChildFile (juce::String (name) + ".wav"); file.existsAsFile())
                        out[name] = file;

                return {};
            }

            std::map<juce::String, juce::String> given;

            if (auto* o = v.getDynamicObject())
                for (auto& p : o->getProperties())
                    given[p.name.toString()] = p.value.toString();
            else if (auto* a = v.getArray())
                for (auto& e : *a)
                    given[e.getProperty ("stem", {}).toString()] = e.getProperty ("file", {}).toString();

            for (auto* name : names)
                if (given.count (name))
                {
                    if (! juce::File::isAbsolutePath (given[name]) || ! juce::File (given[name]).existsAsFile())
                        return "no such stem file: " + given[name] + " (" + name + ")";

                    out[name] = juce::File (given[name]);
                }

            if (out.empty())
                return juce::String::fromUTF8 ("stems: a folder with drums/bass/other/vocals.wav, {drums: file, bass: file, …} or the stems of jobStatus [{stem, file}]");

            return {};
        }
    }

    // findRepeats {file, start, end, bpm?, firstDownbeat?, beatsPerBar?,
    // limit?, stems?}: where in the whole song the part start..end comes back
    // (chords per beat, cosine over the length of the part), and with stems
    // (folder of the stems of the whole song) per match, which stems
    // play, plus spots where a stem plays alone — there
    // its instruments are exposed. Pop repeats parts and patterns: the chorus
    // comes several times, an instrument stands alone in the intro (field test 1f:
    // in the intro of the reference song the other stem plays 14 s alone,
    // pad and lead synth without drums and bass).
    // Stems of findRepeats: other and bass for the chords, all for who plays
    struct RepeatStems
    {
        std::vector<std::unique_ptr<AnalysisSource>> harmonic;
        std::map<juce::String, std::unique_ptr<juce::AudioFormatReader>> readers;
    };

    // whole: the command without start/end (the source is the whole file); the
    // part is ts..te
    static juce::var repeatsResult (const juce::var& whole, const AnalysisSource& src, double ts, double te, const RepeatStems& files)
    {
        const auto f = progress::part (0.0, 0.4, [&] { return analysis::computeFeatures (src.audio); });
        analysis::TempoResult g;
        juce::String gridFrom;

        if (auto err = analysisGrid (whole, src, f, g, gridFrom); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (! g.valid || g.beats.size() < 16)
            return resultObj (false, { { "error", juce::String::fromUTF8 ("no beat grid found — give bpm and firstDownbeat") } });

        // Chords from other + bass if stems exist
        std::vector<analysis::Features> harmonic;

        for (size_t i = 0; i < files.harmonic.size(); ++i)
        {
            const double from = 0.5 + 0.4 * (double) i / (double) files.harmonic.size();
            auto& stem = *files.harmonic[i];
            progress::part (from, from + 0.05, [&] { loadOpened (stem); });
            harmonic.push_back (progress::part (from + 0.05, from + 0.2, [&] { return analysis::computeFeatures (stem.audio); }));
        }

        if (harmonic.empty())
            harmonic.push_back (f);

        // Chords and level per beat
        const size_t nb = g.beats.size() - 1;
        std::vector<std::array<double, 12>> chroma (nb);
        std::vector<double> level (nb, -120.0);

        for (size_t i = 0; i < nb; ++i)
        {
            const auto a = (size_t) (g.beats[i] * f.chromaFps), b = juce::jmin (f.chroma.size(), (size_t) (g.beats[i + 1] * f.chromaFps));
            double e = 0.0, norm = 0.0;

            for (auto& h : harmonic)
                for (size_t k = (size_t) (g.beats[i] * h.chromaFps); k < juce::jmin (h.chroma.size(), (size_t) (g.beats[i + 1] * h.chromaFps)); ++k)
                    for (size_t c = 0; c < 12; ++c)
                        chroma[i][c] += h.chroma[k][c] * h.chromaEnergy[k];

            for (size_t k = a; k < b; ++k)
                e += f.chromaEnergy[k];

            for (auto v : chroma[i])
                norm += v * v;

            norm = std::sqrt (norm);

            for (auto& v : chroma[i])
                v = norm > 1.0e-12 ? v / norm : 0.0;

            level[i] = b > a ? 10.0 * std::log10 (e / (double) (b - a) + 1.0e-12) : -120.0;
        }

        // Subtract the key profile: a song in one key sounds similar in the
        // pitch classes everywhere (typically 0.93) — what counts is the
        // chord progression, not the key
        {
            std::array<double, 12> mean {};
            int n = 0;

            for (size_t i = 0; i < nb; ++i)
                if (level[i] > -60.0)
                {
                    for (size_t c = 0; c < 12; ++c)
                        mean[c] += chroma[i][c];

                    ++n;
                }

            for (auto& v : mean)
                v /= juce::jmax (1, n);

            for (auto& ch : chroma)
            {
                double norm = 0.0;

                for (size_t c = 0; c < 12; ++c)
                    norm += (ch[c] - mean[c]) * (ch[c] - mean[c]);

                norm = std::sqrt (norm);

                for (size_t c = 0; c < 12; ++c)
                    ch[c] = norm > 1.0e-9 ? (ch[c] - mean[c]) / norm : 0.0;
            }
        }

        size_t i0 = 0, i1 = 0;

        while (i0 < nb && g.beats[i0] < ts - 0.05)
            ++i0;

        i1 = i0;

        while (i1 + 1 < nb && g.beats[i1 + 2] <= te + 0.05)
            ++i1;

        const size_t L = i1 >= i0 ? i1 - i0 + 1 : 0;

        if (L < 4 || i0 + L > nb)
            return resultObj (false, { { "error", juce::String::fromUTF8 ("the beat grid does not cover the part (fewer than 4 beats — an intro without drums has no detectable beats): give bpm and firstDownbeat") } });

        double targetLevel = 0.0;

        for (size_t i = 0; i < L; ++i)
            targetLevel += level[i0 + i] / (double) L;

        std::vector<std::pair<double, size_t>> sims;

        for (size_t k = 0; k + L <= nb; ++k)
        {
            double s = 0.0;

            for (size_t i = 0; i < L; ++i)
            {
                double dot = 0.0;

                for (size_t c = 0; c < 12; ++c)
                    dot += chroma[k + i][c] * chroma[i0 + i][c];

                s += dot;
            }

            sims.push_back ({ s / (double) L, k });
        }

        std::sort (sims.begin(), sims.end(), [] (auto& a, auto& b) { return a.first > b.first; });
        const int limit = juce::jlimit (1, 20, (int) whole.getProperty ("limit", 5));

        // Typical similarity (median over all positions) and spread: a
        // repeat lies 2.5 spreads above it (at least 0.3)
        const double typical = sims[sims.size() / 2].first;
        double spread = 0.0;

        for (auto& [sv, k] : sims)
            spread += (sv - typical) * (sv - typical);

        spread = std::sqrt (spread / (double) sims.size());
        const double needed = whole.hasProperty ("minSimilarity") ? (double) whole.getProperty ("minSimilarity", 0.5)
                                                             : juce::jmax (0.3, typical + 2.5 * spread);
        std::vector<std::pair<double, size_t>> picks;

        for (auto& [s, k] : sims)
        {
            if ((int) picks.size() >= limit || s < needed)
                break;

            if ((size_t) std::abs ((long) k - (long) i0) < L / 2)
                continue;

            bool overlaps = false;

            for (auto& p : picks)
                overlaps = overlaps || (size_t) std::abs ((long) k - (long) p.second) < L / 2;

            if (! overlaps)
                picks.push_back ({ s, k });
        }

        std::sort (picks.begin(), picks.end(), [] (auto& a, auto& b) { return a.second < b.second; });

        // Stems: level per stem and range
        const auto& stems = files.readers;

        auto rmsDb = [] (juce::AudioFormatReader& r, double a, double b)
        {
            const auto s0 = (juce::int64) (a * r.sampleRate), n = (juce::int64) ((b - a) * r.sampleRate);

            if (n <= 0 || s0 >= r.lengthInSamples)
                return -120.0;

            juce::AudioBuffer<float> buf ((int) r.numChannels, (int) std::min<juce::int64> (n, r.lengthInSamples - s0));
            r.read (&buf, 0, buf.getNumSamples(), s0, true, true);
            double q = 0.0;

            for (int c = 0; c < buf.getNumChannels(); ++c)
                for (int i = 0; i < buf.getNumSamples(); ++i)
                    q += (double) buf.getSample (c, i) * buf.getSample (c, i);

            return 10.0 * std::log10 (q / juce::jmax (1.0, (double) buf.getNumSamples() * buf.getNumChannels()) + 1.0e-12);
        };

        auto playing = [&] (double a, double b)
        {
            juce::StringArray out;
            double top = -120.0;
            std::map<juce::String, double> lv;

            for (auto& [name, r] : stems)
                top = juce::jmax (top, lv[name] = rmsDb (*r, a, b));

            for (auto& [name, v] : lv)
                if (v > -45.0 && v > top - 25.0)
                    out.add (name);

            return out;
        };

        auto range = [&] (size_t k, double sim)
        {
            const double a = g.beats[k] + src.start, b = g.beats[k + L] + src.start;
            auto o = new juce::DynamicObject();
            o->setProperty ("start", round3 (a));
            o->setProperty ("end", round3 (b));

            if (sim >= 0.0)
                o->setProperty ("similarity", round2 (sim));

            double lv = 0.0;

            for (size_t i = 0; i < L; ++i)
                lv += level[k + i] / (double) L;

            o->setProperty ("levelDb", round1 (lv - targetLevel));

            if (! stems.empty())
                o->setProperty ("playing", juce::var (playing (a, b)));

            return juce::var (o);
        };

        juce::Array<juce::var> repeats;

        for (auto& [s, k] : picks)
            repeats.add (range (k, s));

        auto res = resultObj (true, { { "file", src.file }, { "bpm", round1 (g.bpm) }, { "gridFrom", gridFrom },
                                      { "part", range (i0, -1.0) }, { "repeats", repeats },
                                      { "typicalSimilarity", round2 (typical) } });
        auto* o = res.getDynamicObject();
        juce::StringArray hints;

        if (repeats.isEmpty())
            hints.add (juce::String::fromUTF8 ("no other place with clearly the same chords (similarity well above the song's typical ") + juce::String (typical, 2) + juce::String::fromUTF8 (") — the part is unique in the song"));
        else
            hints.add (juce::String (repeats.size()) + juce::String::fromUTF8 (" place(s) with the same chords — analyse them too: fewer instruments or another take show what the part contains (patterns repeat, instruments enter one by one)"));

        // Stems alone: ranges (>= 4 s) without the other stems
        if (! stems.empty())
        {
            juce::Array<juce::var> exposed;
            const double win = 1.0;

            for (auto& [name, r] : stems)
            {
                double runStart = -1.0;

                for (double t = 0.0; t + win <= src.end + 1.0e-6; t += win)
                {
                    progress::at (0.9 + 0.1 * t / src.end);
                    const auto p = playing (t, t + win);
                    const bool alone = p.size() == 1 && p[0] == name;

                    if (alone && runStart < 0.0)
                        runStart = t;

                    if ((! alone || t + 2.0 * win > src.end) && runStart >= 0.0)
                    {
                        const double runEnd = alone ? t + win : t;

                        if (runEnd - runStart >= 4.0)
                        {
                            auto e = new juce::DynamicObject();
                            e->setProperty ("stem", name);
                            e->setProperty ("start", round3 (runStart));
                            e->setProperty ("end", round3 (runEnd));
                            exposed.add (juce::var (e));
                            hints.add (juce::String::fromUTF8 ("the ") + name + " stem plays alone at " + juce::String (runStart, 1) + juce::String::fromUTF8 ("–")
                                       + juce::String (runEnd, 1) + juce::String::fromUTF8 (" s — its instruments are exposed there: describe them in that range (describeVoice/describeTimbre with start/end on the stem), and pass that range as exposed to describeLayers for your part — in the full mix the model may merge instruments that are separate there; take register and voicing of the part from there (the full mix hides the low voices)"));
                        }

                        runStart = -1.0;
                    }
                }
            }

            o->setProperty ("exposed", exposed);
        }

        o->setProperty ("hints", juce::var (hints));
        return res;
    }

    juce::var opFindRepeats (DawdContext& ctx, const juce::var& cmd)
    {
        if (! cmd.hasProperty ("file") || ! cmd.hasProperty ("start") || ! cmd.hasProperty ("end"))
            return resultObj (false, { { "error", "need file, start and end (the part to look for)" } });

        const double ts = (double) cmd.getProperty ("start", 0.0), te = (double) cmd.getProperty ("end", 0.0);

        if (te < ts + 2.0)
            return resultObj (false, { { "error", "the part must be at least 2 s long" } });

        std::map<juce::String, juce::File> stemFile;

        if (cmd.hasProperty ("stems"))
            if (auto err = stemFiles (cmd.getProperty ("stems", {}), stemFile); err.isNotEmpty())
                return resultObj (false, { { "error", err } });

        auto whole = cmd.clone();
        whole.getDynamicObject()->removeProperty ("start");
        whole.getDynamicObject()->removeProperty ("end");
        auto source = std::make_shared<AnalysisSource>();
        auto& src = *source;

        if (auto err = openAnalysisSource (ctx, whole, src); err.isNotEmpty())
            return resultObj (false, { { "error", err } });

        if (te > src.end + 0.01)
            return resultObj (false, { { "error", "end is beyond the file (" + juce::String (src.end, 3) + " s)" } });

        // Part = (almost) whole song: no repeat fits next to it
        // (field test 2: 0-219 s gave only "no other place … unique")
        if (te - ts > 0.5 * (src.end - src.start))
            return resultObj (false, { { "error", "the part (" + juce::String (ts, 1) + "-" + juce::String (te, 1) + " s) is more than half of the "
                                                    + juce::String (src.end - src.start, 1) + juce::String::fromUTF8 (" s file — no repeat fits beside it; pass start/end of one part (a section from analyzeStructure)") } });

        // Chords from other + bass if stems exist: the vocals change
        // between the repeats and blur the comparison
        auto stems = std::make_shared<RepeatStems>();

        for (auto* name : { "other", "bass" })
            if (stemFile.count (name))
            {
                auto spec = juce::var (new juce::DynamicObject());
                spec.getDynamicObject()->setProperty ("file", stemFile[name].getFullPathName());
                auto stem = std::make_unique<AnalysisSource>();

                if (openAnalysisSource (ctx, spec, *stem).isEmpty())
                    stems->harmonic.push_back (std::move (stem));
            }

        // Stems: level per stem and range
        if (cmd.hasProperty ("stems"))
        {
            for (auto& [name, file] : stemFile)
                if (auto* r = ctx.engine->getAudioFileFormatManager().readFormatManager.createReaderFor (file))
                    stems->readers[name].reset (r);

            const auto where = stemFile.empty() ? juce::File (cmd.getProperty ("stems", {}).toString()) : stemFile.begin()->second.getParentDirectory();

            if (stems->readers.empty())
                return resultObj (false, { { "error", "no stems in " + where.getFullPathName() + juce::String::fromUTF8 (" (drums/bass/other/vocals.wav of the whole song — separateStems {file} without start/end)") } });
        }

        return runAnalysis (ctx, "findRepeats", cmd, source, [whole, ts, te, stems] (AnalysisSource& src) { return repeatsResult (whole, src, ts, te, *stems); });
    }
}
