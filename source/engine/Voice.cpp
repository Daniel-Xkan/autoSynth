#include "engine/Voice.h"

#include <algorithm>
#include <cmath>

namespace autosynth
{
using namespace dsp;

//==============================================================================
// Per-voice stereo filter
void Voice::VoiceFilter::prepare (float sr)
{
    sampleRate = sr;
    for (auto& c : comb)
        c.prepare ((int) (sr / 20.0f) + 8);
    reset();
}

void Voice::VoiceFilter::reset()
{
    for (auto& s : s1) s.reset();
    for (auto& s : s2) s.reset();
    for (auto& f : formant)
        for (auto& s : f) s.reset();
    for (auto& c : comb) c.reset();
}

void Voice::VoiceFilter::update (int newType, float cutoff, float resonance, float driveDb, float vowel)
{
    type = newType;
    resonance = clamp01 (resonance);
    useDrive = driveDb > 0.05f;
    drive = dbToGain (driveDb);

    switch (type)
    {
        case 0: case 2: case 4: case 6:  // 12 dB/oct types and notch
            k1 = 2.0f * (1.0f - 0.98f * resonance);
            for (auto& s : s1) s.set (cutoff, sampleRate, k1);
            break;
        case 1: case 3: case 5:  // 24 dB/oct: Butterworth first stage, resonant second stage
            k1 = 1.8478f;
            k2 = 0.7654f * (1.0f - 0.97f * resonance);
            for (auto& s : s1) s.set (cutoff, sampleRate, k1);
            for (auto& s : s2) s.set (cutoff, sampleRate, k2);
            break;
        case 7: case 8:
            combDelay = std::clamp (sampleRate / std::max (cutoff, 20.0f), 1.0f, (float) comb[0].capacity());
            combFeedback = (type == 7 ? 1.0f : -1.0f) * resonance * 0.98f;
            break;
        case 9:
        default:
        {
            float f[3];
            VowelFormants::get (vowel, f);
            const float shift = std::clamp (cutoff / 1000.0f, 0.25f, 4.0f);
            formantK = 1.0f / (4.0f + resonance * 16.0f);
            for (int m = 0; m < 3; ++m)
                for (auto& s : formant[(size_t) m])
                    s.set (f[m] * shift, sampleRate, formantK);
            break;
        }
    }
}

template <typename Fn>
void Voice::VoiceFilter::forEach (float* L, float* R, int n, float mix, Fn&& fn)
{
    float* bufs[2] = { L, R };
    for (int c = 0; c < 2; ++c)
    {
        float* b = bufs[c];
        for (int i = 0; i < n; ++i)
        {
            const float dry = b[i];
            const float x = useDrive ? std::tanh (drive * dry) : dry;
            const float y = fn (c, x);
            b[i] = dry + mix * (y - dry);
        }
    }
}

void Voice::VoiceFilter::process (float* L, float* R, int n, float mix)
{
    float bp = 0.0f, hp = 0.0f;
    switch (type)
    {
        case 0: forEach (L, R, n, mix, [&] (int c, float x) { return s1[(size_t) c].process (x, bp, hp); }); break;
        case 1: forEach (L, R, n, mix, [&] (int c, float x)
                         { return s2[(size_t) c].process (s1[(size_t) c].process (x, bp, hp), bp, hp); }); break;
        case 2: forEach (L, R, n, mix, [&] (int c, float x) { s1[(size_t) c].process (x, bp, hp); return hp; }); break;
        case 3: forEach (L, R, n, mix, [&] (int c, float x)
                         {
                             s1[(size_t) c].process (x, bp, hp);
                             s2[(size_t) c].process (hp, bp, hp);
                             return hp;
                         }); break;
        case 4: forEach (L, R, n, mix, [&] (int c, float x) { s1[(size_t) c].process (x, bp, hp); return bp * k1; }); break;
        case 5: forEach (L, R, n, mix, [&] (int c, float x)
                         {
                             s1[(size_t) c].process (x, bp, hp);
                             s2[(size_t) c].process (bp * k1, bp, hp);
                             return bp * k2;
                         }); break;
        case 6: forEach (L, R, n, mix, [&] (int c, float x) { s1[(size_t) c].process (x, bp, hp); return x - k1 * bp; }); break;
        case 7: case 8:
            forEach (L, R, n, mix, [&] (int c, float x)
                     {
                         auto& d = comb[(size_t) c];
                         const float y = x + combFeedback * d.read (combDelay);
                         d.push (y);
                         return y * (1.0f - 0.5f * std::abs (combFeedback));
                     });
            break;
        default:
            forEach (L, R, n, mix, [&] (int c, float x)
                     {
                         float y = 0.0f;
                         for (int m = 0; m < 3; ++m)
                         {
                             formant[(size_t) m][(size_t) c].process (x, bp, hp);
                             y += VowelFormants::gain[m] * bp * formantK;
                         }
                         return y * 2.0f;
                     });
            break;
    }
}

//==============================================================================
void Voice::prepare (float sr, int numParams)
{
    sampleRate = sr;
    bank = &WavetableBank::get();
    vals.assign ((size_t) numParams, 0.0f);
    modOffset.assign ((size_t) numParams, 0.0f);
    touched.clear();
    touched.reserve ((size_t) kNumModSlots);
    for (auto& e : envs)
        e.setSampleRate (sr);
    for (auto& f : filters)
        f.prepare (sr);
    reset();
}

void Voice::reset()
{
    active = false;
    releasing = false;
    keyDown = false;
    sustained = false;
    for (auto& e : envs)
        e.reset();
    for (auto& f : filters)
        f.reset();
    for (auto& o : osc)
        o.lastLevel = 0.0f;
    subLastLevel = noiseLastLevel = 0.0f;
    lastAmp = 0.0f;
    std::fill (std::begin (pink), std::end (pink), 0.0f);
}

void Voice::start (int newNote, float vel, float glideFrom, float glideTime, uint32_t seed, const VoiceContext& ctx)
{
    const bool wasActive = active;
    if (! wasActive)
        reset();

    note = newNote;
    velocity = vel;
    active = true;
    releasing = false;
    keyDown = true;
    sustained = false;
    targetNote = (float) newNote;

    if (glideFrom >= 0.0f && glideTime > 0.0f)
    {
        currentNote = glideFrom;
        glideRate = std::abs (targetNote - currentNote) / glideTime;
    }
    else
    {
        currentNote = targetNote;
        glideRate = 0.0f;
    }

    rng.seed (seed);
    noteRandom = rng.bipolar();
    secondsSinceStart = 0.0f;

    std::copy (ctx.plain, ctx.plain + vals.size(), vals.begin());

    for (auto& e : envs)
        e.noteOn();

    for (int k = 0; k < kNumLfos; ++k)
        lfos[(size_t) k].reset (vals[(size_t) P.lfo[(size_t) k].phase], seed * 31u + (uint32_t) k);

    for (int i = 0; i < kNumOscillators; ++i)
    {
        const auto& o = P.osc[(size_t) i];
        const float startPhase = vals[(size_t) o.phase];
        const float randomAmount = vals[(size_t) o.phaseRandom];
        for (auto& ph : osc[(size_t) i].phase)
        {
            const float p = startPhase + randomAmount * rng.unipolar();
            ph = p - std::floor (p);
        }
    }
    subPhase = 0.0f;
}

void Voice::legatoTo (int newNote, float vel, float glideTime)
{
    note = newNote;
    velocity = vel;
    keyDown = true;
    sustained = false;
    targetNote = (float) newNote;
    if (glideTime > 0.0f)
        glideRate = std::abs (targetNote - currentNote) / glideTime;
    else
        currentNote = targetNote;
}

void Voice::release()
{
    keyDown = false;
    if (! active || releasing)
        return;
    releasing = true;
    for (auto& e : envs)
        e.noteOff();
}

void Voice::kill()
{
    reset();
}

//==============================================================================
void Voice::updateSources (const VoiceContext& ctx, int n)
{
    for (int k = 0; k < kNumEnvelopes; ++k)
        sources[(size_t) (kSrcEnv1 + k)] = envs[(size_t) k].getLevel();

    for (int k = 0; k < kNumLfos; ++k)
    {
        const auto& l = P.lfo[(size_t) k];
        const int shape = (int) vals[(size_t) l.shape];
        float value;
        if (vals[(size_t) l.mode] < 0.5f)
            value = ctx.freeLfoValue[k];
        else
        {
            const float rate = vals[(size_t) l.sync] > 0.5f ? ctx.lfoCyclesPerSecondSynced[k] : vals[(size_t) l.rate];
            value = lfos[(size_t) k].advance (shape, rate * (float) n / sampleRate);
        }
        const float fade = vals[(size_t) l.fade];
        if (fade > 0.0f)
            value *= std::min (1.0f, secondsSinceStart / fade);
        sources[(size_t) (kSrcLfo1 + k)] = value;
    }

    sources[kSrcNone] = 0.0f;
    sources[kSrcVelocity] = velocity;
    sources[kSrcNote] = std::clamp ((currentNote - 60.0f) / 60.0f, -1.0f, 1.0f);
    sources[kSrcModWheel] = ctx.modWheel;
    sources[kSrcPitchBend] = ctx.pitchBend;
    sources[kSrcAftertouch] = ctx.aftertouch;
    sources[kSrcRandom] = noteRandom;
    for (int k = 0; k < kNumMacros; ++k)
        sources[(size_t) (kSrcMacro1 + k)] = ctx.plain[P.macro[(size_t) k]];

    secondsSinceStart += (float) n / sampleRate;
}

void Voice::applyModulation (const VoiceContext& ctx)
{
    std::copy (ctx.plain, ctx.plain + vals.size(), vals.begin());
    if (ctx.numSlots == 0)
        return;

    touched.clear();
    for (int s = 0; s < ctx.numSlots; ++s)
    {
        const auto& slot = ctx.slots[s];
        const float v = sources[(size_t) slot.source] * slot.amount;
        if (v == 0.0f)
            continue;
        if (std::find (touched.begin(), touched.end(), slot.destination) == touched.end())
            touched.push_back (slot.destination);  // capacity reserved in prepare()
        modOffset[(size_t) slot.destination] += v;
    }

    const auto& specs = parameterList();
    for (int d : touched)
    {
        vals[(size_t) d] = specs[(size_t) d].fromNormalised (ctx.norm[d] + modOffset[(size_t) d]);
        modOffset[(size_t) d] = 0.0f;
    }
}

void Voice::routeTo (int destination, float*& l, float*& r, float* busL[3], float* busR[3], bool& both)
{
    both = destination == 2;
    const int bus = destination == 1 ? 1 : (destination == 3 ? 2 : 0);
    l = busL[bus];
    r = busR[bus];
}

void Voice::renderOscillator (int index, float* busL[3], float* busR[3], int n, float pitch)
{
    const auto& o = P.osc[(size_t) index];
    auto& state = osc[(size_t) index];
    if (vals[(size_t) o.enable] < 0.5f)
    {
        state.lastLevel = 0.0f;
        return;
    }

    const float level = vals[(size_t) o.level];
    const int table = std::clamp ((int) vals[(size_t) o.wavetable], 0, bank->numTables() - 1);
    const float position = clamp01 (vals[(size_t) o.position]);
    const int warpMode = (int) vals[(size_t) o.warpMode];
    const float warp = clamp01 (vals[(size_t) o.warpAmount]);
    const float oscPitch = pitch + 12.0f * vals[(size_t) o.octave] + vals[(size_t) o.semitone] + vals[(size_t) o.fine] * 0.01f;
    const float baseInc = midiToHz (oscPitch) / sampleRate;

    const int U = std::clamp ((int) vals[(size_t) o.unisonVoices], 1, kMaxUnison);
    const float detune = vals[(size_t) o.unisonDetune];
    const float spread = vals[(size_t) o.unisonSpread];
    const float blend = vals[(size_t) o.unisonBlend];
    const float pan = vals[(size_t) o.pan];

    float inc[kMaxUnison], gl[kMaxUnison], gr[kMaxUnison];
    float maxInc = 0.0f, power = 0.0f;
    const float centreGain = std::min (1.0f, 2.0f * (1.0f - blend));
    const float sideGain = std::min (1.0f, 2.0f * blend);
    for (int u = 0; u < U; ++u)
    {
        const float d = U == 1 ? 0.0f : 2.0f * (float) u / (float) (U - 1) - 1.0f;
        const bool centre = U == 1 || (U % 2 == 1 ? u == (U - 1) / 2 : (u == U / 2 - 1 || u == U / 2));
        const float cents = d * detune * detune * 100.0f;
        inc[u] = std::min (baseInc * std::exp2 (cents / 1200.0f), 0.49f);  // never above Nyquist: keeps phase in [0, 1)
        maxInc = std::max (maxInc, inc[u]);
        const float g = U == 1 ? 1.0f : (centre ? centreGain : sideGain);
        panGains (pan + d * spread, gl[u], gr[u]);
        gl[u] *= g;
        gr[u] *= g;
        power += g * g;
    }
    const float norm = power > 0.0f ? 1.0f / std::sqrt (power) : 0.0f;

    float warpMul = 1.0f;
    if (warpMode == 2 || warpMode == 3)
        warpMul = 1.0f + 7.0f * warp;
    else if (warpMode == 6)
        warpMul = 1.0f + 3.0f * warp;
    const int mip = WavetableBank::levelForIncrement (maxInc * warpMul);
    const float syncMul = 1.0f + 7.0f * warp;
    const float quantSteps = std::exp2 (1.0f + (1.0f - warp) * 11.0f);

    float* outL;
    float* outR;
    bool both;
    routeTo ((int) vals[(size_t) o.destination], outL, outR, busL, busR, both);

    const float startLevel = state.lastLevel * norm;
    const float endLevel = level * norm;
    for (int i = 0; i < n; ++i)
    {
        float sL = 0.0f, sR = 0.0f;
        for (int u = 0; u < U; ++u)
        {
            float& ph = state.phase[(size_t) u];
            ph += inc[u];
            if (ph >= 1.0f)
                ph -= 1.0f;
            float p = ph;
            float s;
            switch (warpMode)
            {
                case 1: p = p - warp * 0.9f * std::sin (kTwoPi * p) / kTwoPi; s = bank->read (table, mip, position, p); break;
                case 2: p = std::min (p * syncMul, 0.99999f); s = bank->read (table, mip, position, p); break;
                case 3: p *= syncMul; p -= std::floor (p); s = bank->read (table, mip, position, p); break;
                case 4:
                {
                    const float m = p < 0.5f ? 2.0f * p : 2.0f * (1.0f - p);
                    const float a = bank->read (table, mip, position, p);
                    const float b = bank->read (table, mip, position, std::min (m, 0.99999f));
                    s = a + warp * (b - a);
                    break;
                }
                case 5:
                    s = bank->read (table, mip, position, p);
                    s = std::round (s * quantSteps) / quantSteps;
                    break;
                case 6:
                    p += warp * 0.25f * std::sin (kTwoPi * 2.0f * p);
                    p -= std::floor (p);
                    s = bank->read (table, mip, position, p);
                    break;
                default: s = bank->read (table, mip, position, p); break;
            }
            sL += s * gl[u];
            sR += s * gr[u];
        }
        const float g = startLevel + (endLevel - startLevel) * (float) (i + 1) / (float) n;
        outL[i] += sL * g;
        outR[i] += sR * g;
        if (both)
        {
            busL[1][i] += sL * g;
            busR[1][i] += sR * g;
        }
    }
    state.lastLevel = level;
}

void Voice::renderSub (float* busL[3], float* busR[3], int n, float pitch)
{
    if (vals[(size_t) P.subEnable] < 0.5f)
    {
        subLastLevel = 0.0f;
        return;
    }
    const float level = vals[(size_t) P.subLevel];
    const int wave = (int) vals[(size_t) P.subWaveform];
    const float dt = std::min (0.45f, midiToHz (pitch + 12.0f * vals[(size_t) P.subOctave]) / sampleRate);
    float gl, gr;
    panGains (vals[(size_t) P.subPan], gl, gr);

    auto blep = [dt] (float t)
    {
        if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
        if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
        return 0.0f;
    };

    float* outL;
    float* outR;
    bool both;
    routeTo ((int) vals[(size_t) P.subDestination], outL, outR, busL, busR, both);

    for (int i = 0; i < n; ++i)
    {
        subPhase += dt;
        if (subPhase >= 1.0f)
            subPhase -= 1.0f;
        const float p = subPhase;
        float s;
        switch (wave)
        {
            case 1: s = p < 0.25f ? 4.0f * p : (p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f); break;
            case 2:
            {
                float p2 = p + 0.5f;
                if (p2 >= 1.0f) p2 -= 1.0f;
                s = (p < 0.5f ? 1.0f : -1.0f) + blep (p) - blep (p2);
                break;
            }
            case 3: s = 2.0f * p - 1.0f - blep (p); break;
            default: s = std::sin (kTwoPi * p); break;
        }
        const float g = subLastLevel + (level - subLastLevel) * (float) (i + 1) / (float) n;
        outL[i] += s * g * gl;
        outR[i] += s * g * gr;
        if (both)
        {
            busL[1][i] += s * g * gl;
            busR[1][i] += s * g * gr;
        }
    }
    subLastLevel = level;
}

void Voice::renderNoise (float* busL[3], float* busR[3], int n)
{
    if (vals[(size_t) P.noiseEnable] < 0.5f)
    {
        noiseLastLevel = 0.0f;
        return;
    }
    const float level = vals[(size_t) P.noiseLevel];
    const bool isPink = vals[(size_t) P.noiseType] > 0.5f;
    float gl, gr;
    panGains (vals[(size_t) P.noisePan], gl, gr);

    float* outL;
    float* outR;
    bool both;
    routeTo ((int) vals[(size_t) P.noiseDestination], outL, outR, busL, busR, both);

    for (int i = 0; i < n; ++i)
    {
        float s = rng.bipolar();
        if (isPink)
        {
            // Paul Kellet's economy pink-noise filter.
            pink[0] = 0.99765f * pink[0] + s * 0.0990460f;
            pink[1] = 0.96300f * pink[1] + s * 0.2965164f;
            pink[2] = 0.57000f * pink[2] + s * 1.0526913f;
            s = (pink[0] + pink[1] + pink[2] + s * 0.1848f) * 0.25f;
        }
        const float g = noiseLastLevel + (level - noiseLastLevel) * (float) (i + 1) / (float) n;
        outL[i] += s * g * gl;
        outR[i] += s * g * gr;
        if (both)
        {
            busL[1][i] += s * g * gl;
            busR[1][i] += s * g * gr;
        }
    }
    noiseLastLevel = level;
}

void Voice::render (float* outL, float* outR, int n, const VoiceContext& ctx)
{
    if (! active)
        return;

    updateSources (ctx, n);
    applyModulation (ctx);

    dsp::Envelope::Settings es[kNumEnvelopes];
    for (int k = 0; k < kNumEnvelopes; ++k)
    {
        const auto& e = P.env[(size_t) k];
        es[k] = { vals[(size_t) e.attack], vals[(size_t) e.decay], clamp01 (vals[(size_t) e.sustain]),
                  vals[(size_t) e.release], vals[(size_t) e.curve] };
    }

    if (currentNote != targetNote)
    {
        const float step = glideRate * (float) n / sampleRate;
        if (glideRate <= 0.0f || std::abs (targetNote - currentNote) <= step)
            currentNote = targetNote;
        else
            currentNote += targetNote > currentNote ? step : -step;
    }

    const float pitch = currentNote + vals[(size_t) P.transpose] + ctx.pitchBend * vals[(size_t) P.pitchBendRange]
                      + vals[(size_t) P.masterTune] * 0.01f + vals[(size_t) P.pitchOffset];

    float bufL[3][kControlBlock] = {}, bufR[3][kControlBlock] = {};
    float* busL[3] = { bufL[0], bufL[1], bufL[2] };
    float* busR[3] = { bufR[0], bufR[1], bufR[2] };

    for (int i = 0; i < kNumOscillators; ++i)
        renderOscillator (i, busL, busR, n, pitch);
    renderSub (busL, busR, n, pitch);
    renderNoise (busL, busR, n);

    // Filters
    const bool series = vals[(size_t) P.filterRouting] > 0.5f;
    for (int f = 0; f < kNumFilters; ++f)
    {
        const auto& fp = P.filter[(size_t) f];
        if (f == 1 && series)
            for (int i = 0; i < n; ++i)
            {
                bufL[1][i] += bufL[0][i];
                bufR[1][i] += bufR[0][i];
                bufL[0][i] = bufR[0][i] = 0.0f;
            }

        if (vals[(size_t) fp.enable] < 0.5f)
            continue;

        const float keytrack = vals[(size_t) fp.keytrack];
        const float cutoff = std::clamp (vals[(size_t) fp.cutoff] * std::exp2 ((currentNote - 60.0f) / 12.0f * keytrack), 20.0f, 20000.0f);
        filters[(size_t) f].update ((int) vals[(size_t) fp.type], cutoff, vals[(size_t) fp.resonance],
                                    vals[(size_t) fp.drive], vals[(size_t) fp.formant]);
        filters[(size_t) f].process (bufL[f], bufR[f], n, clamp01 (vals[(size_t) fp.mix]));
    }

    // Amplitude
    const float sens = clamp01 (vals[(size_t) P.velocitySensitivity]);
    const float velGain = 1.0f - sens + sens * velocity * velocity;
    for (int i = 0; i < n; ++i)
    {
        const float amp = envs[0].next (es[0]) * velGain;
        for (int k = 1; k < kNumEnvelopes; ++k)
            envs[(size_t) k].next (es[k]);
        outL[i] += (bufL[0][i] + bufL[1][i] + bufL[2][i]) * amp;
        outR[i] += (bufR[0][i] + bufR[1][i] + bufR[2][i]) * amp;
    }

    if (! envs[0].isActive())
        reset();
}

} // namespace autosynth
