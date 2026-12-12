#include "dsp/Wavetable.h"

#include "params/ParamSpec.h"

#include <juce_dsp/juce_dsp.h>

#include <functional>

namespace autosynth
{
namespace
{
constexpr double twoPi = 6.283185307179586;
constexpr int N = WavetableBank::kFrameSize;

using FrameGenerator = std::function<void (double t, std::vector<double>& cycle)>;

double saw (double p) { return 2.0 * (p - std::floor (p)) - 1.0; }
double square (double p) { return (p - std::floor (p)) < 0.5 ? 1.0 : -1.0; }
double triangle (double p)
{
    const double x = p - std::floor (p);
    return x < 0.25 ? 4.0 * x : (x < 0.75 ? 2.0 - 4.0 * x : 4.0 * x - 4.0);
}

void additive (std::vector<double>& cycle, const std::function<double (int)>& amp, int maxHarmonic)
{
    std::fill (cycle.begin(), cycle.end(), 0.0);
    for (int k = 1; k <= maxHarmonic; ++k)
    {
        const double a = amp (k);
        if (std::abs (a) < 1.0e-6)
            continue;
        for (int i = 0; i < N; ++i)
            cycle[(size_t) i] += a * std::sin (twoPi * k * i / N);
    }
}

std::vector<FrameGenerator> generators()
{
    std::vector<FrameGenerator> g;

    // 0 Basic Shapes: sine -> triangle -> saw -> square
    g.push_back ([] (double t, std::vector<double>& c)
    {
        const double s = t * 3.0;
        const int seg = std::min ((int) s, 2);
        const double x = s - seg;
        for (int i = 0; i < N; ++i)
        {
            const double p = (double) i / N;
            double a, b;
            if (seg == 0)      { a = std::sin (twoPi * p); b = triangle (p); }
            else if (seg == 1) { a = triangle (p);         b = saw (p + 0.5); }
            else               { a = saw (p + 0.5);        b = square (p); }
            c[(size_t) i] = a + x * (b - a);
        }
    });

    // 1 Pulse Width: 50% -> 2%
    g.push_back ([] (double t, std::vector<double>& c)
    {
        const double width = 0.5 - 0.48 * t;
        for (int i = 0; i < N; ++i)
            c[(size_t) i] = ((double) i / N) < width ? 1.0 : -1.0;
    });

    // 2 Harmonic Sweep: harmonics fade in one by one (sine -> bright saw-like)
    g.push_back ([] (double t, std::vector<double>& c)
    {
        const double reach = 1.0 + t * 95.0;
        additive (c, [reach] (int k) { return std::clamp (reach - (k - 1), 0.0, 1.0) / k; }, 96);
    });

    // 3 Vocal Formants: A -> E -> I -> O -> U on a 110 Hz harmonic series
    g.push_back ([] (double t, std::vector<double>& c)
    {
        float f[3];
        VowelFormants::get ((float) t, f);
        const double f0 = 110.0;
        additive (c, [&] (int k)
        {
            const double hz = f0 * k;
            double a = 0.0;
            for (int m = 0; m < 3; ++m)
            {
                const double bw = 60.0 + 40.0 * m;
                const double d = (hz - f[m]) / bw;
                a += VowelFormants::gain[m] * std::exp (-0.5 * d * d);
            }
            return a / std::sqrt ((double) k);
        }, 180);
    });

    // 4 Hard Sync: saw synced at ratio 1 -> 8
    g.push_back ([] (double t, std::vector<double>& c)
    {
        const double ratio = 1.0 + 7.0 * t;
        for (int i = 0; i < N; ++i)
            c[(size_t) i] = saw ((double) i / N * ratio + 0.5);
    });

    // 5 FM Bells: carrier 1, modulator 3, index 0 -> 8
    g.push_back ([] (double t, std::vector<double>& c)
    {
        const double index = 8.0 * t;
        for (int i = 0; i < N; ++i)
        {
            const double p = (double) i / N;
            c[(size_t) i] = std::sin (twoPi * p + index * std::sin (twoPi * 3.0 * p));
        }
    });

    // 6 Organ Drawbars: progressively more upper partials
    g.push_back ([] (double t, std::vector<double>& c)
    {
        const int partials[] = { 1, 2, 3, 4, 6, 8, 10, 12, 16 };
        additive (c, [&] (int k)
        {
            for (int j = 0; j < 9; ++j)
                if (partials[j] == k)
                {
                    const double on = std::clamp (t * 9.0 - (j - 1), 0.0, 1.0);
                    return j == 0 ? 1.0 : 0.6 * on / std::sqrt ((double) j);
                }
            return 0.0;
        }, 16);
    });

    // 7 Digital Steps: sine quantised from 32 steps down to 2
    g.push_back ([] (double t, std::vector<double>& c)
    {
        const double steps = 2.0 + (1.0 - t) * 30.0;
        for (int i = 0; i < N; ++i)
        {
            const double s = std::sin (twoPi * ((double) i + 0.5) / N);
            c[(size_t) i] = std::round (s * steps * 0.5) / (steps * 0.5);
        }
    });

    return g;
}
} // namespace

const WavetableBank& WavetableBank::get()
{
    static const WavetableBank bank;
    return bank;
}

WavetableBank::WavetableBank()
{
    const auto gens = generators();
    numTables_ = (int) gens.size();
    jassert (numTables_ == (int) choices::wavetables().size() - 1);  // + "User"

    data.assign ((size_t) numTables_ * kNumLevels * kNumFrames * kStride, 0.0f);

    juce::dsp::FFT fft (11);  // 2048
    std::vector<double> cycle ((size_t) N);
    std::vector<float> spectrum ((size_t) N * 2), work ((size_t) N * 2);

    for (int table = 0; table < numTables_; ++table)
    {
        for (int fr = 0; fr < kNumFrames; ++fr)
        {
            gens[(size_t) table] ((double) fr / (kNumFrames - 1), cycle);

            std::fill (spectrum.begin(), spectrum.end(), 0.0f);
            for (int i = 0; i < N; ++i)
                spectrum[(size_t) i] = (float) cycle[(size_t) i];
            fft.performRealOnlyForwardTransform (spectrum.data());
            spectrum[0] = spectrum[1] = 0.0f;  // remove DC

            float scale = 1.0f;
            for (int level = 0; level < kNumLevels; ++level)
            {
                const int maxHarmonic = 1024 >> level;
                work = spectrum;
                for (int k = maxHarmonic + 1; k <= N / 2; ++k)
                    work[(size_t) (2 * k)] = work[(size_t) (2 * k + 1)] = 0.0f;
                fft.performRealOnlyInverseTransform (work.data());

                if (level == 0)
                {
                    // Normalise the full-bandwidth frame to a peak of 1 and reuse
                    // that gain for its band-limited copies.
                    float peak = 0.0f;
                    for (int i = 0; i < N; ++i)
                        peak = std::max (peak, std::abs (work[(size_t) i]));
                    scale = peak > 1.0e-9f ? 1.0f / peak : 0.0f;
                }

                float* dst = data.data() + ((size_t) ((table * kNumLevels + level) * kNumFrames + fr)) * kStride;
                for (int i = 0; i < N; ++i)
                    dst[i] = work[(size_t) i] * scale;
                dst[N] = dst[0];
            }
        }
    }
}

} // namespace autosynth
