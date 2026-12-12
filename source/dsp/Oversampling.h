#pragma once

// Decimation for the oversampled voice/distortion path. The voices render at
// 1x, 2x or 4x the host rate; this brings the summed signal back to the host
// rate with cascaded linear-phase half-band FIR stages (63 taps, Kaiser window,
// about -90 dB stop band from 0.29 fs). Allocation-free once constructed.

#include <algorithm>
#include <array>
#include <cmath>

namespace autosynth::dsp
{

constexpr int kMaxOversampling = 4;

// One 2:1 half-band decimator for one channel.
class HalfbandDecimator
{
public:
    static constexpr int kTaps = 63;               // 4k + 3: odd taps vanish except the centre
    static constexpr int kCentre = (kTaps - 1) / 2;
    static constexpr int kNonZero = (kCentre + 1) / 2 * 2;  // odd-offset taps on both sides

    HalfbandDecimator() noexcept
    {
        // Windowed sinc for a cutoff at fs/4: h[n] = 0.5 sinc(0.5 (n - c)) * kaiser(n).
        constexpr double beta = 9.0;
        auto bessel0 = [] (double x)
        {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 50; ++k)
            {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
            }
            return sum;
        };
        const double denom = bessel0 (beta);
        int j = 0;
        for (int n = 0; n < kTaps; ++n)
        {
            const int m = n - kCentre;
            if (m == 0 || (m % 2) == 0)
                continue;
            const double x = 0.5 * m * 3.14159265358979323846;
            const double sinc = std::sin (x) / x;
            const double r = (double) m / (double) kCentre;
            const double w = bessel0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / denom;
            offset[(size_t) j] = n;
            coeff[(size_t) j] = (float) (0.5 * sinc * w);
            ++j;
        }
        reset();
    }

    void reset() noexcept
    {
        history.fill (0.0f);
        pos = 0;
    }

    // Consumes two input samples and returns one output sample.
    inline float process (float a, float b) noexcept
    {
        push (a);
        push (b);
        // history[pos .. pos + kTaps) holds the last kTaps inputs, oldest first.
        const float* h = history.data() + pos;
        float y = 0.5f * h[kCentre];
        for (int j = 0; j < kNonZero; ++j)
            y += coeff[(size_t) j] * h[offset[(size_t) j]];
        return y;
    }

    // Group delay in input samples.
    static constexpr int latency() noexcept { return kCentre; }

private:
    inline void push (float x) noexcept
    {
        // Doubled buffer: every sample is written twice so a contiguous window always exists.
        history[(size_t) pos] = x;
        history[(size_t) (pos + kTaps)] = x;
        pos = pos + 1 == kTaps ? 0 : pos + 1;
    }

    std::array<float, kTaps * 2> history {};
    std::array<float, kNonZero> coeff {};
    std::array<int, kNonZero> offset {};
    int pos = 0;
};

// Stereo decimator for factor 1, 2 or 4 (n output samples from n * factor inputs).
class Decimator
{
public:
    void reset() noexcept
    {
        for (auto& s : stage1) s.reset();
        for (auto& s : stage2) s.reset();
    }

    // In-place: reads n * factor samples from L/R and writes n samples to outL/outR.
    void process (const float* inL, const float* inR, float* outL, float* outR, int n, int factor) noexcept
    {
        if (factor <= 1)
        {
            std::copy (inL, inL + n, outL);
            std::copy (inR, inR + n, outR);
            return;
        }
        const float* in[2] = { inL, inR };
        float* out[2] = { outL, outR };
        for (int c = 0; c < 2; ++c)
        {
            if (factor == 2)
            {
                for (int i = 0; i < n; ++i)
                    out[c][i] = stage1[(size_t) c].process (in[c][2 * i], in[c][2 * i + 1]);
            }
            else
            {
                for (int i = 0; i < n; ++i)
                {
                    const float* x = in[c] + 4 * i;
                    const float a = stage2[(size_t) c].process (x[0], x[1]);
                    const float b = stage2[(size_t) c].process (x[2], x[3]);
                    out[c][i] = stage1[(size_t) c].process (a, b);
                }
            }
        }
    }

private:
    std::array<HalfbandDecimator, 2> stage1, stage2;  // stage2 is the extra 4x -> 2x stage
};

} // namespace autosynth::dsp
