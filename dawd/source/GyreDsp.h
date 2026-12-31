#pragma once

// "Gyre", the LFOs of the modular synth, without engine or JUCE code.
// One LFO of one voice; its value moves knobs, so it is asked once per
// control block. next() is exact for any step length.
//
// Six plain waves and two random ones. `steps` jumps to a new random value
// twice per turn, `glide` runs to it in a straight line. Every voice draws its
// own values; a render always draws the same ones.
//
// Where a turn begins (Restart):
//   song    at the position in the song: all notes move together
//   note    at `phase` with every note
//   phrase  at `phase` with the first note after all keys were up. For this
//           the voices share one Gyre: call start() with every note, next() once
//   chance  anywhere, new with every note
// To stay on the song also through tempo changes and jumps, ask at() instead
// of next(): the value depends only on the place in the song.
//
// Speed: `hertz` is the plain speed (for a tempo: bpm / 60 / beats per turn),
// `rate` shifts it in octaves. Modulation of the rate adds to `rate`,
// modulation of the depth goes through depthBy().

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dawd::gyre
{
    enum class Wave { sine, triangle, rise, fall, highLow, lowHigh, steps, glide };
    enum class Restart { song, note, phrase, chance };

    struct Settings
    {
        Wave wave = Wave::sine;
        Restart restart = Restart::note;
        double hertz = 1.0;
        double rate = 0.0;        // octaves
        double phase = 0.0;       // 0 ... 1 of a turn, not for chance
        double fade = 0.0;        // 0 ... 1: the LFO comes in over 0 ... 15.6 s
        double depth = 1.0;
        bool positive = false;    // 0 ... 1 instead of -1 ... 1
    };

    struct Tuning
    {
        // seconds of the fade: (scale * knob) ^ power, its curve: time ^ bend
        static constexpr double fadeScale = 2.5, fadePower = 3.0, fadeBend = 2.0;
    };

    // Depth when a source moves it: amount 0 = always full, 1 = as the source (up to 1) says
    inline double depthBy (double amount, double source) { return 1.0 - amount + amount * source; }

    inline double fadeSeconds (double knob)
    {
        return std::pow (Tuning::fadeScale * std::clamp (knob, 0.0, 1.0), Tuning::fadePower);
    }

    // A random value -1 ... 1 that belongs to a place: always the same one
    // for the same index. Another lane draws others
    inline double drawAt (double index, uint32_t lane)
    {
        uint64_t x = (uint64_t) (int64_t) index * 0x9e3779b97f4a7c15ull + ((uint64_t) lane + 1) * 0xd1b54a32d192ed03ull;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        return (double) ((x ^ (x >> 31)) >> 11) / 4503599627370496.0 - 1.0;
    }

    class Lfo
    {
    public:
        // Another seed per voice
        void prepare (uint32_t seed)
        {
            random = seed != 0 ? seed : 1;
            from = draw();
            to = draw();
            turn = age = 0.0;
        }

        // songTurns: turns since the start of the song at rate 0 (seconds * hertz,
        // or beats / beats per turn). firstKey: no other key is down
        void start (const Settings& s, double songTurns, bool firstKey)
        {
            if (s.restart == Restart::phrase && ! firstKey)
                return;

            const double at = s.restart == Restart::chance ? 0.5 + 0.5 * draw()
                            : s.phase + (s.restart == Restart::song ? songTurns * std::exp2 (s.rate) : 0.0);
            turn = at - std::floor (at);
            age = 0.0;
            from = draw();
            to = draw();
        }

        // The value after the next `seconds`
        double next (const Settings& s, double seconds)
        {
            const double half = std::floor (2.0 * turn);
            turn += s.hertz * std::exp2 (s.rate) * seconds;
            const double passed = std::floor (2.0 * turn) - half;

            for (int i = 0; i < 2 && i < passed; ++i)
            {
                from = to;
                to = draw();
            }

            turn -= std::floor (turn);
            return level (s, seconds);
        }

        // The value at a place in the song (turns since its start, also below
        // 0), `seconds` after the last one; start() before it only begins the fade
        double at (const Settings& s, double songTurns, double seconds, uint32_t lane)
        {
            const double place = songTurns + s.phase, half = std::floor (2.0 * place);
            turn = place - std::floor (place);
            from = drawAt (half - 1.0, lane);
            to = drawAt (half, lane);
            return level (s, seconds);
        }

    private:
        double level (const Settings& s, double seconds)
        {
            age += seconds;
            const double y = shape (s.wave), end = fadeSeconds (s.fade);
            const double in = age < end ? std::pow (age / end, Tuning::fadeBend) : 1.0;
            return s.depth * in * (s.positive ? 0.5 + 0.5 * y : y);
        }

        double shape (Wave wave) const
        {
            switch (wave)
            {
                case Wave::sine:     return std::sin (2.0 * 3.14159265358979323846 * turn);
                case Wave::triangle: return 1.0 - std::abs (4.0 * turn - 2.0);
                case Wave::rise:     return 2.0 * turn - 1.0;
                case Wave::fall:     return 1.0 - 2.0 * turn;
                case Wave::highLow:  return turn < 0.5 ? 1.0 : -1.0;
                case Wave::lowHigh:  return turn < 0.5 ? -1.0 : 1.0;
                case Wave::steps:    return to;
                case Wave::glide:    return from + (to - from) * (2.0 * turn - std::floor (2.0 * turn));
            }

            return 0.0;
        }

        double draw()   // -1 ... 1
        {
            random ^= random << 13;
            random ^= random >> 17;
            random ^= random << 5;
            return (double) random / 2147483648.0 - 1.0;
        }

        uint32_t random = 0x47797265;
        double turn = 0.0, age = 0.0, from = 0.0, to = 0.0;
    };
}
