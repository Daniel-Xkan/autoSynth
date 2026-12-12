#pragma once

#include "dsp/Distortion.h"
#include "dsp/DspUtils.h"
#include "engine/ParamIndices.h"

#include <array>

namespace autosynth
{

// Master effects, in fixed order: Distortion, Compressor, Chorus, Phaser, EQ, Delay, Reverb.
// Each effect has an enable switch (faded to avoid clicks) and a dry/wet mix.
// The distortion runs separately, at the oversampled rate before decimation
// (or inside each voice in Per Voice mode); process() runs the rest at the host rate.
class EffectsChain
{
public:
    void prepare (double sampleRate);
    void reset();

    // Processes n (<= 16) samples in place. `p` = plain parameter values (modulated).
    // Runs every effect after the distortion.
    void process (float* L, float* R, int n, const float* p, double tempo) noexcept;

    // Advances the distortion's enable fade by n host-rate samples and returns its gain (0..1).
    float advanceDistortionFade (bool enabled, int n) noexcept;
    // Global distortion on the oversampled sum: nOs samples at the host rate * factor.
    void distortion (float* L, float* R, int nOs, int factor, const float* p, float fadeGain) noexcept;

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
    dsp::Distortion dist;
    int distFactor = 0;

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
