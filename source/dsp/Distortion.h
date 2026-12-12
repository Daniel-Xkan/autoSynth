#pragma once

// The distortion stage (soft clip, hard clip, fold, tube, bitcrush + tone filter).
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
    void setSampleRate (float newSampleRate, int newFactor) noexcept
    {
        sampleRate = newSampleRate;
        factor = std::max (1, newFactor);
    }

    void reset() noexcept
    {
        for (auto& f : tone) f.reset();
        for (auto& f : dc) f.reset();
        crushHold = {};
        crushCounter = 0.0f;
    }

    // Processes n samples in place. wet = dry/wet amount (0 leaves the signal untouched).
    void process (float* L, float* R, int n, int type, float driveDb, float toneHz, float wet) noexcept
    {
        const float g = dbToGain (driveDb);
        for (int i = 0; i < 2; ++i)
        {
            tone[(size_t) (i * 2)].setLowpass (sampleRate, toneHz);
            tone[(size_t) (i * 2 + 1)].setLowpass (sampleRate, toneHz);
            dc[(size_t) i].setLowpass (sampleRate, 10.0f);
        }
        const float amount = driveDb / 48.0f;
        const float levels = std::exp2 (16.0f - amount * 14.0f);
        const float holdLen = (1.0f + amount * 15.0f) * (float) factor;

        float* bufs[2] = { L, R };
        for (int s = 0; s < n; ++s)
        {
            bool hold = false;
            if (type == 4)
            {
                crushCounter += 1.0f;
                hold = crushCounter < holdLen;
                if (! hold)
                    crushCounter -= holdLen;
            }
            for (int c = 0; c < 2; ++c)
            {
                const float x = bufs[c][s];
                float y;
                switch (type)
                {
                    case 1: y = std::clamp (g * x, -1.0f, 1.0f); break;
                    case 2: y = std::sin (g * x * kPi * 0.5f); break;
                    case 3: y = dc[(size_t) c].highpass (std::tanh (g * x + 0.3f) - std::tanh (0.3f)); break;
                    case 4:
                        if (! hold)
                            crushHold[(size_t) c] = std::round (x * levels) / levels;
                        y = crushHold[(size_t) c];
                        break;
                    default: y = std::tanh (g * x); break;
                }
                y = tone[(size_t) (c * 2 + 1)].lowpass (tone[(size_t) (c * 2)].lowpass (y));
                bufs[c][s] = x + wet * (y - x);
            }
        }
    }

private:
    float sampleRate = 44100.0f;
    int factor = 1;
    std::array<OnePole, 4> tone;
    std::array<OnePole, 2> dc;
    std::array<float, 2> crushHold {};
    float crushCounter = 0.0f;
};

} // namespace autosynth::dsp
