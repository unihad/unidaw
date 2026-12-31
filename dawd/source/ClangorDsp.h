#pragma once

// Signal path of the built-in "Clangor" (tremolo, ring modulator and
// frequency shifter in one) without engine or JUCE dependencies (the plugin
// in Clangor.cpp wraps it; an offline harness can run it on raw samples).
//
//   in -> 2x up -> low cut -> + regen -> phase splitter -> i, q
//      -> i * cos + side * q * sin -> 2x down -> out
//
// Morph goes from amplitude modulation (0) over ring modulation (0.5) to a
// single sideband (1). The carrier runs through a soft curve (Edge: sine to
// almost square). Three sources make the carrier:
//
//   tone    an oscillator from -5 to 5 kHz, turned apart for the two sides
//   radio   the signal sits on a high carrier, goes through a band around
//           the dial and is received again, by its envelope or in sync; the
//           way back starts at the transmitter, not at the output
//   follow  the signal itself, mixed with its own level (Body)
//   key     the same with the second input; silent without one
//
// The numbers in Tuning are fitted jointly over all settings.

#include "FrequencyShift.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace dawd::clangor
{
    using shift::pi;

    enum class Source { tone, radio, follow, key };

    // Settings of the knobs
    struct Settings
    {
        Source source = Source::tone;
        double morph = 0.5;            // 0 AM .. 0.5 ring .. 1 single sideband
        double edge = 0.0;             // 0..1
        double regen = 0.0;            // 0..1
        double blend = 1.0;            // 0 dry .. 1 wet
        // tone
        double shiftHz = 0.0;          // -5000..5000
        double guard = 0.0;            // 0..1: low cut that rises with the shift
        double turn = 0.0;             // degrees between the carriers of the sides, -90..90
        // radio
        double stationHz = 26600.0;    // carrier
        double dial = 0.0;             // octaves of the receiver from the station
        double band = 1.05;            // octaves
        bool sync = false;             // receiver: envelope, or multiplied with a carrier of its own
        bool squelch = false;          // shuts without a signal (sync only)
        // follow and key
        bool focusOn = false;
        double focusHz = 800.0;        // band pass in front of the carrier
        double body = 0.5;             // 0 the signal .. 1 its level alone
        double hold = 0.5;             // 0..1, attack and release of the level
    };

    // Numbers that a fit may move
    struct Tuning
    {
        double driveLow = 0.5, driveSpan = 13.5;
        double lowCutHz = 8.2, guardHz = 200.0;
        double loopGain = 0.8999, loopLow = 0.3169, loopLast = 0.3926, loopCutHz = 20.0;
        double air = 0.0827;
        double focusQ = 0.32;
        double envelopeGain = 2.3, syncGain = 3.77, envelopeLoad = 1.77, syncLoad = 2.09;
        double detector = 0.512, offsetHz = 42.5, loadAttackMs = 0.84, syncReleaseMs = 16.4, loadReleaseMs = 38.0;
        double bandScale = 1.057, narrowGain = 0.978, narrowOctaves = 0.516, sentCarrier = 0.942, sentEdge = 3.0, sentTilt = 0.5;
        double biasGain = 0.883, biasMs = 26.8, biasAttackMs = 2.0, biasReleaseMs = 21.3, syncTop = 35000.0, syncAir = 3.2, envelopeAir = 0.0, hiss = 3.0e-4, loopHiss = 0.19, loopHissCurve = 1.95, squelchAt = 2.0e-4, squelchMs = 22.0;
        double attackMs = 1.0, attackSpan = 41.0, releaseMs = 2.0, releaseSpan = 2250.0;
    };

    inline Tuning& tuning()
    {
        static Tuning t;
        return t;
    }

    // Halfband filter for the 2x way up and down: seven coefficients on each
    // side of the middle, everything between them is zero
    class Halfband
    {
    public:
        static constexpr int reach = 13;            // samples at the double rate
        static constexpr int latencySamples = reach;  // both ways together, at the single rate

        void reset() { *this = {}; }

        // Two samples at the double rate for one that comes in
        std::array<double, 2> up (double x)
        {
            for (size_t i = in.size() - 1; i > 0; --i)
                in[i] = in[i - 1];

            in[0] = x;
            double y = 0.0;

            for (size_t k = 0; k < side.size(); ++k)
                y += side[k] * (in[6 - k] + in[7 + k]);

            return { 2.0 * y, in[6] };
        }

        double down (std::array<double, 2> x)
        {
            for (size_t i = odd.size() - 1; i > 0; --i)
            {
                odd[i] = odd[i - 1];
                even[i] = even[i - 1];
            }

            odd[0] = x[0];
            even[0] = x[1];
            double y = 0.5 * even[7];

            // the taps around the middle sit on the other phase
            for (size_t k = 0; k < side.size(); ++k)
                y += side[k] * (odd[6 - k] + odd[7 + k]);

            return y;
        }

    private:
        static constexpr std::array<double, 7> side { 0.3136, -0.0929, 0.0438, -0.0214, 0.0097, -0.0038, 0.0010 };
        std::array<double, 14> in {}, odd {}, even {};
    };

    // One pole low pass; what it leaves out is the high pass
    struct OnePole
    {
        double g = 0.0, s = 0.0;

        void set (double hz, double rate)
        {
            const double w = std::tan (pi * std::min (hz, 0.49 * rate) / rate);
            g = w / (1.0 + w);
        }

        double low (double x)
        {
            const double v = (x - s) * g, y = v + s;
            s = y + v;
            return y;
        }

        double high (double x) { return x - low (x); }
    };

    // Makes white noise fall by 3 dB per octave between about 500 Hz and
    // 50 kHz, where the stations are; its level is 1 at 5 kHz
    struct Pink
    {
        std::array<OnePole, 4> parts;

        void set (double rate)
        {
            for (size_t n = 0; n < parts.size(); ++n)
                parts[n].set (corners[n], rate);
        }

        double process (double x)
        {
            double y = 0.0;

            for (size_t n = 0; n < parts.size(); ++n)
                y += gains[n] * parts[n].low (x);

            return y;
        }

    private:
        static constexpr std::array<double, 4> corners { 400.0, 2000.0, 10000.0, 50000.0 }, gains { 3.1156, 0.8286, 0.3221, 0.3202 };
    };

    // Two-pole filter (state variable), low or band pass with a peak of 1
    struct TwoPole
    {
        double a1 = 1.0, a2 = 0.0, a3 = 0.0, k = 1.0, s1 = 0.0, s2 = 0.0;

        void set (double hz, double rate, double q)
        {
            const double g = std::tan (pi * std::min (hz, 0.47 * rate) / rate);
            k = 1.0 / q;
            a1 = 1.0 / (1.0 + g * (g + k));
            a2 = g * a1;
            a3 = g * a2;
        }

        // band pass, low pass
        std::pair<double, double> process (double x)
        {
            const double v3 = x - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
            s1 = 2.0 * v1 - s1;
            s2 = 2.0 * v2 - s2;
            return { k * v1, v2 };
        }
    };

    // Multiplier like a ring of four diodes: the difference of two softened
    // rectifiers, one for carrier + signal and one for carrier - signal. The
    // smaller of the two inputs sets the output, so both of them saturate.
    // Edge turns the soft corner into a hard one; the level stays even.
    struct Ring
    {
        double drive = 0.0, square = 0.0, gain = 0.0;

        void set (double corner)
        {
            drive = corner;
            square = drive * drive;
            gain = std::sqrt (1.0 + 0.5 * square) * 2.0;
        }

        double process (double signal, double carrier) const
        {
            const double a = carrier + signal, b = carrier - signal;
            // the difference of the roots, written without cancellation
            return gain * carrier * signal / (std::sqrt (1.0 + square * a * a) + std::sqrt (1.0 + square * b * b));
        }

        // Mean of the soft rectifier sqrt (1 + square * x * x) between two
        // inputs: the difference of its integral over their distance
        double mean (double from, double to) const
        {
            const double first = std::sqrt (1.0 + square * from * from), second = std::sqrt (1.0 + square * to * to), way = to - from;

            if (std::abs (way) < 1.0e-5)
                return 0.5 * (first + second);

            return 0.5 * (to * second - from * first + std::log ((drive * to + second) / (drive * from + first)) / drive) / way;
        }

        // The same as a mean over the straight way from the last inputs (carrier
        // + signal, carrier - signal): the overtones of a high carrier fold back less
        double process (double signal, double carrier, std::array<double, 2>& last) const
        {
            const double a = carrier + signal, b = carrier - signal;
            const double y = gain / (4.0 * square) * (mean (last[0], a) - mean (last[1], b));
            last = { a, b };
            return y;
        }
    };

    class Processor
    {
    public:
        static constexpr int latencySamples = Halfband::latencySamples;

        void prepare (double sampleRate)
        {
            rate = 2.0 * sampleRate;
            control = std::max (1, (int) std::lround (32.0 * sampleRate / 44100.0));
            reset();
        }

        // turns: where the carrier starts
        void reset (double turns = 0.0, double receiverTurns = 0.0)
        {
            uint32_t seed = 1;

            for (auto& c : channels)
            {
                c = {};
                c.path.splitter.prepare (rate);
                c.path.keySplitter.prepare (rate);
                c.path.seed = seed;
                c.path.airSeed = seed + 104729;
                seed += 7919;
            }

            tone.reset (turns);
            station.reset();
            receiver.reset (receiverTurns);
            fill = 0;
            fresh = true;
        }

        void setSettings (const Settings& s) { settings = s; }

        // key: the second input for Source::key, or nullptr
        void process (float* const* data, int numChannels, int numSamples, const float* const* key = nullptr)
        {
            const int chans = std::min (numChannels, (int) channels.size());

            for (int n = 0; n < numSamples; ++n)
            {
                if (fill == 0)
                    update();

                if (++fill == control)
                    fill = 0;

                std::array<std::array<double, 2>, 2> in {}, keys {}, out {};

                for (int c = 0; c < chans; ++c)
                {
                    in[(size_t) c] = channels[(size_t) c].signal.up (data[c][n]);

                    if (key != nullptr)
                        keys[(size_t) c] = channels[(size_t) c].keySignal.up (key[c][n]);
                }

                for (size_t half = 0; half < 2; ++half)
                {
                    now.slide (goal, coefficient);
                    const double at = tone.advance (now.shiftHz / rate);
                    const double stationAt = station.advance (now.stationHz / rate), receiverAt = receiver.advance (now.receiverHz / rate);

                    for (int c = 0; c < chans; ++c)
                    {
                        auto& ch = channels[(size_t) c];
                        const double x = in[(size_t) c][half];
                        const double y = run (ch.path, x, c == 0 ? 1.0 : -1.0, key != nullptr ? &keys[(size_t) c][half] : nullptr, at, stationAt, receiverAt);
                        out[(size_t) c][half] = now.dry * x + now.wet * y;
                    }
                }

                for (int c = 0; c < chans; ++c)
                    data[c][n] = (float) channels[(size_t) c].signal.down (out[(size_t) c]);
            }
        }

    private:
        // What the signal passes at the double rate; the loop runs it twice per sample
        struct Path
        {
            shift::PhaseSplitter splitter, keySplitter;
            OnePole lowCut, loopCut, offset;
            TwoPole focus, bandFirst, detectorA, detectorB;
            double loop = 0.0, back = 0.0, lastWet = 0.0, lastOut = 0.0, level = 0.0, load = 0.0;
            double biasFirst = 0.0, biasSecond = 0.0, bias = 0.0, hiss = 0.0, open = 0.0, sent = 0.0, heardFirst = 0.0, heard = 0.0, lastSent = 0.0;
            std::array<double, 2> ringI {}, ringQ {};
            uint32_t seed = 1, airSeed = 1;
            Pink air;
            std::array<shift::Pair, 3> lastPairs;   // the newest first
        };

        struct Channel
        {
            Halfband signal, keySignal;
            Path path;
        };

        // Everything that slides
        struct Values
        {
            double shiftHz = 0.0, turn = 0.0, lean = 0.0, scale = 1.0, side = 0.0, regen = 0.0, makeUp = 1.0;
            double dry = 0.0, wet = 1.0, stationHz = 0.0, receiverHz = 0.0, body = 0.0, push = 1.0, even = 1.0, airHiss = 0.0;

            void slide (const Values& to, double f)
            {
                const auto go = [f] (double& a, double b) { a += (b - a) * f; };
                go (shiftHz, to.shiftHz);
                go (turn, to.turn);
                go (lean, to.lean);
                go (scale, to.scale);
                go (side, to.side);
                go (regen, to.regen);
                go (makeUp, to.makeUp);
                go (dry, to.dry);
                go (wet, to.wet);
                go (stationHz, to.stationHz);
                go (receiverHz, to.receiverHz);
                go (body, to.body);
                go (push, to.push);
                go (even, to.even);
                go (airHiss, to.airHiss);
            }
        };

        void update()
        {
            const auto& s = settings;
            const auto& t = tuning();
            const double morph = std::clamp (s.morph, 0.0, 1.0), under = std::max (0.0, 1.0 - 2.0 * morph), over = std::max (0.0, 2.0 * morph - 1.0);
            goal.lean = under * under;
            goal.scale = 1.0 - 0.5 * under * under;
            goal.side = over * over;
            goal.shiftHz = std::clamp (s.shiftHz, -5000.0, 5000.0);
            goal.turn = s.turn / 720.0;
            const double regen = std::clamp (s.regen, 0.0, 1.0);
            goal.regen = t.loopGain * regen * regen;
            // as loud at every sample rate
            goal.airHiss = t.loopHiss * std::pow (goal.regen, t.loopHissCurve) * std::sqrt (rate / 88200.0);
            // a loop around one sideband adds up at many frequencies: even it out
            goal.makeUp = s.source == Source::radio ? 1.0 : std::sqrt (1.0 - goal.regen * goal.regen * goal.side);
            const double mix = std::clamp (s.blend, 0.0, 1.0);
            goal.dry = std::sqrt (1.0 - mix);
            goal.wet = std::sqrt (mix);
            goal.stationHz = s.stationHz;
            goal.receiverHz = std::min (s.stationHz * std::exp2 (s.dial), 53200.0);
            const double edge = std::clamp (s.edge, 0.0, 1.0);
            goal.push = 1.0 + t.sentEdge * edge;
            goal.even = std::pow (goal.push, -t.sentTilt);
            goal.body = std::clamp (s.body, 0.0, 1.0);

            const bool isTone = s.source == Source::tone;
            const double guard = isTone ? std::clamp (s.guard, 0.0, 1.0) : 0.0;
            const double cut = t.lowCutHz * std::pow ((t.guardHz + std::abs (goal.shiftHz)) / t.lowCutHz, guard);
            ring.set (t.driveLow + t.driveSpan * edge);

            for (auto& channel : channels)
            {
                auto& c = channel.path;
                c.lowCut.set (cut, rate);
                c.air.set (2.0 * rate);
                c.loopCut.set (t.loopCutHz, rate);
                c.offset.set (t.offsetHz, rate);

                if (s.source == Source::follow || s.source == Source::key)
                    c.focus.set (s.focusHz, rate, t.focusQ);

                if (s.source == Source::radio)
                {
                    const double q = t.bandScale / (2.0 * std::sinh (0.5 * std::log (2.0) * std::max (0.05, s.band)));
                    c.bandFirst.set (goal.receiverHz, 2.0 * rate, q);
                    // fourth-order Butterworth
                    const double top = s.sync ? t.syncTop : t.detector * goal.receiverHz;
                    c.detectorA.set (top, 2.0 * rate, 0.5411961);
                    c.detectorB.set (top, 2.0 * rate, 1.3065630);
                }
            }

            const double hold = std::clamp (s.hold, 0.0, 1.0), cube = hold * hold * hold;
            const auto toward = [this] (double ms) { return 1.0 - std::exp (-1000.0 / (ms * rate)); };
            attack = toward (t.attackMs + t.attackSpan * cube);
            release = toward (t.releaseMs + t.releaseSpan * cube);
            loadAttack = toward (t.loadAttackMs);
            loadRelease = toward (s.sync ? t.syncReleaseMs : t.loadReleaseMs);
            biasStep = toward (t.biasMs);
            biasAttack = toward (t.biasAttackMs);
            biasRelease = toward (t.biasReleaseMs);
            squelchKeep = 1.0 - toward (t.squelchMs);
            coefficient = toward (5.0);

            // a narrow band comes in louder, a station near the top a little softer
            const double narrow = s.band / t.narrowOctaves;
            const double top = std::sqrt (1.0 + t.air * t.air + 2.0 * t.air * std::cos (2.0 * pi * s.stationHz / rate)) / (1.0 + t.air);
            goal.even *= (1.0 + t.narrowGain * std::exp (-narrow * narrow)) * std::pow (top, s.sync ? t.syncAir : t.envelopeAir);

            if (std::exchange (fresh, false))
                now = goal;
        }

        // Both products of the signal with a carrier, and their sum
        double modulate (const shift::Pair& p, double carrierI, double carrierQ) const
        {
            double y = ring.process (p.i, carrierI);

            if (now.side > 1.0e-6)
                y += now.side * ring.process (p.q, carrierQ);

            return y;
        }

        // The loop has no delay of its own: a trial run gives this sample's wet
        // signal, which then goes back into the real run. Little of the input
        // reaches the output within the same sample, so one trial is enough.
        double run (Path& c, double x, double sideSign, const double* key, double at, double stationAt, double receiverAt)
        {
            if (now.regen > 1.0e-6)
            {
                Path trial = c;
                step (trial, x, sideSign, key, at, stationAt, receiverAt);
                c.back = trial.back;
            }

            return step (c, x, sideSign, key, at, stationAt, receiverAt);
        }

        double step (Path& c, double x, double sideSign, const double* key, double at, double stationAt, double receiverAt)
        {
            const auto& t = tuning();
            const double u = c.lowCut.high (x - now.regen * c.back);
            const auto p = c.splitter.process (u);
            double y = 0.0;

            if (settings.source == Source::tone)
            {
                const double angle = 2.0 * pi * (at + sideSign * now.turn);
                y = modulate (p, now.scale * (now.lean + std::cos (angle)), std::sin (angle));
            }
            else if (settings.source != Source::radio)
            {
                // the carrier comes from the input, never from the loop
                double source = settings.source == Source::key ? (key != nullptr ? *key : 0.0) : x;

                if (settings.focusOn)
                    source = c.focus.process (source).first;

                const auto k = c.keySplitter.process (source);
                const double size = std::sqrt (k.i * k.i + k.q * k.q);
                c.level += (size - c.level) * (size > c.level ? attack : release);
                const double base = now.body * c.level, part = 1.0 - now.body;
                y = modulate (p, now.scale * (now.lean * c.level + base + part * k.i), -(base + part * k.q));
            }
            else
            {
                y = radio (c, x, p, stationAt, receiverAt);
            }

            // a little less air on top
            const double wet = (y + t.air * c.lastWet) / (1.0 + t.air);
            c.lastWet = y;
            const double round = settings.source == Source::radio ? c.sent : wet;
            c.loop = t.loopLow * c.loop + (1.0 - t.loopLow) * ((1.0 - t.loopLast) * round + t.loopLast * c.lastOut);
            c.lastOut = round;
            c.back = c.loopCut.high (c.loop);
            return wet * now.makeUp;
        }

        // Rectifier: the mean of |x| on the straight line between two samples.
        // Taken at the samples alone, its corners fold back as steady tones.
        static double rectified (double from, double to)
        {
            if (from * to >= 0.0)
                return 0.5 * std::abs (from + to);

            return 0.5 * (from * from + to * to) / (std::abs (from) + std::abs (to));
        }

        // White, -1..1
        static double noise (uint32_t& seed)
        {
            seed = seed * 1664525u + 1013904223u;
            return (double) seed / 2147483648.0 - 1.0;
        }

        // Runs at twice the rate of the rest: the carriers go up to 53 kHz
        double radio (Path& c, double x, const shift::Pair& p, double stationAt, double receiverAt)
        {
            const auto& t = tuning();
            double sum = 0.0, lean = now.lean;
            c.sent = 0.0;

            // the envelope receiver gets a steady carrier, the other one one
            // that follows the level of the signal
            const double level = t.biasGain * std::sqrt (p.i * p.i + p.q * p.q);
            c.biasFirst += (level - c.biasFirst) * (level > c.biasFirst ? biasAttack : biasRelease);
            c.biasSecond += (c.biasFirst - c.biasSecond) * biasStep;
            c.bias += (c.biasSecond - c.bias) * biasStep;

            if (settings.sync)
                lean *= c.bias;

            // the squelch listens to the input alone, not to the hiss in the loop
            const double heard = t.biasGain * std::abs (x);
            c.heardFirst += (heard - c.heardFirst) * (heard > c.heardFirst ? biasAttack : biasRelease);
            c.heard += (c.heardFirst - c.heard) * biasStep;

            // the sample in between: a straight line leaves an image of a high
            // station in the loop, which beats with the carrier; these four taps
            // have none at 26.6 kHz
            const auto between = [&] (double first, double second, double third, double fourth)
            {
                return settings.sync ? 0.5 * (first + second) : 0.4509 * first + 0.7334 * second - 0.3195 * third + 0.1352 * fourth;
            };
            const auto& q = c.lastPairs;
            const std::array<shift::Pair, 2> way { shift::Pair { between (p.i, q[0].i, q[1].i, q[2].i), between (p.q, q[0].q, q[1].q, q[2].q) }, p };

            for (int k = 0; k < 2; ++k)
            {
                const double angle = 2.0 * pi * (stationAt + 0.5 * k * now.stationHz / rate);
                const shift::Pair m { now.scale * (lean + now.push * way[(size_t) k].i), now.push * way[(size_t) k].q };
                const double carrierI = t.sentCarrier * std::cos (angle), carrierQ = t.sentCarrier * std::sin (angle);
                double made = 0.0;

                if (settings.sync)
                    made = modulate (m, carrierI, carrierQ);
                else
                {
                    made = ring.process (m.i, carrierI, c.ringI);

                    if (now.side > 1.0e-6)
                        made += now.side * ring.process (m.q, carrierQ, c.ringQ);
                }

                // Regen brings hiss on the air, on each side its own
                const double hiss = c.open * now.airHiss * c.air.process (noise (c.airSeed));
                made = (made / t.sentCarrier + hiss) * now.even;
                const double sent = c.bandFirst.process (made).first;
                c.sent += 0.5 * (settings.sync ? made : sent);
                const double raw = settings.sync ? t.syncGain * sent * std::cos (2.0 * pi * (receiverAt + 0.5 * k * now.receiverHz / rate))
                                                 : 0.5 * pi * t.envelopeGain * rectified (c.lastSent, sent);
                c.lastSent = sent;
                sum += 0.5 * c.detectorB.process (c.detectorA.process (raw).second).second;
            }

            c.lastPairs = { p, q[0], q[1] };

            if (! settings.sync)
                sum = c.offset.high (sum);

            // receiver noise; the squelch shuts it once the signal is gone
            c.hiss += (t.hiss * noise (c.seed) - c.hiss) * 0.65;
            sum += c.hiss;

            const double size = std::abs (sum);
            c.load += (size - c.load) * (size > c.load ? loadAttack : loadRelease);
            const double wanted = settings.sync && settings.squelch && c.heardFirst < t.squelchAt && c.heard < t.squelchAt ? 0.0 : 1.0;
            c.open = wanted > 0.0 ? 1.0 : c.open * squelchKeep;
            return c.open * sum / (1.0 + (settings.sync ? t.syncLoad : t.envelopeLoad) * c.load);
        }

        double rate = 88200.0, coefficient = 1.0, attack = 1.0, release = 1.0, loadAttack = 1.0, loadRelease = 1.0, biasStep = 1.0, biasAttack = 1.0, biasRelease = 1.0, squelchKeep = 0.0;
        int control = 32, fill = 0;
        bool fresh = true;
        Settings settings;
        Values now, goal;
        Ring ring;
        shift::Phase tone, station, receiver;
        std::array<Channel, 2> channels;
    };
}
