#pragma once

// Band-limited edges for the oscillators of the modular synth (Tally, Trivet,
// Twine, Yoke), without engine or JUCE code. An oscillator draws its plain
// wave and adds the table at every jump and every bend, so they do not alias.
// It keeps a line of 2 * reach samples and is `reach` samples late.

#include <algorithm>
#include <array>
#include <cmath>

namespace dawd
{
    // A step through a steep low pass (Kaiser window, half a sample rate wide)
    // minus the plain step, in a table over the place between two samples; the
    // same for a bend, where the slope changes
    class BandLimitedEdge
    {
    public:
        static constexpr int reach = 4;   // samples to each side

        static const BandLimitedEdge& table()
        {
            static const BandLimitedEdge e;
            return e;
        }

        // Adds a jump and a bend (change of the slope per sample) `ago`
        // samples (0 ... 1) before the one at line[reach]
        void add (std::array<double, 2 * reach>& line, double jump, double bend, double ago) const
        {
            const double x = ago * places;
            const int i = std::min ((int) x, places - 1);

            const auto &a = rest[(size_t) i], &b = rest[(size_t) i + 1];

            for (size_t k = 0; k < line.size(); ++k)
                line[k] += jump * (a[k].step + (x - i) * (b[k].step - a[k].step)) + bend * (a[k].bend + (x - i) * (b[k].bend - a[k].bend));
        }

    private:
        static constexpr int places = 128;

        BandLimitedEdge()
        {
            constexpr double pi = 3.14159265358979323846;
            const auto bessel = [] (double x)
            {
                double sum = 1.0, term = 1.0;

                for (int k = 1; k < 30; ++k)
                {
                    term *= 0.25 * x * x / (k * k);
                    sum += term;
                }

                return sum;
            };
            const auto pulse = [&] (double t)
            {
                const double w = 1.0 - t * t / (reach * reach);
                return (std::abs (t) < 1.0e-9 ? 1.0 : std::sin (pi * t) / (pi * t)) * bessel (7.0 * std::sqrt (std::max (w, 0.0)));
            };
            constexpr int count = 2 * reach * places;
            std::array<double, count + 1> step {}, area {};

            for (int i = 0; i < count; ++i)   // Simpson
            {
                const double a = (double) i / places - reach, h = 1.0 / places;
                step[(size_t) i + 1] = step[(size_t) i] + h / 6.0 * (pulse (a) + 4.0 * pulse (a + 0.5 * h) + pulse (a + h));
            }

            for (int i = 0; i < count; ++i)
                area[(size_t) i + 1] = area[(size_t) i] + 0.5 / places * (step[(size_t) i] + step[(size_t) i + 1]);

            for (int i = 0; i <= places; ++i)
                for (int k = 0; k < 2 * reach; ++k)
                {
                    const auto n = (size_t) (k * places + i);
                    const double after = k >= reach ? 1.0 : 0.0, t = (double) n / places - reach;
                    rest[(size_t) i][(size_t) k] = { step[n] / step[count] - after, area[n] / step[count] - after * t };
                }
        }

        struct Rest { double step, bend; };
        std::array<std::array<Rest, 2 * reach>, places + 1> rest {};
    };
}
