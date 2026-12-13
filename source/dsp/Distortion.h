#pragma once

// The distortion stage (soft clip, hard clip, sine fold, tube, bitcrush, linear fold, downsample,
// an optional resonant filter before or after the shaper, and a tone filter).
// Used by the effects chain (Global mode) and by every voice (Per Voice mode).
// It runs at the oversampled rate; `factor` keeps the bitcrusher's sample-rate
// reduction the same at every oversampling factor.

#include "dsp/DspUtils.h"

#include <array>

namespace autosynth::dsp
{

class Distortion
{
public:
    enum Type { kSoftClip, kHardClip, kFold, kTube, kBitcrush, kLinearFold, kDownsample };
    enum FilterMode { kFilterOff, kFilterPre, kFilterPost };

    struct Settings
    {
        int type = kSoftClip;
        float driveDb = 12.0f, toneHz = 12000.0f, wet = 1.0f;
        int filterMode = kFilterOff, filterType = 0;  // 0 low-pass, 1 band-pass, 2 high-pass
        float filterCutoff = 1000.0f, filterResonance = 0.2f;
    };

    void setSampleRate (float newSampleRate, int newFactor) noexcept
    {
        sampleRate = newSampleRate;
        factor = std::max (1, newFactor);
    }

    void reset() noexcept
    {
        for (auto& f : tone) f.reset();
        for (auto& f : dc) f.reset();
        for (auto& f : filter) f.reset();
        crushHold = {};
        crushCounter = 0.0f;
    }

    // Downsample: the held rate (Hz at any oversampling factor) for a drive in dB.
    static float downsampleRate (float driveDb) noexcept
    {
        return 22000.0f * std::exp2 (-7.0f * std::clamp (driveDb / 48.0f, 0.0f, 1.0f));
    }

    // Processes n samples in place. wet = dry/wet amount (0 leaves the signal untouched).
    void process (float* L, float* R, int n, const Settings& st) noexcept
    {
        const int type = st.type;
        const float driveDb = st.driveDb, wet = st.wet;
        const float g = dbToGain (driveDb);
        for (int i = 0; i < 2; ++i)
        {
            tone[(size_t) (i * 2)].setLowpass (sampleRate, st.toneHz);
            tone[(size_t) (i * 2 + 1)].setLowpass (sampleRate, st.toneHz);
            dc[(size_t) i].setLowpass (sampleRate, 10.0f);
        }
        const bool useFilter = st.filterMode == kFilterPre || st.filterMode == kFilterPost;
        const float damping = 2.0f * (1.0f - 0.98f * clamp01 (st.filterResonance));
        if (useFilter)
            for (auto& f : filter)
                f.set (st.filterCutoff, sampleRate, damping);
        auto runFilter = [&] (int c, float x)
        {
            float bp = 0.0f, hp = 0.0f;
            const float lp = filter[(size_t) c].process (x, bp, hp);
            return st.filterType == 1 ? bp * damping : (st.filterType == 2 ? hp : lp);
        };

        const float amount = driveDb / 48.0f;
        const float levels = std::exp2 (16.0f - amount * 14.0f);
        float holdLen = (1.0f + amount * 15.0f) * (float) factor;
        if (type == kDownsample)
            holdLen = std::max (1.0f, sampleRate / downsampleRate (driveDb));
        const bool holds = type == kBitcrush || type == kDownsample;

        float* bufs[2] = { L, R };
        for (int s = 0; s < n; ++s)
        {
            bool hold = false;
            if (holds)
            {
                crushCounter += 1.0f;
                hold = crushCounter < holdLen;
                if (! hold)
                    crushCounter -= holdLen;
            }
            for (int c = 0; c < 2; ++c)
            {
                const float dry = bufs[c][s];
                const float x = st.filterMode == kFilterPre ? runFilter (c, dry) : dry;
                float y;
                switch (type)
                {
                    case kHardClip: y = std::clamp (g * x, -1.0f, 1.0f); break;
                    case kFold: y = std::sin (g * x * kPi * 0.5f); break;
                    case kTube: y = dc[(size_t) c].highpass (std::tanh (g * x + 0.3f) - std::tanh (0.3f)); break;
                    case kBitcrush:
                        if (! hold)
                            crushHold[(size_t) c] = std::round (x * levels) / levels;
                        y = crushHold[(size_t) c];
                        break;
                    case kLinearFold:
                    {
                        // Triangle fold: reflects the signal back at +/-1 as often as the drive needs.
                        float t = (g * x + 1.0f) * 0.25f;
                        t -= std::floor (t);
                        y = 1.0f - 4.0f * std::abs (t - 0.5f);
                        break;
                    }
                    case kDownsample:
                        if (! hold)
                            crushHold[(size_t) c] = x;
                        y = crushHold[(size_t) c];
                        break;
                    default: y = std::tanh (g * x); break;
                }
                if (st.filterMode == kFilterPost)
                    y = runFilter (c, y);
                y = tone[(size_t) (c * 2 + 1)].lowpass (tone[(size_t) (c * 2)].lowpass (y));
                bufs[c][s] = dry + wet * (y - dry);
            }
        }
    }

private:
    float sampleRate = 44100.0f;
    int factor = 1;
    std::array<OnePole, 4> tone;
    std::array<OnePole, 2> dc;
    std::array<Svf, 2> filter;
    std::array<float, 2> crushHold {};
    float crushCounter = 0.0f;
};

} // namespace autosynth::dsp
