#pragma once

// Stereo multimode filter shared by the voices (Filter 1 / 2) and the Filter FX effect.
// Built from the topology-preserving-transform state-variable filter (Zavalishin, "The Art of
// VA Filter Design"), a feedback comb and three band-pass formants. Allocation-free after prepare().
//
// Types, in the order of choices::filterTypes():
//   0 LP12, 1 LP24, 2 HP12, 3 HP24, 4 BP12, 5 BP24, 6 Notch, 7 Comb +, 8 Comb -, 9 Formant,
//   10 Blend 12, 11 Blend 24 (continuous LP -> BP -> HP morph), 12 Notch Spread (two notches).

#include "dsp/DspUtils.h"
#include "dsp/Wavetable.h"

#include <array>

namespace autosynth::dsp
{

enum FilterType
{
    kFilterLp12 = 0,
    kFilterLp24,
    kFilterHp12,
    kFilterHp24,
    kFilterBp12,
    kFilterBp24,
    kFilterNotch,
    kFilterCombPlus,
    kFilterCombMinus,
    kFilterFormant,
    kFilterBlend12,
    kFilterBlend24,
    kFilterNotchSpread,
    kNumFilterTypes
};

// Weights of the low-pass, (unity-peak) band-pass and high-pass outputs for a blend of 0..1:
// 0 = low-pass, 0.5 = band-pass, 1 = high-pass, linear crossfades in between.
inline void blendWeights (float blend, float& lp, float& bp, float& hp) noexcept
{
    const float b = clamp01 (blend);
    if (b < 0.5f)
    {
        const float t = 2.0f * b;
        lp = 1.0f - t;
        bp = t;
        hp = 0.0f;
    }
    else
    {
        const float t = 2.0f * b - 1.0f;
        lp = 0.0f;
        bp = 1.0f - t;
        hp = t;
    }
}

class StereoMultiFilter
{
public:
    struct Settings
    {
        int type = kFilterLp12;
        float cutoff = 1000.0f;
        float resonance = 0.0f;   // 0..1
        float driveDb = 0.0f;
        float vowel = 0.0f;       // formant: A (0) .. U (1)
        float blend = 0.0f;       // blend types: LP (0) .. BP (0.5) .. HP (1)
        float spreadOct = 1.0f;   // notch spread: each notch sits this many octaves from the cutoff
    };

    void prepare (float maxSampleRate)
    {
        sampleRate = maxSampleRate;
        for (auto& c : comb)
            c.prepare ((int) (maxSampleRate / 20.0f) + 8);
        reset();
    }

    void setSampleRate (float sr) noexcept
    {
        sampleRate = sr;
        reset();
    }

    void reset() noexcept
    {
        for (auto& s : s1) s.reset();
        for (auto& s : s2) s.reset();
        for (auto& f : formant)
            for (auto& s : f) s.reset();
        for (auto& c : comb) c.reset();
    }

    // Sets channel `ch` (0 left, 1 right, -1 both).
    void update (int ch, const Settings& s) noexcept
    {
        type = std::clamp (s.type, 0, kNumFilterTypes - 1);
        const float resonance = clamp01 (s.resonance);
        const float cutoff = s.cutoff;
        const int c0 = ch < 0 ? 0 : ch, c1 = ch < 0 ? 1 : ch;
        for (int c = c0; c <= c1; ++c)
        {
            const auto cc = (size_t) c;
            useDrive[cc] = s.driveDb > 0.05f;
            drive[cc] = dbToGain (s.driveDb);
            blendWeights (s.blend, wLp[cc], wBp[cc], wHp[cc]);

            switch (type)
            {
                case kFilterLp12: case kFilterHp12: case kFilterBp12: case kFilterNotch: case kFilterBlend12:
                    k1[cc] = 2.0f * (1.0f - 0.98f * resonance);
                    s1[cc].set (cutoff, sampleRate, k1[cc]);
                    break;
                case kFilterLp24: case kFilterHp24: case kFilterBp24: case kFilterBlend24:
                    // Butterworth first stage, resonant second stage.
                    k1[cc] = 1.8478f;
                    k2[cc] = 0.7654f * (1.0f - 0.97f * resonance);
                    s1[cc].set (cutoff, sampleRate, k1[cc]);
                    s2[cc].set (cutoff, sampleRate, k2[cc]);
                    break;
                case kFilterNotchSpread:
                {
                    const float spread = std::exp2 (std::clamp (s.spreadOct, 0.0f, 4.0f));
                    k1[cc] = 2.0f * (1.0f - 0.98f * resonance);
                    s1[cc].set (cutoff / spread, sampleRate, k1[cc]);
                    s2[cc].set (cutoff * spread, sampleRate, k1[cc]);
                    break;
                }
                case kFilterCombPlus: case kFilterCombMinus:
                    combDelay[cc] = std::clamp (sampleRate / std::max (cutoff, 20.0f), 1.0f, (float) comb[0].capacity());
                    combFeedback[cc] = (type == kFilterCombPlus ? 1.0f : -1.0f) * resonance * 0.98f;
                    break;
                case kFilterFormant:
                default:
                {
                    float f[3];
                    VowelFormants::get (s.vowel, f);
                    const float shift = std::clamp (cutoff / 1000.0f, 0.25f, 4.0f);
                    formantK[cc] = 1.0f / (4.0f + resonance * 16.0f);
                    for (int m = 0; m < 3; ++m)
                        formant[(size_t) m][cc].set (f[m] * shift, sampleRate, formantK[cc]);
                    break;
                }
            }
        }
    }

    // Filters n samples in place; mixL/mixR are the dry/wet balance per channel.
    void process (float* L, float* R, int n, float mixL, float mixR) noexcept
    {
        const float mix[2] = { mixL, mixR };
        float bp = 0.0f, hp = 0.0f;
        switch (type)
        {
            case kFilterLp12: forEach (L, R, n, mix, [&] (int c, float x) { return s1[(size_t) c].process (x, bp, hp); }); break;
            case kFilterLp24: forEach (L, R, n, mix, [&] (int c, float x)
                                       { return s2[(size_t) c].process (s1[(size_t) c].process (x, bp, hp), bp, hp); }); break;
            case kFilterHp12: forEach (L, R, n, mix, [&] (int c, float x) { s1[(size_t) c].process (x, bp, hp); return hp; }); break;
            case kFilterHp24: forEach (L, R, n, mix, [&] (int c, float x)
                                       {
                                           s1[(size_t) c].process (x, bp, hp);
                                           s2[(size_t) c].process (hp, bp, hp);
                                           return hp;
                                       }); break;
            case kFilterBp12: forEach (L, R, n, mix, [&] (int c, float x) { s1[(size_t) c].process (x, bp, hp); return bp * k1[(size_t) c]; }); break;
            case kFilterBp24: forEach (L, R, n, mix, [&] (int c, float x)
                                       {
                                           s1[(size_t) c].process (x, bp, hp);
                                           s2[(size_t) c].process (bp * k1[(size_t) c], bp, hp);
                                           return bp * k2[(size_t) c];
                                       }); break;
            case kFilterNotch: forEach (L, R, n, mix, [&] (int c, float x) { s1[(size_t) c].process (x, bp, hp); return x - k1[(size_t) c] * bp; }); break;
            case kFilterBlend12:
                forEach (L, R, n, mix, [&] (int c, float x)
                         {
                             const auto cc = (size_t) c;
                             const float lp = s1[cc].process (x, bp, hp);
                             return wLp[cc] * lp + wBp[cc] * k1[cc] * bp + wHp[cc] * hp;
                         });
                break;
            case kFilterBlend24:
                forEach (L, R, n, mix, [&] (int c, float x)
                         {
                             const auto cc = (size_t) c;
                             const float lp1 = s1[cc].process (x, bp, hp);
                             const float y1 = wLp[cc] * lp1 + wBp[cc] * k1[cc] * bp + wHp[cc] * hp;
                             const float lp2 = s2[cc].process (y1, bp, hp);
                             return wLp[cc] * lp2 + wBp[cc] * k2[cc] * bp + wHp[cc] * hp;
                         });
                break;
            case kFilterNotchSpread:
                forEach (L, R, n, mix, [&] (int c, float x)
                         {
                             const auto cc = (size_t) c;
                             s1[cc].process (x, bp, hp);
                             const float y1 = x - k1[cc] * bp;
                             s2[cc].process (y1, bp, hp);
                             return y1 - k1[cc] * bp;
                         });
                break;
            case kFilterCombPlus: case kFilterCombMinus:
                forEach (L, R, n, mix, [&] (int c, float x)
                         {
                             auto& d = comb[(size_t) c];
                             const float fb = combFeedback[(size_t) c];
                             const float y = x + fb * d.read (combDelay[(size_t) c]);
                             d.push (y);
                             return y * (1.0f - 0.5f * std::abs (fb));
                         });
                break;
            default:
                forEach (L, R, n, mix, [&] (int c, float x)
                         {
                             float y = 0.0f;
                             for (int m = 0; m < 3; ++m)
                             {
                                 formant[(size_t) m][(size_t) c].process (x, bp, hp);
                                 y += VowelFormants::gain[m] * bp * formantK[(size_t) c];
                             }
                             return y * 2.0f;
                         });
                break;
        }
    }

private:
    template <typename Fn>
    void forEach (float* L, float* R, int n, const float* mix, Fn&& fn) noexcept
    {
        float* bufs[2] = { L, R };
        for (int c = 0; c < 2; ++c)
        {
            float* b = bufs[c];
            const bool drv = useDrive[(size_t) c];
            const float g = drive[(size_t) c], m = mix[c];
            for (int i = 0; i < n; ++i)
            {
                const float dry = b[i];
                const float x = drv ? std::tanh (g * dry) : dry;
                const float y = fn (c, x);
                b[i] = dry + m * (y - dry);
            }
        }
    }

    float sampleRate = 44100.0f;
    int type = 0;
    std::array<float, 2> drive { 1.0f, 1.0f }, k1 { 1.4f, 1.4f }, k2 { 0.77f, 0.77f }, combDelay { 100.0f, 100.0f },
        combFeedback {}, formantK { 0.1f, 0.1f }, wLp { 1.0f, 1.0f }, wBp {}, wHp {};
    std::array<bool, 2> useDrive {};
    std::array<Svf, 2> s1, s2;
    std::array<std::array<Svf, 2>, 3> formant;
    std::array<DelayLine, 2> comb;
};

} // namespace autosynth::dsp
