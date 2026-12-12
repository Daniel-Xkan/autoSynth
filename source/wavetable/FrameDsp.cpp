#include "wavetable/FrameDsp.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>

namespace autosynth::wt
{
namespace
{
constexpr int kOrder = 11;  // 2^11 = kFrameSize
constexpr float kPi = 3.14159265358979323846f;

juce::dsp::FFT& fft()
{
    thread_local juce::dsp::FFT f (kOrder);
    return f;
}

// Wraps to -pi..pi.
float wrapPhase (float p)
{
    p = std::fmod (p + kPi, 2.0f * kPi);
    if (p < 0.0f)
        p += 2.0f * kPi;
    return p - kPi;
}
} // namespace

Partials analyse (const float* frame)
{
    std::vector<float> buf ((size_t) kFrameSize * 2, 0.0f);
    std::copy (frame, frame + kFrameSize, buf.begin());
    fft().performRealOnlyForwardTransform (buf.data(), true);

    // For x[n] = a sin (2 pi k n / N + phi): X[k] = (a N / 2) e^{i (phi - pi/2)}.
    Partials p;
    p.dc = buf[0] / (float) kFrameSize;
    const float scale = 2.0f / (float) kFrameSize;
    for (int k = 1; k <= kNumPartials; ++k)
    {
        const float re = buf[(size_t) (2 * k)], im = buf[(size_t) (2 * k + 1)];
        const float mag = std::sqrt (re * re + im * im) * scale;
        p.level[(size_t) (k - 1)] = mag;
        p.phase[(size_t) (k - 1)] = mag > 1.0e-7f ? wrapPhase (std::atan2 (im, re) + 0.5f * kPi) : 0.0f;
    }
    // The Nyquist bin (k = N/2) is real: c (-1)^n. Kept as a level with phase 0 or pi.
    const float ny = buf[(size_t) kFrameSize] / (float) kFrameSize;
    p.level[(size_t) kNumPartials - 1] = std::abs (ny);
    p.phase[(size_t) kNumPartials - 1] = ny < 0.0f ? kPi : 0.0f;
    return p;
}

void synthesise (const Partials& p, float* frame, int maxPartial, bool keepDc)
{
    std::vector<float> buf ((size_t) kFrameSize * 2, 0.0f);
    const float half = 0.5f * (float) kFrameSize;
    buf[0] = keepDc ? p.dc * (float) kFrameSize : 0.0f;
    const int top = std::clamp (maxPartial, 0, kNumPartials);
    for (int k = 1; k <= top; ++k)
    {
        if (k == kNumPartials)
        {
            buf[(size_t) kFrameSize] = p.level[(size_t) (k - 1)] * (float) kFrameSize * std::cos (p.phase[(size_t) (k - 1)]);
            break;
        }
        const float a = p.level[(size_t) (k - 1)] * half;
        const float ang = p.phase[(size_t) (k - 1)] - 0.5f * kPi;
        buf[(size_t) (2 * k)] = a * std::cos (ang);
        buf[(size_t) (2 * k + 1)] = a * std::sin (ang);
    }
    fft().performRealOnlyInverseTransform (buf.data());
    std::copy (buf.begin(), buf.begin() + kFrameSize, frame);
}

Frame synthesise (const Partials& p, int maxPartial)
{
    Frame f ((size_t) kFrameSize);
    synthesise (p, f.data(), maxPartial);
    return f;
}

//==============================================================================
Frame makeShape (Shape s, uint32_t seed)
{
    Frame f ((size_t) kFrameSize);
    uint32_t r = seed != 0 ? seed : 1u;
    for (int i = 0; i < kFrameSize; ++i)
    {
        const float t = (float) i / (float) kFrameSize;
        float v = 0.0f;
        switch (s)
        {
            case Shape::Sine:     v = std::sin (2.0f * kPi * t); break;
            case Shape::Triangle: v = t < 0.25f ? 4.0f * t : (t < 0.75f ? 2.0f - 4.0f * t : 4.0f * t - 4.0f); break;
            case Shape::Saw:      v = t < 0.5f ? 2.0f * t : 2.0f * t - 2.0f; break;  // rises, drops at the middle (starts at 0)
            case Shape::Square:   v = t < 0.5f ? 1.0f : -1.0f; break;
            case Shape::Pulse:    v = t < 0.25f ? 1.0f : -1.0f; break;
            case Shape::Noise:
                r = r * 1664525u + 1013904223u;  // LCG (Numerical Recipes)
                v = (float) (r >> 8) / 8388608.0f - 1.0f;
                break;
        }
        f[(size_t) i] = v;
    }
    if (s == Shape::Pulse || s == Shape::Noise)
    {
        removeDc (f);
        normalize (f);
    }
    return f;
}

//==============================================================================
float peakOf (const Frame& f)
{
    float p = 0.0f;
    for (float v : f)
        p = std::max (p, std::abs (v));
    return p;
}

void normalize (Frame& f, float peak)
{
    const float p = peakOf (f);
    if (p < 1.0e-9f)
        return;
    const float g = peak / p;
    for (auto& v : f)
        v *= g;
}

void normalizeTogether (std::vector<Frame*> frames, float peak)
{
    float p = 0.0f;
    for (auto* f : frames)
        p = std::max (p, peakOf (*f));
    if (p < 1.0e-9f)
        return;
    const float g = peak / p;
    for (auto* f : frames)
        for (auto& v : *f)
            v *= g;
}

void removeDc (Frame& f)
{
    double mean = 0.0;
    for (float v : f)
        mean += v;
    mean /= (double) f.size();
    for (auto& v : f)
        v -= (float) mean;
}

void invert (Frame& f)
{
    for (auto& v : f)
        v = -v;
}

void reverse (Frame& f)
{
    std::reverse (f.begin(), f.end());
}

void mirror (Frame& f)
{
    const int n = (int) f.size(), h = n / 2;
    for (int i = 0; i < h; ++i)
        f[(size_t) (h + i)] = -f[(size_t) (h - 1 - i)];
}

void smooth (Frame& f, int cutoffPartial)
{
    auto p = analyse (f.data());
    const int c = std::clamp (cutoffPartial, 1, kNumPartials);
    for (int k = 1; k <= kNumPartials; ++k)
    {
        const float x = (float) k / (float) c;
        const float g = x >= 1.0f ? 0.0f : 0.5f + 0.5f * std::cos (kPi * x);
        p.level[(size_t) (k - 1)] *= g;
    }
    synthesise (p, f.data(), kNumPartials, true);
}

void fixLoopSeam (Frame& f, int fadeSamples)
{
    const int n = (int) f.size();
    const int m = std::clamp (fadeSamples, 1, n / 4);
    // The last m samples fade toward the values that would continue from the start
    // (a reflection of the first samples around the seam), so the end meets f[0].
    const float start = f[0];
    for (int i = 0; i < m; ++i)
    {
        const int idx = n - m + i;
        const float w = (float) (i + 1) / (float) (m + 1);  // 0 -> 1 toward the seam
        const float s = 0.5f - 0.5f * std::cos (kPi * w);
        // Target: a straight line from the sample before the fade to f[0].
        const float a = f[(size_t) (n - m - 1)];
        const float target = a + (start - a) * w;
        f[(size_t) idx] = f[(size_t) idx] * (1.0f - s) + target * s;
    }
}

//==============================================================================
Frame blendFrames (const Frame& a, const Frame& b, float t, Blend mode)
{
    if (mode == Blend::Spectral)
        return blendPartials (analyse (a.data()), analyse (b.data()), t);
    Frame out ((size_t) kFrameSize);
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = a[i] + t * (b[i] - a[i]);
    return out;
}

Frame blendPartials (const Partials& a, const Partials& b, float t)
{
    Partials p;
    p.dc = a.dc + t * (b.dc - a.dc);
    for (size_t k = 0; k < p.level.size(); ++k)
    {
        p.level[k] = a.level[k] + t * (b.level[k] - a.level[k]);
        // Phase: shortest way round, unless one side is silent (then take the other's phase).
        const float pa = a.level[k] > 1.0e-6f ? a.phase[k] : b.phase[k];
        const float pb = b.level[k] > 1.0e-6f ? b.phase[k] : pa;
        p.phase[k] = wrapPhase (pa + t * wrapPhase (pb - pa));
    }
    Frame f ((size_t) kFrameSize);
    synthesise (p, f.data(), kNumPartials, true);
    return f;
}

} // namespace autosynth::wt
