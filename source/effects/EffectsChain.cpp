#include "effects/EffectsChain.h"

#include <cmath>

namespace autosynth
{
using namespace dsp;

void EffectsChain::prepare (double sampleRate)
{
    sr = (float) sampleRate;
    for (auto& l : chorusLines)
        l.prepare ((int) (0.08f * sr));
    for (auto& l : delayLines)
        l.prepare ((int) (4.0f * sr));
    for (auto& l : fdn)
        l.prepare ((int) (0.16f * sr));
    for (auto& l : preDelay)
        l.prepare ((int) (0.25f * sr));
    const float diffMs[4] = { 4.77f, 3.59f, 12.73f, 9.31f };
    for (int i = 0; i < 4; ++i)
    {
        diffusers[(size_t) i].prepare ((int) (0.02f * sr));
        diffuserLen[(size_t) i] = diffMs[i] * 0.001f * sr;
    }
    reset();
}

void EffectsChain::reset()
{
    for (auto& f : fades) f.gain = 0.0f;
    for (auto& f : distTone) f.reset();
    for (auto& f : distDc) f.reset();
    crushHold = {};
    crushCounter = 0.0f;
    compEnv = 0.0f;
    for (auto& l : chorusLines) l.reset();
    chorusFb = {};
    phaserZ = {};
    phaserFb = {};
    for (auto& ch : eqBands)
        for (auto& b : ch) b.reset();
    eqCache.fill (-12345.0f);
    for (auto& l : delayLines) l.reset();
    for (auto& f : delayLp) f.reset();
    for (auto& f : delayHp) f.reset();
    delaySamples = -1.0f;
    for (auto& l : fdn) l.reset();
    for (auto& f : fdnDamp) f.reset();
    for (auto& l : preDelay) l.reset();
    for (auto& l : diffusers) l.reset();
}

void EffectsChain::process (float* L, float* R, int n, const float* p, double tempo) noexcept
{
    const int enableIds[7] = { P.distEnable, P.compEnable, P.chorusEnable, P.phaserEnable, P.eqEnable, P.delayEnable, P.reverbEnable };
    const int mixIds[7] = { P.distMix, P.compMix, P.chorusMix, P.phaserMix, P.eqMix, P.delayMix, P.reverbMix };

    for (int e = 0; e < 7; ++e)
    {
        bool justStarted = false;
        auto& fade = fades[(size_t) e];
        if (! fade.update (p[enableIds[e]] > 0.5f, n, sr, justStarted))
            continue;
        const float wet = fade.gain * clamp01 (p[mixIds[e]]);
        switch (e)
        {
            case 0: distortion (L, R, n, p, wet); break;
            case 1: compressor (L, R, n, p, wet); break;
            case 2: chorus (L, R, n, p, wet); break;
            case 3: phaser (L, R, n, p, wet); break;
            case 4: eq (L, R, n, p, wet); break;
            case 5: delay (L, R, n, p, wet, tempo); break;
            default: reverb (L, R, n, p, wet); break;
        }
    }
}

//==============================================================================
void EffectsChain::distortion (float* L, float* R, int n, const float* p, float wet) noexcept
{
    const int type = (int) p[P.distType];
    const float driveDb = p[P.distDrive];
    const float g = dbToGain (driveDb);
    for (int i = 0; i < 2; ++i)
    {
        distTone[(size_t) (i * 2)].setLowpass (sr, p[P.distTone]);
        distTone[(size_t) (i * 2 + 1)].setLowpass (sr, p[P.distTone]);
        distDc[(size_t) i].setLowpass (sr, 10.0f);
    }
    const float amount = driveDb / 48.0f;
    const float levels = std::exp2 (16.0f - amount * 14.0f);
    const float holdLen = 1.0f + amount * 15.0f;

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
                case 3: y = distDc[(size_t) c].highpass (std::tanh (g * x + 0.3f) - std::tanh (0.3f)); break;
                case 4:
                    if (! hold)
                        crushHold[(size_t) c] = std::round (x * levels) / levels;
                    y = crushHold[(size_t) c];
                    break;
                default: y = std::tanh (g * x); break;
            }
            y = distTone[(size_t) (c * 2 + 1)].lowpass (distTone[(size_t) (c * 2)].lowpass (y));
            bufs[c][s] = x + wet * (y - x);
        }
    }
}

void EffectsChain::compressor (float* L, float* R, int n, const float* p, float wet) noexcept
{
    const float threshold = p[P.compThreshold];
    const float ratio = std::max (1.0f, p[P.compRatio]);
    const float attack = std::exp (-1.0f / (std::max (0.05f, p[P.compAttack]) * 0.001f * sr));
    const float release = std::exp (-1.0f / (std::max (1.0f, p[P.compRelease]) * 0.001f * sr));
    const float makeup = dbToGain (p[P.compMakeup]);
    for (int s = 0; s < n; ++s)
    {
        const float level = std::max (std::abs (L[s]), std::abs (R[s]));
        const float coef = level > compEnv ? attack : release;
        compEnv = level + coef * (compEnv - level);
        const float over = gainToDb (compEnv) - threshold;
        const float reductionDb = over > 0.0f ? over * (1.0f - 1.0f / ratio) : 0.0f;
        const float g = dbToGain (-reductionDb) * makeup;
        L[s] += wet * (L[s] * g - L[s]);
        R[s] += wet * (R[s] * g - R[s]);
    }
}

void EffectsChain::chorus (float* L, float* R, int n, const float* p, float wet) noexcept
{
    const float rate = p[P.chorusRate];
    const float depth = clamp01 (p[P.chorusDepth]);
    const float baseMs = p[P.chorusDelay];
    const float fb = p[P.chorusFeedback];
    float* bufs[2] = { L, R };
    for (int s = 0; s < n; ++s)
    {
        chorusPhase += rate / sr;
        if (chorusPhase >= 1.0f)
            chorusPhase -= 1.0f;
        for (int c = 0; c < 2; ++c)
        {
            auto& line = chorusLines[(size_t) c];
            const float x = bufs[c][s];
            line.push (x + fb * chorusFb[(size_t) c]);
            float y = 0.0f;
            for (int v = 0; v < 2; ++v)
            {
                const float ph = chorusPhase + 0.25f * (float) c + 0.5f * (float) v;
                const float mod = std::sin (kTwoPi * ph);
                const float ms = std::max (0.5f, baseMs * (1.0f + 0.5f * depth * mod));
                y += line.read (ms * 0.001f * sr);
            }
            y *= 0.5f;
            chorusFb[(size_t) c] = y;
            bufs[c][s] = x + wet * (y - x);
        }
    }
}

void EffectsChain::phaser (float* L, float* R, int n, const float* p, float wet) noexcept
{
    const float rate = p[P.phaserRate];
    const float depth = clamp01 (p[P.phaserDepth]);
    const float centre = p[P.phaserCentre];
    const float fb = p[P.phaserFeedback];
    phaserPhase += rate * (float) n / sr;
    phaserPhase -= std::floor (phaserPhase);

    float* bufs[2] = { L, R };
    for (int c = 0; c < 2; ++c)
    {
        const float lfo = std::sin (kTwoPi * (phaserPhase + 0.25f * (float) c));
        const float f = std::clamp (centre * std::exp2 (2.0f * depth * lfo), 20.0f, sr * 0.45f);
        const float t = std::tan (kPi * f / sr);
        const float a = (t - 1.0f) / (t + 1.0f);
        auto& z = phaserZ[(size_t) c];
        for (int s = 0; s < n; ++s)
        {
            const float x = bufs[c][s];
            float y = x + fb * phaserFb[(size_t) c];
            for (int k = 0; k < 6; ++k)
            {
                const float out = a * y + z[(size_t) k];
                z[(size_t) k] = y - a * out;
                y = out;
            }
            phaserFb[(size_t) c] = y;
            const float wetSig = 0.5f * (x + y);  // notches come from summing with the dry signal
            bufs[c][s] = x + wet * (wetSig - x);
        }
    }
}

void EffectsChain::eq (float* L, float* R, int n, const float* p, float wet) noexcept
{
    const float vals[7] = { p[P.eqLowFreq], p[P.eqLowGain], p[P.eqMidFreq], p[P.eqMidGain],
                            p[P.eqMidQ], p[P.eqHighFreq], p[P.eqHighGain] };
    if (! std::equal (std::begin (vals), std::end (vals), eqCache.begin()))
    {
        std::copy (std::begin (vals), std::end (vals), eqCache.begin());
        for (auto& ch : eqBands)
        {
            ch[0].lowShelf (sr, vals[0], vals[1]);
            ch[1].peak (sr, vals[2], vals[3], vals[4]);
            ch[2].highShelf (sr, vals[5], vals[6]);
        }
    }
    float* bufs[2] = { L, R };
    for (int c = 0; c < 2; ++c)
    {
        auto& b = eqBands[(size_t) c];
        for (int s = 0; s < n; ++s)
        {
            const float x = bufs[c][s];
            const float y = b[2].process (b[1].process (b[0].process (x)));
            bufs[c][s] = x + wet * (y - x);
        }
    }
}

void EffectsChain::delay (float* L, float* R, int n, const float* p, float wet, double tempo) noexcept
{
    float ms = p[P.delayTime];
    if (p[P.delaySync] > 0.5f)
        ms = (float) (60000.0 / tempo * syncDivisionInBeats ((int) p[P.delayDivision]));
    const float targetSamples = std::clamp (ms * 0.001f * sr, 1.0f, (float) delayLines[0].capacity());
    if (delaySamples < 0.0f)
        delaySamples = targetSamples;
    const float fb = p[P.delayFeedback];
    const bool pingPong = p[P.delayPingPong] > 0.5f;
    for (int c = 0; c < 2; ++c)
    {
        delayLp[(size_t) c].setLowpass (sr, p[P.delayHighCut]);
        delayHp[(size_t) c].setLowpass (sr, p[P.delayLowCut]);
    }
    const float smooth = 1.0f - std::exp (-1.0f / (0.05f * sr));
    for (int s = 0; s < n; ++s)
    {
        delaySamples += (targetSamples - delaySamples) * smooth;
        const float dL = delayLines[0].read (delaySamples);
        const float dR = delayLines[1].read (delaySamples);
        const float fL = delayHp[0].highpass (delayLp[0].lowpass (dL));
        const float fR = delayHp[1].highpass (delayLp[1].lowpass (dR));
        if (pingPong)
        {
            delayLines[0].push (0.5f * (L[s] + R[s]) + fb * fR);
            delayLines[1].push (fb * fL);
        }
        else
        {
            delayLines[0].push (L[s] + fb * fL);
            delayLines[1].push (R[s] + fb * fR);
        }
        L[s] += wet * (dL - L[s]);
        R[s] += wet * (dR - R[s]);
    }
}

void EffectsChain::reverb (float* L, float* R, int n, const float* p, float wet) noexcept
{
    static constexpr float baseMs[kLines] = { 29.7f, 37.1f, 41.1f, 43.7f, 53.3f, 59.9f, 67.7f, 73.1f };
    const float sizeScale = 0.4f + 1.6f * clamp01 (p[P.reverbSize]);
    const float rt60 = std::max (0.05f, p[P.reverbDecay]);
    float gains[kLines];
    for (int k = 0; k < kLines; ++k)
    {
        fdnLen[(size_t) k] = std::min (baseMs[k] * sizeScale * 0.001f * sr, (float) fdn[(size_t) k].capacity());
        gains[k] = std::pow (10.0f, -3.0f * fdnLen[(size_t) k] / (rt60 * sr));
        fdnDamp[(size_t) k].setLowpass (sr, p[P.reverbDamping]);
    }
    const float pre = std::max (1.0f, p[P.reverbPreDelay] * 0.001f * sr);
    const float width = clamp01 (p[P.reverbWidth]);

    for (int s = 0; s < n; ++s)
    {
        preDelay[0].push (L[s]);
        preDelay[1].push (R[s]);
        float inL = preDelay[0].read (pre);
        float inR = preDelay[1].read (pre);

        // Input diffusion: two Schroeder all-passes per side.
        for (int d = 0; d < 4; ++d)
        {
            float& x = d < 2 ? inL : inR;
            auto& line = diffusers[(size_t) d];
            const float delayed = line.read (diffuserLen[(size_t) d]);
            const float v = x + 0.6f * delayed;
            line.push (v);
            x = delayed - 0.6f * v;
        }

        float y[kLines];
        for (int k = 0; k < kLines; ++k)
            y[k] = fdnDamp[(size_t) k].lowpass (fdn[(size_t) k].read (fdnLen[(size_t) k])) * gains[k];

        // 8x8 Hadamard mix (normalised).
        for (int len = 1; len < kLines; len <<= 1)
            for (int i = 0; i < kLines; i += len << 1)
                for (int j = i; j < i + len; ++j)
                {
                    const float a = y[j], b = y[j + len];
                    y[j] = a + b;
                    y[j + len] = a - b;
                }
        const float norm = 0.35355339f;  // 1/sqrt(8)
        float outL = 0.0f, outR = 0.0f;
        for (int k = 0; k < kLines; ++k)
        {
            const float v = y[k] * norm;
            const float in = (k & 1) ? inR : inL;
            fdn[(size_t) k].push (v + in * 0.5f);
            if (k & 1)
                outR += v;
            else
                outL += v;
        }
        outL *= 0.5f;
        outR *= 0.5f;
        const float mid = 0.5f * (outL + outR), side = 0.5f * (outL - outR) * width;
        const float wL = mid + side, wR = mid - side;
        L[s] += wet * (wL - L[s]);
        R[s] += wet * (wR - R[s]);
    }
}

} // namespace autosynth
