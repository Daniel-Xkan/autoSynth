#pragma once

// Small real-time-safe DSP building blocks. Everything here is allocation-free
// once prepared.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace autosynth::dsp
{

constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;

inline float dbToGain (float db) noexcept { return std::pow (10.0f, db * 0.05f); }
inline float gainToDb (float g) noexcept { return 20.0f * std::log10 (std::max (g, 1.0e-9f)); }
inline float midiToHz (float note) noexcept { return 440.0f * std::exp2 ((note - 69.0f) / 12.0f); }
inline float clamp01 (float x) noexcept { return std::min (1.0f, std::max (0.0f, x)); }

// Equal-power pan, p in -1..1.
inline void panGains (float p, float& l, float& r) noexcept
{
    const float a = (std::clamp (p, -1.0f, 1.0f) + 1.0f) * (kPi * 0.25f);
    l = std::cos (a);
    r = std::sin (a);
}

//==============================================================================
class Random
{
public:
    explicit Random (uint32_t seed = 0x1234567u) noexcept : state (seed ? seed : 1u) {}
    void seed (uint32_t s) noexcept { state = s ? s : 1u; }
    uint32_t nextInt() noexcept
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    float unipolar() noexcept { return (float) (nextInt() >> 8) * (1.0f / 16777216.0f); }
    float bipolar() noexcept { return unipolar() * 2.0f - 1.0f; }

private:
    uint32_t state;
};

//==============================================================================
// Topology-preserving-transform state-variable filter (trapezoidal integration).
struct Svf
{
    float ic1 = 0.0f, ic2 = 0.0f;
    float g = 0.0f, k = 1.414f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;

    void reset() noexcept { ic1 = ic2 = 0.0f; }

    void set (float cutoffHz, float sampleRate, float damping) noexcept
    {
        const float fc = std::clamp (cutoffHz, 10.0f, sampleRate * 0.49f);
        g = std::tan (kPi * fc / sampleRate);
        k = damping;
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    // Returns low-pass; band-pass and high-pass via references.
    inline float process (float x, float& bp, float& hp) noexcept
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        bp = v1;
        hp = x - k * v1 - v2;
        return v2;
    }
};

//==============================================================================
// RBJ biquad (direct form II transposed).
struct Biquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1 = 0, z2 = 0;

    void reset() noexcept { z1 = z2 = 0.0f; }

    inline float process (float x) noexcept
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

    void setNormalised (float B0, float B1, float B2, float A0, float A1, float A2) noexcept
    {
        b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
    }

    void lowShelf (float fs, float f, float gainDb, float q = 0.707f) noexcept
    {
        const float A = std::pow (10.0f, gainDb / 40.0f), w = kTwoPi * std::min (f, fs * 0.49f) / fs;
        const float c = std::cos (w), al = std::sin (w) / (2.0f * q), sA = 2.0f * std::sqrt (A) * al;
        setNormalised (A * ((A + 1) - (A - 1) * c + sA), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - sA),
                       (A + 1) + (A - 1) * c + sA, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - sA);
    }

    void highShelf (float fs, float f, float gainDb, float q = 0.707f) noexcept
    {
        const float A = std::pow (10.0f, gainDb / 40.0f), w = kTwoPi * std::min (f, fs * 0.49f) / fs;
        const float c = std::cos (w), al = std::sin (w) / (2.0f * q), sA = 2.0f * std::sqrt (A) * al;
        setNormalised (A * ((A + 1) + (A - 1) * c + sA), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sA),
                       (A + 1) - (A - 1) * c + sA, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sA);
    }

    void peak (float fs, float f, float gainDb, float q) noexcept
    {
        const float A = std::pow (10.0f, gainDb / 40.0f), w = kTwoPi * std::min (f, fs * 0.49f) / fs;
        const float c = std::cos (w), al = std::sin (w) / (2.0f * std::max (q, 0.05f));
        setNormalised (1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }
};

//==============================================================================
struct OnePole
{
    float z = 0.0f, a = 0.0f;
    void reset() noexcept { z = 0.0f; }
    void setLowpass (float fs, float f) noexcept { a = std::exp (-kTwoPi * std::min (f, fs * 0.49f) / fs); }
    inline float lowpass (float x) noexcept { z = x + a * (z - x); return z; }
    inline float highpass (float x) noexcept { return x - lowpass (x); }
};

//==============================================================================
// Fractional delay line with a fixed capacity chosen in prepare().
class DelayLine
{
public:
    void prepare (int maxSamples)
    {
        size = 1;
        while (size < maxSamples + 4)
            size <<= 1;
        buffer.assign ((size_t) size, 0.0f);
        mask = size - 1;
        writePos = 0;
    }
    void reset() noexcept { std::fill (buffer.begin(), buffer.end(), 0.0f); }
    inline void push (float x) noexcept
    {
        buffer[(size_t) writePos] = x;
        writePos = (writePos + 1) & mask;
    }
    // delay in samples (>= 1), linear interpolation; reads relative to the last pushed sample.
    inline float read (float delay) const noexcept
    {
        delay = std::clamp (delay, 1.0f, (float) (size - 3));
        const float pos = (float) writePos - delay;
        const int i0 = (int) std::floor (pos);
        const float frac = pos - (float) i0;
        const float a = buffer[(size_t) (i0 & mask)];
        const float b = buffer[(size_t) ((i0 + 1) & mask)];
        return a + frac * (b - a);
    }
    int capacity() const noexcept { return size - 4; }

private:
    std::vector<float> buffer;
    int size = 0, mask = 0, writePos = 0;
};

//==============================================================================
// Segment shape used by envelopes: c in -1..1 (0 = linear, >0 fast start, <0 slow start).
inline float shapeCurve (float x, float c) noexcept
{
    if (std::abs (c) < 1.0e-3f)
        return x;
    const float k = c * 6.0f;
    return (1.0f - std::exp (-k * x)) / (1.0f - std::exp (-k));
}

class Envelope
{
public:
    enum class Stage { Idle, Attack, Decay, Sustain, Release };

    struct Settings
    {
        float attack = 0.01f, decay = 0.3f, sustain = 0.8f, release = 0.3f, curve = 0.0f;
    };

    void setSampleRate (float sr) noexcept { sampleRate = sr; }
    void noteOn() noexcept
    {
        stage = Stage::Attack;
        startLevel = level;
        x = 0.0f;
    }
    void noteOff() noexcept
    {
        if (stage == Stage::Idle)
            return;
        stage = Stage::Release;
        startLevel = level;
        x = 0.0f;
    }
    void reset() noexcept
    {
        stage = Stage::Idle;
        level = 0.0f;
        x = 0.0f;
    }
    bool isActive() const noexcept { return stage != Stage::Idle; }
    Stage getStage() const noexcept { return stage; }
    float getLevel() const noexcept { return level; }

    inline float next (const Settings& s) noexcept
    {
        switch (stage)
        {
            case Stage::Idle:
                level = 0.0f;
                break;
            case Stage::Attack:
                x += s.attack > 0.0f ? 1.0f / (s.attack * sampleRate) : 1.0f;
                if (x >= 1.0f)
                {
                    level = 1.0f;
                    stage = Stage::Decay;
                    x = 0.0f;
                }
                else
                    level = startLevel + (1.0f - startLevel) * shapeCurve (x, s.curve);
                break;
            case Stage::Decay:
                x += s.decay > 0.0f ? 1.0f / (s.decay * sampleRate) : 1.0f;
                if (x >= 1.0f)
                {
                    level = s.sustain;
                    stage = Stage::Sustain;
                }
                else
                    level = 1.0f - (1.0f - s.sustain) * shapeCurve (x, s.curve);
                break;
            case Stage::Sustain:
                level = s.sustain;  // follows sustain changes smoothly (sustain is smoothed upstream)
                break;
            case Stage::Release:
                x += s.release > 0.0f ? 1.0f / (s.release * sampleRate) : 1.0f;
                if (x >= 1.0f)
                {
                    level = 0.0f;
                    stage = Stage::Idle;
                }
                else
                    level = startLevel * (1.0f - shapeCurve (x, s.curve));
                break;
        }
        return level;
    }

private:
    float sampleRate = 44100.0f;
    Stage stage = Stage::Idle;
    float level = 0.0f, startLevel = 0.0f, x = 0.0f;
};

//==============================================================================
// LFO waveform state (phase plus random state for S&H / smooth random).
struct LfoState
{
    float phase = 0.0f;
    float held = 0.0f, prevHeld = 0.0f;
    Random rng;

    void reset (float startPhase, uint32_t seed) noexcept
    {
        phase = startPhase - std::floor (startPhase);
        rng.seed (seed);
        held = rng.bipolar();
        prevHeld = rng.bipolar();
    }

    // Advance by `cycles` and return the shape value (-1..1).
    float advance (int shape, float cycles) noexcept
    {
        phase += cycles;
        if (phase >= 1.0f)
        {
            phase -= std::floor (phase);
            prevHeld = held;
            held = rng.bipolar();
        }
        return value (shape);
    }

    float value (int shape) const noexcept
    {
        const float p = phase;
        switch (shape)
        {
            case 0: return std::sin (kTwoPi * p);
            case 1: return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
            case 2: return 2.0f * p - 1.0f;
            case 3: return 1.0f - 2.0f * p;
            case 4: return p < 0.5f ? 1.0f : -1.0f;
            case 5: return held;
            case 6:
            {
                const float t = 0.5f - 0.5f * std::cos (kPi * p);
                return prevHeld + (held - prevHeld) * t;
            }
            default: return 0.0f;
        }
    }
};

} // namespace autosynth::dsp
