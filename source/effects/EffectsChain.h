#pragma once

#include "dsp/Distortion.h"
#include "dsp/DspUtils.h"
#include "dsp/MultiFilter.h"
#include "engine/ParamIndices.h"

#include <array>

namespace autosynth
{

// Distortion settings from plain parameter values (shared by the global and per-voice distortion).
inline dsp::Distortion::Settings distortionSettings (const float* p, const ParamIndices& P, float wet) noexcept
{
    dsp::Distortion::Settings s;
    s.type = (int) p[P.distType];
    s.driveDb = p[P.distDrive];
    s.toneHz = p[P.distTone];
    s.wet = wet;
    s.filterMode = (int) p[P.distFilterMode];
    s.filterType = (int) p[P.distFilterType];
    s.filterCutoff = p[P.distFilterCutoff];
    s.filterResonance = p[P.distFilterResonance];
    return s;
}

// EQ shelf / pass-band Q from a resonance of 0..1 (0 = 0.707, the old fixed shelf Q; 1 = Q 4.0).
inline float eqResonanceQ (float resonance) noexcept { return 0.707f * std::exp2 (2.5f * dsp::clamp01 (resonance)); }

// Master effects: Distortion, Compressor, Chorus, Flanger, Phaser, Filter FX, EQ, Delay, Reverb
// (choices::effects()), in the order the fxorder_* parameters set (ascending position, ties in
// the default order). Each effect has an enable switch (faded to avoid clicks) and a dry/wet mix.
// When the order changes, the chain's output ducks for a few milliseconds, the new order takes
// over at silence and the output fades back in.
// The global distortion runs separately, at the oversampled rate before decimation, while it is
// first in the chain (or inside each voice in Per Voice mode); placed later it runs in process()
// at the host rate.
class EffectsChain
{
public:
    enum Effect { kDist = 0, kComp, kChorus, kFlanger, kPhaser, kFilterFx, kEq, kDelay, kReverb };

    void prepare (double sampleRate);
    void reset();

    // Effect order from the fxorder_* values: a stable sort by position.
    static std::array<int, kNumEffects> resolveOrder (const float* p) noexcept;

    // Call once per control block before the distortion and process(): reads the wanted order
    // and switches to it once the duck has reached silence (immediately after a reset).
    // perVoiceDistortion: the distortion runs in the voices, so the chain skips it.
    void updateOrder (const float* p, bool perVoiceDistortion) noexcept;
    // The order in use (effect indices).
    const std::array<int, kNumEffects>& order() const noexcept { return current; }
    // True while the global distortion runs before decimation (it is first, or Per Voice).
    bool distortionBeforeChain() const noexcept { return perVoiceDist || current[0] == kDist; }

    // Processes n (<= 16) samples in place. `p` = plain parameter values (modulated).
    // Runs every effect in the current order (the distortion only when it is not before the chain).
    void process (float* L, float* R, int n, const float* p, double tempo) noexcept;

    // Advances the distortion's enable fade by n host-rate samples and returns its gain (0..1).
    float advanceDistortionFade (bool enabled, int n) noexcept;
    // Global distortion on the oversampled sum: nOs samples at the host rate * factor.
    void distortion (float* L, float* R, int nOs, int factor, const float* p, float fadeGain) noexcept;

    // Multiband compressor gain (dB) per band at the last processed sample (tests, displays).
    const std::array<float, 3>& multibandGainDb() const noexcept { return bandGainDb; }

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
    void flanger (float* L, float* R, int n, const float* p, float wet, double tempo) noexcept;
    void filterFx (float* L, float* R, int n, const float* p, float wet) noexcept;
    void phaser (float* L, float* R, int n, const float* p, float wet) noexcept;
    void eq (float* L, float* R, int n, const float* p, float wet) noexcept;
    void delay (float* L, float* R, int n, const float* p, float wet, double tempo) noexcept;
    void reverb (float* L, float* R, int n, const float* p, float wet) noexcept;

    const ParamIndices& P = ParamIndices::get();
    float sr = 44100.0f;

    std::array<Fade, kNumEffects> fades;

    // order
    std::array<int, kNumEffects> current {}, wanted {};
    bool orderPrimed = false, perVoiceDist = false;
    float orderGain = 1.0f;

    // distortion (oversampled before the chain, or at the host rate inside it)
    dsp::Distortion dist, distHost;
    int distFactor = 0;

    // flanger
    std::array<dsp::DelayLine, 2> flangerLines;
    float flangerPhase = 0.0f;
    std::array<float, 2> flangerFb {};

    // filter fx
    dsp::StereoMultiFilter fxFilter;

    // compressor (single band)
    float compEnv = 0.0f;
    // multiband: Linkwitz-Riley 4th-order crossovers (two Butterworth biquads each). The low band
    // also passes through the high crossover's all-pass (its LP + HP), so the bands sum flat.
    struct Lr4
    {
        std::array<dsp::Biquad, 2> lp, hp;
        void reset() noexcept { for (auto& b : lp) b.reset(); for (auto& b : hp) b.reset(); }
        void split (float x, float& low, float& high) noexcept
        {
            low = lp[1].process (lp[0].process (x));
            high = hp[1].process (hp[0].process (x));
        }
    };
    void multibandCompressor (float* L, float* R, int n, const float* p, float wet) noexcept;
    std::array<Lr4, 2> xoverLow, xoverHigh, lowAllpass;  // per channel
    float xoverLowHz = -1.0f, xoverHighHz = -1.0f;
    std::array<float, 3> bandEnv {};
    std::array<float, 3> bandGainDb {};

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
    std::array<float, 12> eqCache {};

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
    float reverbModPhase = 0.0f;
    std::array<std::array<dsp::Biquad, 2>, 2> reverbShelves;  // [channel][low, high]
    std::array<float, 4> reverbShelfCache {};
};

} // namespace autosynth
