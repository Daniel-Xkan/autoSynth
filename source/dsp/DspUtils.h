#pragma once

// Small real-time-safe DSP building blocks. Everything here is allocation-free
// once prepared.

#include <algorithm>
#include <array>
#include <atomic>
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

    // Second-order low-pass / high-pass / notch (RBJ Audio EQ Cookbook).
    void lowPass (float fs, float f, float q) noexcept
    {
        const float w = kTwoPi * std::min (f, fs * 0.49f) / fs, c = std::cos (w), al = std::sin (w) / (2.0f * std::max (q, 0.05f));
        setNormalised ((1 - c) * 0.5f, 1 - c, (1 - c) * 0.5f, 1 + al, -2 * c, 1 - al);
    }

    void highPass (float fs, float f, float q) noexcept
    {
        const float w = kTwoPi * std::min (f, fs * 0.49f) / fs, c = std::cos (w), al = std::sin (w) / (2.0f * std::max (q, 0.05f));
        setNormalised ((1 + c) * 0.5f, -(1 + c), (1 + c) * 0.5f, 1 + al, -2 * c, 1 - al);
    }

    void notch (float fs, float f, float q) noexcept
    {
        const float w = kTwoPi * std::min (f, fs * 0.49f) / fs, c = std::cos (w), al = std::sin (w) / (2.0f * std::max (q, 0.05f));
        setNormalised (1, -2 * c, 1, 1 + al, -2 * c, 1 - al);
    }

    // Magnitude response at frequency f (for tests and displays).
    float magnitude (float fs, float f) const noexcept
    {
        const double w = 2.0 * 3.141592653589793 * f / fs;
        const double cr1 = std::cos (w), ci1 = -std::sin (w), cr2 = std::cos (2 * w), ci2 = -std::sin (2 * w);
        const double nr = b0 + b1 * cr1 + b2 * cr2, ni = b1 * ci1 + b2 * ci2;
        const double dr = 1 + a1 * cr1 + a2 * cr2, di = a1 * ci1 + a2 * ci2;
        return (float) std::sqrt ((nr * nr + ni * ni) / (dr * dr + di * di));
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

// Delay, attack, hold, decay, sustain, release (DAHDSR), each sloped segment with its own curve.
class Envelope
{
public:
    enum class Stage { Idle, Delay, Attack, Hold, Decay, Sustain, Release };

    struct Settings
    {
        float delay = 0.0f, attack = 0.01f, hold = 0.0f, decay = 0.3f, sustain = 0.8f, release = 0.3f;
        float attackCurve = 0.0f, decayCurve = 0.0f, releaseCurve = 0.0f;
    };

    void setSampleRate (float sr) noexcept { sampleRate = sr; }
    void noteOn() noexcept
    {
        stage = Stage::Delay;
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
        // Stages are tested in order so a zero-length delay or hold costs no extra sample.
        if (stage == Stage::Idle)
        {
            level = 0.0f;
            return level;
        }
        if (stage == Stage::Delay)
        {
            if (s.delay > 0.0f)
            {
                x += 1.0f / (s.delay * sampleRate);
                if (x < 1.0f)
                {
                    level = startLevel;
                    return level;
                }
            }
            stage = Stage::Attack;
            startLevel = level;
            x = 0.0f;
        }
        switch (stage)
        {
            case Stage::Attack:
                x += s.attack > 0.0f ? 1.0f / (s.attack * sampleRate) : 1.0f;
                if (x >= 1.0f)
                {
                    level = 1.0f;
                    stage = s.hold > 0.0f ? Stage::Hold : Stage::Decay;
                    x = 0.0f;
                }
                else
                    level = startLevel + (1.0f - startLevel) * shapeCurve (x, s.attackCurve);
                break;
            case Stage::Hold:
                level = 1.0f;
                x += s.hold > 0.0f ? 1.0f / (s.hold * sampleRate) : 1.0f;
                if (x >= 1.0f)
                {
                    stage = Stage::Decay;
                    x = 0.0f;
                }
                break;
            case Stage::Decay:
                x += s.decay > 0.0f ? 1.0f / (s.decay * sampleRate) : 1.0f;
                if (x >= 1.0f)
                {
                    level = s.sustain;
                    stage = Stage::Sustain;
                }
                else
                    level = 1.0f - (1.0f - s.sustain) * shapeCurve (x, s.decayCurve);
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
                    level = startLevel * (1.0f - shapeCurve (x, s.releaseCurve));
                break;
            case Stage::Idle:
            case Stage::Delay:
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
// Trigger modes (lfoN_mode).
enum LfoMode
{
    kLfoFree = 0,
    kLfoRetrigger = 1,
    kLfoOneShot = 2,  // start phase -> end of the cycle, then holds
    kLfoSustain = 3,  // 0 -> start phase, holds while the key is down, then -> end and holds
    kLfoLoop = 4      // 0 -> end once, then loops start phase -> end
};

// LFO shapes (lfoN_shape, choices::lfoShapes()). Shapes from kLfoFirstDrawn on are read from a
// table (kLfoTableSize + 1 values over one cycle, the last = the value at the cycle's end): the
// built-in drawn shapes and Custom (the shape drawn in the LFO's editor).
enum LfoShapeId
{
    kLfoSine = 0, kLfoTriangle, kLfoSawUp, kLfoSawDown, kLfoSquare, kLfoSampleHold, kLfoSmoothRandom,
    kLfoPerlin = 7,   // 1-D gradient noise (Perlin): a new random slope every cycle, smooth in between
    kLfoLorenz = 8,   // x of the Lorenz attractor (sigma 10, rho 28, beta 8/3), scaled to -1..1
    kLfoFirstDrawn = 9,
    kLfoNumDrawn = 5, // Duck, Pluck, Ramp Exp, Steps 4, Bounce
    kLfoCustom = 14
};
constexpr int kLfoTableSize = 256;
using LfoTable = std::array<std::atomic<float>, kLfoTableSize + 1>;

// Reads a table at phase 0..1 (linear interpolation; relaxed atomics: the table may be redrawn
// from the message thread while it plays).
inline float readLfoTable (const std::atomic<float>* t, float phase) noexcept
{
    const float x = clamp01 (phase) * (float) kLfoTableSize;
    const int i = std::min ((int) x, kLfoTableSize - 1);
    const float a = t[i].load (std::memory_order_relaxed), b = t[i + 1].load (std::memory_order_relaxed);
    return a + (x - (float) i) * (b - a);
}

struct LfoState
{
    float phase = 0.0f;
    float held = 0.0f, prevHeld = 0.0f;
    float smoothed = 0.0f;
    bool primed = false;  // smoothed holds a value
    float lx = 1.0f, ly = 1.0f, lz = 1.0f;  // Lorenz state
    Random rng;

    void reset (float startPhase, uint32_t seed) noexcept
    {
        phase = startPhase - std::floor (startPhase);
        rng.seed (seed);
        held = rng.bipolar();
        prevHeld = rng.bipolar();
        primed = false;
        // Lorenz: a start on the attractor that depends on the seed (deterministic per note).
        // (Its own generator, so the S&H / random sequences stay as they were.)
        Random start;
        start.seed (seed ^ 0x9E3779B9u);
        lx = 1.0f + 8.0f * start.bipolar();
        ly = 1.0f + 8.0f * start.bipolar();
        lz = 25.0f + 5.0f * start.bipolar();
        for (int i = 0; i < 200; ++i)  // settle onto the attractor
            lorenzStep (0.01f);
    }

    // Table of a built-in drawn shape (nullptr for the others; Custom's table comes from the engine).
    static const std::atomic<float>* tableFor (int shape) noexcept;

    // Phase a note starts from in each trigger mode (Sustain and Loop start at the beginning of the cycle).
    static float startPhaseFor (int mode, float startPhase) noexcept
    {
        return mode == kLfoSustain || mode == kLfoLoop ? 0.0f : startPhase;
    }

    // Advance by `cycles` in the given trigger mode and return the shape value (-1..1).
    // `point` is the start phase (Sustain: hold point, Loop: loop start); keyDown matters for Sustain.
    // `table` is the shape's table for drawn shapes (see LfoShapeId), else unused.
    float advanceMode (int shape, float cycles, int mode, float point, bool keyDown, const std::atomic<float>* table = nullptr) noexcept
    {
        const float before = phase;
        bool moved = true;
        switch (mode)
        {
            case kLfoOneShot:
                phase = std::min (1.0f, phase + cycles);
                moved = phase != before;
                break;
            case kLfoSustain:
                if (keyDown)
                {
                    if (phase < point)
                        phase = std::min (point, phase + cycles);
                }
                else
                    phase = std::min (1.0f, phase + cycles);
                moved = phase != before;
                break;
            case kLfoLoop:
                phase += cycles;
                if (phase >= 1.0f)
                {
                    const float loopLength = 1.0f - clamp01 (point);
                    if (loopLength < 1.0e-4f)
                        phase = 1.0f;
                    else
                    {
                        phase = clamp01 (point) + std::fmod (phase - 1.0f, loopLength);
                        newCycle();
                    }
                }
                break;
            default:
                return advance (shape, cycles, table);
        }
        if (moved && shape == kLfoLorenz)
            lorenzAdvance (cycles);
        return value (shape, table);
    }

    // One-pole smoothing of the output; coef = 1 - exp(-dt / smoothTime), 1 = off.
    float smooth (float v, float coef) noexcept
    {
        if (! primed || coef >= 1.0f)
        {
            primed = true;
            smoothed = v;
        }
        else
            smoothed += (v - smoothed) * coef;
        return smoothed;
    }

    // Advance by `cycles` and return the shape value (-1..1).
    float advance (int shape, float cycles, const std::atomic<float>* table = nullptr) noexcept
    {
        phase += cycles;
        if (phase >= 1.0f)
        {
            phase -= std::floor (phase);
            newCycle();
        }
        if (shape == kLfoLorenz)
            lorenzAdvance (cycles);
        return value (shape, table);
    }

    float value (int shape, const std::atomic<float>* table = nullptr) const noexcept
    {
        const float p = phase;
        switch (shape)
        {
            case kLfoSine: return std::sin (kTwoPi * p);
            case kLfoTriangle: return p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f);
            case kLfoSawUp: return 2.0f * p - 1.0f;
            case kLfoSawDown: return 1.0f - 2.0f * p;
            case kLfoSquare: return p < 0.5f ? 1.0f : -1.0f;
            case kLfoSampleHold: return held;
            case kLfoSmoothRandom:
            {
                const float t = 0.5f - 0.5f * std::cos (kPi * p);
                return prevHeld + (held - prevHeld) * t;
            }
            case kLfoPerlin:
            {
                // Gradient noise between two lattice points with slopes prevHeld and held; the
                // quintic fade makes it smooth (Perlin, "Improving noise", 2002). |n| <= 0.5 -> x2.
                const float a = prevHeld * p, b = held * (p - 1.0f);
                const float f = p * p * p * (p * (p * 6.0f - 15.0f) + 10.0f);
                return std::clamp (2.0f * (a + (b - a) * f), -1.0f, 1.0f);
            }
            case kLfoLorenz: return std::clamp (lx / 20.0f, -1.0f, 1.0f);
            default:
                return table != nullptr ? readLfoTable (table, p) : 0.0f;
        }
    }

private:
    void newCycle() noexcept
    {
        prevHeld = held;
        held = rng.bipolar();
    }

    // Lorenz: one LFO cycle is 0.75 time units (about one loop of a lobe). RK2 steps of at most
    // 0.005 (at most 64 per call, so very fast rates slow down rather than cost more).
    void lorenzAdvance (float cycles) noexcept
    {
        float t = std::min (cycles * 0.75f, 0.32f);
        const int steps = std::clamp ((int) std::ceil (t / 0.005f), 1, 64);
        const float h = t / (float) steps;
        for (int i = 0; i < steps; ++i)
            lorenzStep (h);
    }

    void lorenzStep (float h) noexcept
    {
        auto f = [] (float x, float y, float z, float& dx, float& dy, float& dz)
        {
            dx = 10.0f * (y - x);
            dy = x * (28.0f - z) - y;
            dz = x * y - (8.0f / 3.0f) * z;
        };
        float dx1, dy1, dz1, dx2, dy2, dz2;
        f (lx, ly, lz, dx1, dy1, dz1);
        f (lx + h * dx1, ly + h * dy1, lz + h * dz1, dx2, dy2, dz2);
        lx += 0.5f * h * (dx1 + dx2);
        ly += 0.5f * h * (dy1 + dy2);
        lz += 0.5f * h * (dz1 + dz2);
        if (! std::isfinite (lx) || std::abs (lx) > 60.0f || std::abs (ly) > 80.0f || lz < -10.0f || lz > 90.0f)
        {
            lx = 1.0f;  // never leaves the attractor in practice; guard anyway
            ly = 1.0f;
            lz = 25.0f;
        }
    }
};

//==============================================================================
// Unison stack styles (oscN_unison_stack): the interval in semitones of unison voice u of U
// (voices ordered by their detune position). `centre` marks the centre voice(s).
inline float unisonStackSemitones (int style, int u, int U, bool centre) noexcept
{
    if (U < 2)
        return 0.0f;
    static constexpr float octave[] = { 0, 12 }, twoOctaves[] = { 0, 12, 24 }, power[] = { 0, 7 }, power2[] = { 0, 7, 12, 19 },
                           major[] = { 0, 4, 7 }, minor[] = { 0, 3, 7 };
    auto pick = [u] (const float* pattern, int size) { return pattern[u % size]; };
    switch (style)
    {
        case 1: return pick (octave, 2);
        case 2: return pick (twoOctaves, 3);
        case 3: return pick (power, 2);
        case 4: return pick (power2, 4);
        case 5: return pick (major, 3);
        case 6: return pick (minor, 3);
        case 7: return 12.0f * std::log2 ((float) (u + 1));
        case 8: return 12.0f * std::log2 ((float) (2 * u + 1));
        case 9: return centre ? -12.0f : 0.0f;
        case 10: return centre ? -24.0f : 0.0f;
        default: return 0.0f;
    }
}

// Detune position of unison voice u of U (-1..1), reshaped by the detune power (-1..1):
// positive pushes voices outwards, negative gathers them near the centre.
inline float unisonDetunePosition (int u, int U, float power) noexcept
{
    if (U < 2)
        return 0.0f;
    const float d = 2.0f * (float) u / (float) (U - 1) - 1.0f;
    if (std::abs (power) < 1.0e-4f)
        return d;
    const float e = std::exp2 (-2.0f * std::clamp (power, -1.0f, 1.0f));
    return std::copysign (std::pow (std::abs (d), e), d);
}

// Mod matrix curve: a power curve on the size of the source value. exponent = 2^(3 * curve),
// so curve 0 is straight, +1 is x^8 (late rise) and -1 is x^(1/8) (early rise).
inline float modCurveExponent (float curve) noexcept { return std::exp2 (3.0f * std::clamp (curve, -1.0f, 1.0f)); }
inline float applyModCurve (float x, float exponent) noexcept
{
    if (exponent == 1.0f || x == 0.0f)
        return x;
    return std::copysign (std::pow (std::min (1.0f, std::abs (x)), exponent), x);
}

} // namespace autosynth::dsp
