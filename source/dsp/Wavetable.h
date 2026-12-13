#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace autosynth
{

// A read-only view of one wavetable: `numFrames` frames at every mip level, laid
// out as [level][frame][kStride samples] (the layout of WavetableBank and UserWavetable).
struct TableView
{
    static constexpr int kFrameSize = 2048;
    static constexpr int kStride = kFrameSize + 1;  // one guard sample for interpolation

    const float* base = nullptr;
    int numFrames = 0;
    bool step = false;  // nearest frame instead of a crossfade between the two nearest

    // While a new table replaces this one, the old table fades out (no click): `fadeFrom`
    // (same layout, `fadeFrames` frames) is mixed in with weight `fadeMix` (0 = none).
    const float* fadeFrom = nullptr;
    int fadeFrames = 0;
    bool fadeStep = false;
    float fadeMix = 0.0f;

    bool valid() const noexcept { return base != nullptr && numFrames > 0; }

    const float* frame (int level, int frameIndex) const noexcept
    {
        return base + ((size_t) (level * numFrames + frameIndex)) * kStride;
    }

    // Reads at `position` (0..1 morph across frames) and `phase` (0..1) with linear interpolation.
    float read (int level, float position, float phase) const noexcept
    {
        const float s = readTable (base, numFrames, step, level, position, phase);
        if (fadeFrom == nullptr || fadeMix <= 0.0f)
            return s;
        return s + fadeMix * (readTable (fadeFrom, fadeFrames, fadeStep, level, position, phase) - s);
    }

    static float readTable (const float* b0, int frames, bool stepped, int level, float position, float phase) noexcept
    {
        const float p = phase * (float) kFrameSize;
        const int i = std::min ((int) p, kFrameSize - 1);
        const float pf = p - (float) i;
        const float* levelBase = b0 + (size_t) (level * frames) * kStride;
        if (frames < 2)
            return levelBase[i] + pf * (levelBase[i + 1] - levelBase[i]);
        const float f = position * (float) (frames - 1);
        if (stepped)
        {
            const float* a = levelBase + (size_t) std::clamp ((int) (f + 0.5f), 0, frames - 1) * kStride;
            return a[i] + pf * (a[i + 1] - a[i]);
        }
        const int f0 = std::clamp ((int) f, 0, frames - 2);
        const float ff = f - (float) f0;
        const float* a = levelBase + (size_t) f0 * kStride;
        const float* b = a + kStride;
        const float sa = a[i] + pf * (a[i + 1] - a[i]);
        const float sb = b[i] + pf * (b[i + 1] - b[i]);
        return sa + ff * (sb - sa);
    }
};

// Built-in wavetables, generated in code at startup. Each table has kNumFrames
// single-cycle frames; each frame is stored at kNumLevels band-limited mip levels
// (level L keeps harmonics 1..(1024 >> L)) so high notes do not alias.
class WavetableBank
{
public:
    static constexpr int kFrameSize = TableView::kFrameSize;
    static constexpr int kStride = TableView::kStride;
    static constexpr int kNumFrames = 32;
    static constexpr int kNumLevels = 11;

    // Shared instance; constructed on first call (call it from a non-audio thread first).
    static const WavetableBank& get();

    // Number of built-in tables (the wavetable choice list has one more entry, "User").
    int numTables() const noexcept { return numTables_; }

    TableView view (int table) const noexcept
    {
        return { data.data() + (size_t) table * kNumLevels * kNumFrames * kStride, kNumFrames };
    }

    const float* frame (int table, int level, int frameIndex) const noexcept
    {
        return data.data() + ((size_t) ((table * kNumLevels + level) * kNumFrames + frameIndex)) * kStride;
    }

    // Mip level for a phase increment (cycles per sample).
    static int levelForIncrement (float increment) noexcept
    {
        const float maxHarmonics = 0.5f / std::max (increment, 1.0e-9f);
        int level = 0;
        float h = 1024.0f;
        while (level < kNumLevels - 1 && h > maxHarmonics)
        {
            h *= 0.5f;
            ++level;
        }
        return level;
    }

    // Reads one table at `position` (0..1 morph) and `phase` (0..1) with linear interpolation.
    float read (int table, int level, float position, float phase) const noexcept
    {
        const float f = position * (float) (kNumFrames - 1);
        const int f0 = std::min ((int) f, kNumFrames - 2);
        const float ff = f - (float) f0;
        const float p = phase * (float) kFrameSize;
        const int i = std::min ((int) p, kFrameSize - 1);
        const float pf = p - (float) i;
        const float* a = frame (table, level, f0);
        const float* b = a + kStride;
        const float sa = a[i] + pf * (a[i + 1] - a[i]);
        const float sb = b[i] + pf * (b[i + 1] - b[i]);
        return sa + ff * (sb - sa);
    }

    WavetableBank();

private:
    int numTables_ = 0;
    std::vector<float> data;
};

// Formant frequencies (Hz) for the vowels A, E, I, O, U (three formants each);
// shared by the Vocal Formants wavetable and the formant filter.
struct VowelFormants
{
    static constexpr int kNumVowels = 5;
    static constexpr float freq[kNumVowels][3] = { { 800.0f, 1150.0f, 2900.0f },
                                                    { 400.0f, 1700.0f, 2600.0f },
                                                    { 300.0f, 2100.0f, 2900.0f },
                                                    { 450.0f, 800.0f, 2830.0f },
                                                    { 325.0f, 700.0f, 2530.0f } };
    static constexpr float gain[3] = { 1.0f, 0.5f, 0.25f };

    // Interpolated formant frequencies for a 0..1 vowel morph.
    static void get (float morph, float out[3]) noexcept
    {
        const float v = std::fmin (std::fmax (morph, 0.0f), 1.0f) * (float) (kNumVowels - 1);
        const int a = std::min ((int) v, kNumVowels - 2);
        const float t = v - (float) a;
        for (int k = 0; k < 3; ++k)
            out[k] = freq[a][k] + t * (freq[a + 1][k] - freq[a][k]);
    }
};

} // namespace autosynth
