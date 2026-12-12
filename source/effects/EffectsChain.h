#pragma once

#include "dsp/DspUtils.h"
#include "engine/ParamIndices.h"

#include <array>

namespace autosynth
{

// Master effects, in fixed order: Distortion, Compressor, Chorus, Phaser, EQ, Delay, Reverb.
// Each effect has an enable switch (faded to avoid clicks) and a dry/wet mix.
class EffectsChain
{
public:
    void prepare (double sampleRate);
    void reset();

    // Processes n (<= 16) samples in place. `p` = plain parameter values (modulated).
    void process (float* L, float* R, int n, const float* p, double tempo) noexcept;

private:
    struct Fade
    {
        float gain = 0.0f;
        // Returns false when the effect is fully off and can be skipped.
        bool update (bool enabled, int n, float sampleRate, bool& justStarted) noexcept
        {
            justStarted = enabled && gain == 0.0f;
            const float step = (float) n / (0.01f * sampleRate);
            gain = enabled ? std::min (1.0f, gain + step) : std::max (0.0f, gain - step);
            return gain > 0.0f || enabled;
        }
    };

    void distortion (float* L, float* R, int n, const float* p, float wet) noexcept;
    void compressor (float* L, float* R, int n, const float* p, float wet) noexcept;
    void chorus (float* L, float* R, int n, const float* p, float wet) noexcept;
    void phaser (float* L, float* R, int n, const float* p, float wet) noexcept;
    void eq (float* L, float* R, int n, const float* p, float wet) noexcept;
    void delay (float* L, float* R, int n, const float* p, float wet, double tempo) noexcept;
    void reverb (float* L, float* R, int n, const float* p, float wet) noexcept;

    const ParamIndices& P = ParamIndices::get();
    float sr = 44100.0f;

    std::array<Fade, 7> fades;

    // distortion
    std::array<dsp::OnePole, 4> distTone;
    std::array<dsp::OnePole, 2> distDc;
    std::array<float, 2> crushHold {};
    float crushCounter = 0.0f;

    // compressor
    float compEnv = 0.0f;

    // chorus
    std::array<dsp::DelayLine, 2> chorusLines;
    float chorusPhase = 0.0f;
    std::array<float, 2> chorusFb {};

    // phaser
    std::array<std::array<float, 6>, 2> phaserZ {};
    std::array<float, 2> phaserFb {};
    float phaserPhase = 0.0f;

    // eq
    std::array<std::array<dsp::Biquad, 3>, 2> eqBands;
    std::array<float, 7> eqCache {};

    // delay
    std::array<dsp::DelayLine, 2> delayLines;
    std::array<dsp::OnePole, 2> delayLp, delayHp;
    float delaySamples = -1.0f;

    // reverb
    static constexpr int kLines = 8;
    std::array<dsp::DelayLine, kLines> fdn;
    std::array<dsp::OnePole, kLines> fdnDamp;
    std::array<dsp::DelayLine, 2> preDelay;
    std::array<dsp::DelayLine, 4> diffusers;
    std::array<float, 4> diffuserLen {};
    std::array<float, kLines> fdnLen {};
};

} // namespace autosynth
