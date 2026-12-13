#include "effects/EffectsChain.h"

#include <cmath>

namespace autosynth
{
using namespace dsp;

void EffectsChain::prepare (double sampleRate)
{
    sr = (float) sampleRate;
    distFactor = 0;  // re-applies the distortion's sample rate on next use
    for (auto& l : chorusLines)
        l.prepare ((int) (0.08f * sr));
    for (auto& l : flangerLines)
        l.prepare ((int) (0.025f * sr));
    fxFilter.prepare (sr);
    distHost.setSampleRate (sr, 1);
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
    dist.reset();
    distHost.reset();
    orderPrimed = false;
    orderGain = 1.0f;
    for (int e = 0; e < kNumEffects; ++e)
        current[(size_t) e] = wanted[(size_t) e] = e;
    for (auto& l : flangerLines) l.reset();
    flangerFb = {};
    flangerPhase = 0.0f;
    fxFilter.reset();
    compEnv = 0.0f;
    for (auto* xs : { &xoverLow, &xoverHigh, &lowAllpass })
        for (auto& x : *xs)
            x.reset();
    xoverLowHz = xoverHighHz = -1.0f;
    bandEnv = {};
    bandGainDb = {};
    reverbModPhase = 0.0f;
    for (auto& ch : reverbShelves)
        for (auto& b : ch)
            b.reset();
    reverbShelfCache.fill (-12345.0f);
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

std::array<int, kNumEffects> EffectsChain::resolveOrder (const float* p) noexcept
{
    const auto& P = ParamIndices::get();
    std::array<int, kNumEffects> o {};
    for (int e = 0; e < kNumEffects; ++e)
        o[(size_t) e] = e;
    std::stable_sort (o.begin(), o.end(), [&] (int a, int b)
                      { return std::lround (p[P.fxOrder[(size_t) a]]) < std::lround (p[P.fxOrder[(size_t) b]]); });
    return o;
}

void EffectsChain::updateOrder (const float* p, bool perVoiceDistortion) noexcept
{
    wanted = resolveOrder (p);
    if (! orderPrimed || (wanted != current && orderGain <= 0.0f))
    {
        const bool wasInChain = ! distortionBeforeChain();
        current = wanted;
        orderPrimed = true;
        if (! wasInChain && ! (perVoiceDistortion || current[0] == kDist))
            distHost.reset();
    }
    perVoiceDist = perVoiceDistortion;
}

void EffectsChain::process (float* L, float* R, int n, const float* p, double tempo) noexcept
{
    const int enableIds[kNumEffects] = { P.distEnable, P.compEnable, P.chorusEnable, P.flangerEnable, P.phaserEnable,
                                         P.filterFxEnable, P.eqEnable, P.delayEnable, P.reverbEnable };
    const int mixIds[kNumEffects] = { P.distMix, P.compMix, P.chorusMix, P.flangerMix, P.phaserMix, P.filterFxMix, P.eqMix, P.delayMix, P.reverbMix };

    for (int e : current)
    {
        if (e == kDist)
        {
            // Fade advanced by the engine (advanceDistortionFade); here only when it sits later in the chain.
            if (! distortionBeforeChain() && fades[0].gain > 0.0f)
                distHost.process (L, R, n, distortionSettings (p, P, fades[0].gain * clamp01 (p[P.distMix])));
            continue;
        }
        bool justStarted = false;
        auto& fade = fades[(size_t) e];
        if (! fade.update (p[enableIds[e]] > 0.5f, n, sr, justStarted))
            continue;
        const float wet = fade.gain * clamp01 (p[mixIds[e]]);
        switch (e)
        {
            case kComp:     compressor (L, R, n, p, wet); break;
            case kChorus:   chorus (L, R, n, p, wet); break;
            case kFlanger:  flanger (L, R, n, p, wet, tempo); break;
            case kPhaser:   phaser (L, R, n, p, wet); break;
            case kFilterFx: filterFx (L, R, n, p, wet); break;
            case kEq:       eq (L, R, n, p, wet); break;
            case kDelay:    delay (L, R, n, p, wet, tempo); break;
            default:        reverb (L, R, n, p, wet); break;
        }
    }

    // Order change: duck to silence (about 4 ms), switch (updateOrder), fade back in.
    const float target = wanted == current ? 1.0f : 0.0f;
    if (orderGain != 1.0f || target != 1.0f)
    {
        const float step = 1.0f / (0.004f * sr);
        for (int i = 0; i < n; ++i)
        {
            orderGain = target > orderGain ? std::min (target, orderGain + step) : std::max (target, orderGain - step);
            L[i] *= orderGain;
            R[i] *= orderGain;
        }
    }
}

void EffectsChain::flanger (float* L, float* R, int n, const float* p, float wet, double tempo) noexcept
{
    const float rate = p[P.flangerSync] > 0.5f ? (float) (tempo / 60.0 / syncDivisionInBeats ((int) p[P.flangerDivision])) : p[P.flangerRate];
    const float depth = 0.98f * clamp01 (p[P.flangerDepth]);
    const float baseSamples = p[P.flangerDelay] * 0.001f * sr;
    const float fb = std::clamp (p[P.flangerFeedback], -0.95f, 0.95f);
    const float offset = p[P.flangerStereoPhase] / 360.0f;
    const float maxSamples = (float) flangerLines[0].capacity();
    float* bufs[2] = { L, R };
    for (int s = 0; s < n; ++s)
    {
        flangerPhase += rate / sr;
        flangerPhase -= std::floor (flangerPhase);
        for (int c = 0; c < 2; ++c)
        {
            const float lfo = std::sin (kTwoPi * (flangerPhase + (c == 1 ? offset : 0.0f)));
            const float d = std::clamp (baseSamples * (1.0f + depth * lfo), 1.0f, maxSamples);
            auto& line = flangerLines[(size_t) c];
            const float x = bufs[c][s];
            line.push (x + fb * flangerFb[(size_t) c]);
            const float y = line.read (d);
            flangerFb[(size_t) c] = y;
            bufs[c][s] = x + wet * (y - x);
        }
    }
}

void EffectsChain::filterFx (float* L, float* R, int n, const float* p, float wet) noexcept
{
    StereoMultiFilter::Settings s;
    s.type = (int) p[P.filterFxType];
    s.cutoff = std::clamp (p[P.filterFxCutoff], 20.0f, 20000.0f);
    s.resonance = p[P.filterFxResonance];
    s.driveDb = p[P.filterFxDrive];
    s.blend = p[P.filterFxBlend];
    s.spreadOct = p[P.filterFxSpread];
    s.vowel = p[P.filterFxFormant];
    fxFilter.update (-1, s);
    fxFilter.process (L, R, n, wet, wet);
}

//==============================================================================
float EffectsChain::advanceDistortionFade (bool enabled, int n) noexcept
{
    bool justStarted = false;
    fades[0].update (enabled, n, sr, justStarted);
    if (justStarted)
    {
        dist.reset();
        distHost.reset();
    }
    return fades[0].gain;
}

void EffectsChain::distortion (float* L, float* R, int nOs, int factor, const float* p, float fadeGain) noexcept
{
    if (fadeGain <= 0.0f)
        return;
    if (factor != distFactor)
    {
        distFactor = factor;
        dist.setSampleRate (sr * (float) factor, factor);
    }
    dist.process (L, R, nOs, distortionSettings (p, P, fadeGain * clamp01 (p[P.distMix])));
}

void EffectsChain::compressor (float* L, float* R, int n, const float* p, float wet) noexcept
{
    if (p[P.compMode] > 0.5f)
    {
        multibandCompressor (L, R, n, p, wet);
        return;
    }
    const float input = dbToGain (p[P.compInputGain]);
    if (input != 1.0f)
        for (int s = 0; s < n; ++s)
        {
            // Input gain is part of the wet path: the dry share keeps the original level.
            const float dl = L[s], dr = R[s];
            L[s] = dl + wet * (dl * input - dl);
            R[s] = dr + wet * (dr * input - dr);
        }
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

void EffectsChain::multibandCompressor (float* L, float* R, int n, const float* p, float wet) noexcept
{
    const float f1 = std::clamp (p[P.compLowFreq], 20.0f, 0.45f * sr);
    const float f2 = std::clamp (std::max (p[P.compHighFreq], f1 * 1.05f), 20.0f, 0.45f * sr);
    constexpr float q = 0.70710678f;
    if (f1 != xoverLowHz)
    {
        xoverLowHz = f1;
        for (auto& x : xoverLow)
            for (int k = 0; k < 2; ++k)
            {
                x.lp[(size_t) k].lowPass (sr, f1, q);
                x.hp[(size_t) k].highPass (sr, f1, q);
            }
    }
    if (f2 != xoverHighHz)
    {
        xoverHighHz = f2;
        for (auto* xs : { &xoverHigh, &lowAllpass })
            for (auto& x : *xs)
                for (int k = 0; k < 2; ++k)
                {
                    x.lp[(size_t) k].lowPass (sr, f2, q);
                    x.hp[(size_t) k].highPass (sr, f2, q);
                }
    }

    const float input = dbToGain (p[P.compInputGain]);
    const float makeup = dbToGain (p[P.compMakeup]);
    const float attack = std::exp (-1.0f / (std::max (0.05f, p[P.compAttack]) * 0.001f * sr));
    const float release = std::exp (-1.0f / (std::max (1.0f, p[P.compRelease]) * 0.001f * sr));
    const float downSlope = (1.0f - 1.0f / std::max (1.0f, p[P.compRatio])) * clamp01 (p[P.compDownward]);
    const float upSlope = (1.0f - 1.0f / std::max (1.0f, p[P.compUpRatio])) * clamp01 (p[P.compUpward]);
    float thr[3], upThr[3], bandGain[3];
    for (int b = 0; b < 3; ++b)
    {
        thr[b] = p[P.compBandThreshold[(size_t) b]];
        upThr[b] = p[P.compBandUpThreshold[(size_t) b]];
        bandGain[b] = p[P.compBandGain[(size_t) b]];
    }

    for (int s = 0; s < n; ++s)
    {
        float band[2][3];
        float* io[2] = { L, R };
        for (int c = 0; c < 2; ++c)
        {
            const float x = io[c][s] * input;
            float low, rest, lowLp, lowHp;
            xoverLow[(size_t) c].split (x, low, rest);
            xoverHigh[(size_t) c].split (rest, band[c][1], band[c][2]);
            lowAllpass[(size_t) c].split (low, lowLp, lowHp);
            band[c][0] = lowLp + lowHp;
        }
        float outL = 0.0f, outR = 0.0f;
        for (int b = 0; b < 3; ++b)
        {
            const float level = std::max (std::abs (band[0][b]), std::abs (band[1][b]));
            float& env = bandEnv[(size_t) b];
            env = level + (level > env ? attack : release) * (env - level);
            const float db = gainToDb (env);
            float gainDb = bandGain[b];
            if (db > thr[b])
                gainDb -= (db - thr[b]) * downSlope;
            else if (db < upThr[b])
            {
                // Upward: at most 18 dB, and fading out below -90 dB so silence stays silent.
                const float floorFade = std::clamp ((db + 100.0f) / 10.0f, 0.0f, 1.0f);
                gainDb += std::min (18.0f, (upThr[b] - db) * upSlope) * floorFade;
            }
            bandGainDb[(size_t) b] = gainDb;
            const float g = dbToGain (gainDb);
            outL += band[0][b] * g;
            outR += band[1][b] * g;
        }
        L[s] += wet * (outL * makeup - L[s]);
        R[s] += wet * (outR * makeup - R[s]);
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
    const float vals[12] = { p[P.eqLowFreq], p[P.eqLowGain], p[P.eqMidFreq], p[P.eqMidGain], p[P.eqMidQ], p[P.eqHighFreq],
                             p[P.eqHighGain], p[P.eqLowMode], p[P.eqMidMode], p[P.eqHighMode], p[P.eqLowResonance], p[P.eqHighResonance] };
    if (! std::equal (std::begin (vals), std::end (vals), eqCache.begin()))
    {
        std::copy (std::begin (vals), std::end (vals), eqCache.begin());
        const float lowQ = eqResonanceQ (vals[10]), highQ = eqResonanceQ (vals[11]);
        for (auto& ch : eqBands)
        {
            if (vals[7] > 0.5f)
                ch[0].highPass (sr, vals[0], lowQ);
            else
                ch[0].lowShelf (sr, vals[0], vals[1], lowQ);
            if (vals[8] > 0.5f)
                ch[1].notch (sr, vals[2], vals[4]);
            else
                ch[1].peak (sr, vals[2], vals[3], vals[4]);
            if (vals[9] > 0.5f)
                ch[2].lowPass (sr, vals[5], highQ);
            else
                ch[2].highShelf (sr, vals[5], vals[6], highQ);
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

    // Delay-line modulation: each line's length wobbles by up to 1.5 ms, the lines spread in phase
    // (and slightly in rate) so the echoes stop lining up into a metallic ring. Updated once per
    // control block (the change per block is a small fraction of a sample).
    const float modDepth = clamp01 (p[P.reverbModDepth]) * 0.0015f * sr;
    reverbModPhase += std::max (0.0f, p[P.reverbModRate]) * (float) n / sr;
    reverbModPhase -= std::floor (reverbModPhase);
    float lens[kLines];
    for (int k = 0; k < kLines; ++k)
    {
        const float wobble = modDepth > 0.0f ? modDepth * std::sin (kTwoPi * (reverbModPhase * (1.0f + 0.07f * (float) k) + 0.125f * (float) k)) : 0.0f;
        lens[k] = std::clamp (fdnLen[(size_t) k] + wobble, 2.0f, (float) fdn[(size_t) k].capacity() - 2.0f);
    }

    // Shelves on the tail.
    const float shelf[4] = { p[P.reverbLowShelfFreq], p[P.reverbLowShelfGain], p[P.reverbHighShelfFreq], p[P.reverbHighShelfGain] };
    if (! std::equal (std::begin (shelf), std::end (shelf), reverbShelfCache.begin()))
    {
        std::copy (std::begin (shelf), std::end (shelf), reverbShelfCache.begin());
        for (auto& ch : reverbShelves)
        {
            ch[0].lowShelf (sr, shelf[0], shelf[1]);
            ch[1].highShelf (sr, shelf[2], shelf[3]);
        }
    }
    const bool shelves = shelf[1] != 0.0f || shelf[3] != 0.0f;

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
            y[k] = fdnDamp[(size_t) k].lowpass (fdn[(size_t) k].read (lens[k])) * gains[k];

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
        if (shelves)
        {
            outL = reverbShelves[0][1].process (reverbShelves[0][0].process (outL));
            outR = reverbShelves[1][1].process (reverbShelves[1][0].process (outR));
        }
        const float mid = 0.5f * (outL + outR), side = 0.5f * (outL - outR) * width;
        const float wL = mid + side, wR = mid - side;
        L[s] += wet * (wL - L[s]);
        R[s] += wet * (wR - R[s]);
    }
}

} // namespace autosynth
