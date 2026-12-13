#include "engine/Voice.h"

#include "effects/EffectsChain.h"

#include <algorithm>
#include <cmath>

namespace autosynth
{
using namespace dsp;

namespace
{
// Which part of the voice a parameter belongs to, for the Stereo source: oscillator 0..2,
// filter 10..11, the shared pitch 20, or -1 (no per-channel version; the Stereo source is 0 there).
const std::vector<int8_t>& stereoGroups()
{
    static const std::vector<int8_t> groups = []
    {
        std::vector<int8_t> g;
        for (const auto& s : parameterList())
        {
            int8_t v = -1;
            for (int i = 0; i < kNumOscillators; ++i)
                if (s.group == "Oscillator " + std::to_string (i + 1))
                    v = (int8_t) i;
            for (int i = 0; i < kNumFilters; ++i)
                if (s.group == "Filter " + std::to_string (i + 1))
                    v = (int8_t) (10 + i);
            if (s.id == "master_tune" || s.id == "pitch_offset")
                v = 20;
            g.push_back (v);
        }
        return g;
    }();
    return groups;
}
} // namespace

//==============================================================================
// Per-voice stereo filter
void Voice::VoiceFilter::prepare (float maxSampleRate)
{
    sampleRate = maxSampleRate;
    for (auto& c : comb)
        c.prepare ((int) (maxSampleRate / 20.0f) + 8);
    reset();
}

void Voice::VoiceFilter::setSampleRate (float sr)
{
    sampleRate = sr;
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

void Voice::VoiceFilter::update (int ch, int newType, float cutoff, float resonance, float driveDb, float vowel)
{
    type = newType;
    resonance = clamp01 (resonance);
    const int c0 = ch < 0 ? 0 : ch, c1 = ch < 0 ? 1 : ch;
    for (int c = c0; c <= c1; ++c)
    {
        const auto cc = (size_t) c;
        useDrive[cc] = driveDb > 0.05f;
        drive[cc] = dbToGain (driveDb);

        switch (type)
        {
            case 0: case 2: case 4: case 6:  // 12 dB/oct types and notch
                k1[cc] = 2.0f * (1.0f - 0.98f * resonance);
                s1[cc].set (cutoff, sampleRate, k1[cc]);
                break;
            case 1: case 3: case 5:  // 24 dB/oct: Butterworth first stage, resonant second stage
                k1[cc] = 1.8478f;
                k2[cc] = 0.7654f * (1.0f - 0.97f * resonance);
                s1[cc].set (cutoff, sampleRate, k1[cc]);
                s2[cc].set (cutoff, sampleRate, k2[cc]);
                break;
            case 7: case 8:
                combDelay[cc] = std::clamp (sampleRate / std::max (cutoff, 20.0f), 1.0f, (float) comb[0].capacity());
                combFeedback[cc] = (type == 7 ? 1.0f : -1.0f) * resonance * 0.98f;
                break;
            case 9:
            default:
            {
                float f[3];
                VowelFormants::get (vowel, f);
                const float shift = std::clamp (cutoff / 1000.0f, 0.25f, 4.0f);
                formantK[cc] = 1.0f / (4.0f + resonance * 16.0f);
                for (int m = 0; m < 3; ++m)
                    formant[(size_t) m][cc].set (f[m] * shift, sampleRate, formantK[cc]);
                break;
            }
        }
    }
}

template <typename Fn>
void Voice::VoiceFilter::forEach (float* L, float* R, int n, const float* mix, Fn&& fn)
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

void Voice::VoiceFilter::process (float* L, float* R, int n, float mixL, float mixR)
{
    const float mix[2] = { mixL, mixR };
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
        case 4: forEach (L, R, n, mix, [&] (int c, float x) { s1[(size_t) c].process (x, bp, hp); return bp * k1[(size_t) c]; }); break;
        case 5: forEach (L, R, n, mix, [&] (int c, float x)
                         {
                             s1[(size_t) c].process (x, bp, hp);
                             s2[(size_t) c].process (bp * k1[(size_t) c], bp, hp);
                             return bp * k2[(size_t) c];
                         }); break;
        case 6: forEach (L, R, n, mix, [&] (int c, float x) { s1[(size_t) c].process (x, bp, hp); return x - k1[(size_t) c] * bp; }); break;
        case 7: case 8:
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

//==============================================================================
void Voice::prepare (float sr, int numParams)
{
    baseRate = sr;
    bank = &WavetableBank::get();
    vals.assign ((size_t) numParams, 0.0f);
    modOffset.assign ((size_t) numParams, 0.0f);
    stereoOffsetL.assign ((size_t) numParams, 0.0f);
    stereoOffsetR.assign ((size_t) numParams, 0.0f);
    touched.clear();
    touched.reserve ((size_t) kNumModSlots);
    stereoTouched.clear();
    stereoTouched.reserve ((size_t) kNumModSlots);
    stereoValues.clear();
    stereoValues.reserve ((size_t) kNumModSlots);
    stereoGroups();
    for (auto& f : filters)
        f.prepare (sr * (float) dsp::kMaxOversampling);
    factor = 0;
    setOversampling (1);
    reset();
}

void Voice::setOversampling (int newFactor) noexcept
{
    newFactor = std::clamp (newFactor, 1, dsp::kMaxOversampling);
    if (newFactor == factor)
        return;
    factor = newFactor;
    sampleRate = baseRate * (float) factor;
    for (auto& e : envs)
        e.setSampleRate (sampleRate);
    for (auto& f : filters)
        f.setSampleRate (sampleRate);
    dist.setSampleRate (sampleRate, factor);
    dist.reset();

    // Noise: keep the same level and colour in the audible band at any voice rate.
    // White noise spreads its power over the whole oversampled band, so scale it up;
    // the pink filter's poles move so its corner frequencies stay put (DC gain kept).
    noiseGain = std::sqrt ((float) factor);
    const float poles[3] = { 0.99765f, 0.96300f, 0.57000f };
    const float inputs[3] = { 0.0990460f, 0.2965164f, 1.0526913f };
    for (int k = 0; k < 3; ++k)
    {
        pinkPole[k] = std::pow (poles[k], 1.0f / (float) factor);
        pinkIn[k] = inputs[k] * (1.0f - pinkPole[k]) / (1.0f - poles[k]);
    }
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
    {
        o.lastLevel = {};
        o.split = false;
    }
    oscSplit.fill (false);
    filterSplit.fill (false);
    stereoValues.clear();
    subLastLevel = noiseLastLevel = 0.0f;
    lastAmp = 0.0f;
    lastMasterRatio = 1.0f;
    distActive = false;
    dist.reset();
    lfoFollowsFree.fill (false);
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
    lift = 0.0f;

    std::copy (ctx.plain, ctx.plain + vals.size(), vals.begin());

    if (glideFrom >= 0.0f && glideTime > 0.0f)
        currentNote = glideFrom;
    else
        currentNote = targetNote;
    legatoTo (newNote, vel, glideFrom >= 0.0f ? glideTime : 0.0f);

    rng.seed (seed);
    noteRandom = rng.bipolar();
    secondsSinceStart = 0.0f;

    for (auto& e : envs)
        e.noteOn();

    for (int k = 0; k < kNumLfos; ++k)
    {
        const auto& l = P.lfo[(size_t) k];
        lfos[(size_t) k].reset (LfoState::startPhaseFor ((int) vals[(size_t) l.mode], vals[(size_t) l.phase]), seed * 31u + (uint32_t) k);
    }
    lfoFollowsFree.fill (false);
    lastMasterRatio = 1.0f;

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
        osc[(size_t) i].phaseR = osc[(size_t) i].phase;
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
    // The glide restarts from wherever the pitch is now. Octave scaling makes the time per octave.
    glideFrom = currentNote;
    glideElapsed = 0.0f;
    glideDuration = glideTime;
    if (vals[(size_t) P.glideOctaveScale] > 0.5f)
        glideDuration = glideTime * std::abs (targetNote - currentNote) / 12.0f;
    if (glideDuration <= 0.0f)
        currentNote = targetNote;
}

void Voice::release (float liftVelocity)
{
    keyDown = false;
    if (! active || releasing)
        return;
    lift = clamp01 (liftVelocity);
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
        auto& lfo = lfos[(size_t) k];
        const int mode = (int) vals[(size_t) l.mode];
        const bool freeMode = mode == kLfoFree;
        if (freeMode && ! lfoFollowsFree[(size_t) k] && ctx.freeLfosBefore != nullptr)
            lfo = ctx.freeLfosBefore[k];  // pick up the shared phase (and random sequence)
        lfoFollowsFree[(size_t) k] = freeMode;
        // Free mode advances this voice's copy of the shared LFO with the same arithmetic as the
        // engine, so it stays in lock-step until this voice's rate is modulated (per-voice rate).
        const float rate = vals[(size_t) l.sync] > 0.5f ? ctx.lfoCyclesPerSecondSynced[k] : vals[(size_t) l.rate];
        const float delay = vals[(size_t) l.delay];
        const bool waiting = secondsSinceStart < delay;
        float value;
        if (freeMode)
            value = lfo.advance (shape, rate * ctx.controlSeconds);
        else if (waiting)
            value = lfo.value (shape);  // holds its start value until the delay is over
        else
            value = lfo.advanceMode (shape, rate * ctx.controlSeconds, mode, vals[(size_t) l.phase], ! releasing);
        const float smoothTime = vals[(size_t) l.smooth];
        value = lfo.smooth (value, smoothTime > 0.0f ? 1.0f - std::exp (-ctx.controlSeconds / smoothTime) : 1.0f);

        float depth = freeMode && waiting ? 0.0f : 1.0f;
        const float fade = vals[(size_t) l.fade];
        if (fade > 0.0f)
            depth *= std::clamp ((secondsSinceStart - delay) / fade, 0.0f, 1.0f);
        sources[(size_t) (kSrcLfo1 + k)] = value * depth;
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
    sources[kSrcNoteInOctave] = std::fmod (std::max (0.0f, currentNote), 12.0f) / 12.0f;
    sources[kSrcStereo] = 0.0f;  // per channel: see applyModulation()
    sources[kSrcSlide] = ctx.slide;
    sources[kSrcLift] = lift;

    secondsSinceStart += ctx.controlSeconds;
    (void) n;
}

void Voice::applyModulation (const VoiceContext& ctx)
{
    std::copy (ctx.plain, ctx.plain + vals.size(), vals.begin());
    stereoValues.clear();
    oscSplit.fill (false);
    filterSplit.fill (false);
    if (ctx.numSlots == 0)
        return;

    touched.clear();
    stereoTouched.clear();
    for (int s = 0; s < ctx.numSlots; ++s)
    {
        const auto& slot = ctx.slots[s];
        const int d = slot.destination;
        const float v = slot.value (sources.data(), 0.0f);
        float vl = v, vr = v;
        if (slot.stereo)
        {
            vl = slot.value (sources.data(), 1.0f);
            vr = slot.value (sources.data(), -1.0f);
        }
        if (v == 0.0f && vl == 0.0f && vr == 0.0f)
            continue;
        if (std::find (touched.begin(), touched.end(), d) == touched.end())
            touched.push_back (d);  // capacity reserved in prepare()
        modOffset[(size_t) d] += v;
        if (vl != v || vr != v)
        {
            if (std::find (stereoTouched.begin(), stereoTouched.end(), d) == stereoTouched.end())
                stereoTouched.push_back (d);
            stereoOffsetL[(size_t) d] += vl - v;
            stereoOffsetR[(size_t) d] += vr - v;
        }
    }

    const auto& specs = parameterList();
    const auto& groups = stereoGroups();
    for (int d : stereoTouched)
    {
        const auto& spec = specs[(size_t) d];
        const float base = ctx.norm[d] + modOffset[(size_t) d];
        const int group = groups[(size_t) d];
        if (group >= 0)
        {
            stereoValues.push_back ({ d, spec.fromNormalised (base), spec.fromNormalised (base + stereoOffsetL[(size_t) d]),
                                      spec.fromNormalised (base + stereoOffsetR[(size_t) d]) });
            if (group < kNumOscillators)
                oscSplit[(size_t) group] = true;
            else if (group >= 10 && group < 10 + kNumFilters)
                filterSplit[(size_t) (group - 10)] = true;
            else
                oscSplit.fill (true);
        }
        stereoOffsetL[(size_t) d] = stereoOffsetR[(size_t) d] = 0.0f;
    }
    for (int d : touched)
    {
        vals[(size_t) d] = specs[(size_t) d].fromNormalised (ctx.norm[d] + modOffset[(size_t) d]);
        modOffset[(size_t) d] = 0.0f;
    }
}

void Voice::patchStereo (int channel) noexcept
{
    for (const auto& sv : stereoValues)
        vals[(size_t) sv.param] = channel == 0 ? sv.left : (channel == 1 ? sv.right : sv.centre);
}

float Voice::computePitch (const VoiceContext& ctx) const noexcept
{
    return currentNote + vals[(size_t) P.transpose] + ctx.pitchBend * vals[(size_t) P.pitchBendRange]
           + vals[(size_t) P.masterTune] * 0.01f + vals[(size_t) P.pitchOffset];
}

void Voice::routeTo (int destination, float*& l, float*& r, float* busL[3], float* busR[3], bool& both)
{
    both = destination == 2;
    const int bus = destination == 1 ? 1 : (destination == 3 ? 2 : 0);
    l = busL[bus];
    r = busR[bus];
}

void Voice::renderOscillator (int index, float* busL[3], float* busR[3], int n, float pitch, const VoiceContext& ctx, int channels)
{
    const auto& o = P.osc[(size_t) index];
    auto& state = osc[(size_t) index];
    if (vals[(size_t) o.enable] < 0.5f)
    {
        state.lastLevel = {};
        return;
    }

    const float level = vals[(size_t) o.level];
    const int tableChoice = (int) vals[(size_t) o.wavetable];
    TableView table = bank->view (std::clamp (tableChoice, 0, bank->numTables() - 1));
    if (tableChoice >= bank->numTables())  // "User": the imported table, or Basic Shapes if there is none
        table = ctx.userTables[(size_t) index].valid() ? ctx.userTables[(size_t) index] : bank->view (0);
    const float position = clamp01 (vals[(size_t) o.position]);
    const int warpMode = (int) vals[(size_t) o.warpMode];
    const float warp = clamp01 (vals[(size_t) o.warpAmount]);
    const float oscPitch = pitch + 12.0f * vals[(size_t) o.octave] + vals[(size_t) o.semitone] + vals[(size_t) o.fine] * 0.01f;
    const float baseInc = midiToHz (oscPitch) / sampleRate;

    const int U = std::clamp ((int) vals[(size_t) o.unisonVoices], 1, kMaxUnison);
    const float detune = vals[(size_t) o.unisonDetune];
    const float spread = vals[(size_t) o.unisonSpread];
    const float blend = vals[(size_t) o.unisonBlend];
    const int stack = (int) vals[(size_t) o.unisonStack];
    const float detunePower = vals[(size_t) o.unisonDetunePower];
    const float frameSpread = vals[(size_t) o.unisonFrameSpread];
    const float pan = vals[(size_t) o.pan];

    // Warp: how much faster than the phase the table is read (for band-limiting) and its settings.
    float warpMul = 1.0f;
    if (warpMode == 2 || warpMode == 3)
        warpMul = 1.0f + 7.0f * warp;
    else if (warpMode == 6)
        warpMul = 1.0f + 3.0f * warp;
    const float syncMul = 1.0f + 7.0f * warp;
    const float quantSteps = std::exp2 (1.0f + (1.0f - warp) * 11.0f);
    // Formant: the cycle is replayed formantMul times inside a raised-cosine window that closes at
    // the cycle's ends (so the restart is smooth); the window depth grows with the amount.
    const float formantMul = 1.0f + 7.0f * warp;
    const float windowDepth = std::min (1.0f, 4.0f * warp);
    const float windowGain = 1.0f / std::sqrt ((1.0f - 0.5f * windowDepth) * (1.0f - 0.5f * windowDepth) + windowDepth * windowDepth / 8.0f);
    // Pulse: a two-segment phase map with its break point (the middle of the wave) at pulseWidth.
    const float pulseWidth = 0.5f - 0.45f * warp;
    if (warpMode == 7)
        warpMul = formantMul;
    else if (warpMode == 8)
        warpMul = 0.5f / pulseWidth;

    float inc[kMaxUnison], gl[kMaxUnison], gr[kMaxUnison], pos[kMaxUnison];
    int mips[kMaxUnison];
    float power = 0.0f;
    const float centreGain = std::min (1.0f, 2.0f * (1.0f - blend));
    const float sideGain = std::min (1.0f, 2.0f * blend);
    for (int u = 0; u < U; ++u)
    {
        const float d = U == 1 ? 0.0f : 2.0f * (float) u / (float) (U - 1) - 1.0f;  // place in the stack, -1..1
        const bool centre = U == 1 || (U % 2 == 1 ? u == (U - 1) / 2 : (u == U / 2 - 1 || u == U / 2));
        const float cents = unisonDetunePosition (u, U, detunePower) * detune * detune * 100.0f;
        const float semis = unisonStackSemitones (stack, u, U, centre);
        inc[u] = std::min (baseInc * std::exp2 ((cents * 0.01f + semis) / 12.0f), 0.49f);  // never above Nyquist: keeps phase in [0, 1)
        mips[u] = WavetableBank::levelForIncrement (inc[u] * warpMul);
        pos[u] = clamp01 (position + d * frameSpread * 0.5f);
        const float g = U == 1 ? 1.0f : (centre ? centreGain : sideGain);
        panGains (pan + d * spread, gl[u], gr[u]);
        gl[u] *= g;
        gr[u] *= g;
        power += g * g;
    }
    const float norm = power > 0.0f ? 1.0f / std::sqrt (power) : 0.0f;

    float* outL;
    float* outR;
    bool both;
    routeTo ((int) vals[(size_t) o.destination], outL, outR, busL, busR, both);

    const bool toL = (channels & 1) != 0, toR = (channels & 2) != 0;
    auto& phases = channels == 2 ? state.phaseR : state.phase;
    const float startL = state.lastLevel[0] * norm, startR = state.lastLevel[1] * norm;
    const float endLevel = level * norm;
    for (int i = 0; i < n; ++i)
    {
        float sL = 0.0f, sR = 0.0f;
        for (int u = 0; u < U; ++u)
        {
            float& ph = phases[(size_t) u];
            ph += inc[u];
            if (ph >= 1.0f)
                ph -= 1.0f;
            float p = ph;
            const int mip = mips[u];
            const float position_u = pos[u];
            float s;
            switch (warpMode)
            {
                case 1: p = p - warp * 0.9f * std::sin (kTwoPi * p) / kTwoPi; s = table.read (mip, position_u, p); break;
                case 2: p = std::min (p * syncMul, 0.99999f); s = table.read (mip, position_u, p); break;
                case 3: p *= syncMul; p -= std::floor (p); s = table.read (mip, position_u, p); break;
                case 4:
                {
                    const float m = p < 0.5f ? 2.0f * p : 2.0f * (1.0f - p);
                    const float a = table.read (mip, position_u, p);
                    const float b = table.read (mip, position_u, std::min (m, 0.99999f));
                    s = a + warp * (b - a);
                    break;
                }
                case 5:
                    s = table.read (mip, position_u, p);
                    s = std::round (s * quantSteps) / quantSteps;
                    break;
                case 6:
                    p += warp * 0.25f * std::sin (kTwoPi * 2.0f * p);
                    p -= std::floor (p);
                    s = table.read (mip, position_u, p);
                    break;
                case 7:
                {
                    float q = p * formantMul;
                    q -= std::floor (q);
                    const float window = 1.0f - windowDepth * (0.5f + 0.5f * std::cos (kTwoPi * p));
                    s = table.read (mip, position_u, q) * window * windowGain;
                    break;
                }
                case 8:
                {
                    const float q = p < pulseWidth ? 0.5f * p / pulseWidth : 0.5f + 0.5f * (p - pulseWidth) / (1.0f - pulseWidth);
                    s = table.read (mip, position_u, std::min (q, 0.99999f));
                    break;
                }
                default: s = table.read (mip, position_u, p); break;
            }
            sL += s * gl[u];
            sR += s * gr[u];
        }
        const float t = (float) (i + 1) / (float) n;
        sL *= startL + (endLevel - startL) * t;
        sR *= startR + (endLevel - startR) * t;
        if (toL)
            outL[i] += sL;
        if (toR)
            outR[i] += sR;
        if (both)
        {
            if (toL)
                busL[1][i] += sL;
            if (toR)
                busR[1][i] += sR;
        }
    }
    if (toL)
        state.lastLevel[0] = level;
    if (toR)
        state.lastLevel[1] = level;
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
            // Paul Kellet's economy pink-noise filter (poles adjusted for the voice rate).
            pink[0] = pinkPole[0] * pink[0] + s * pinkIn[0];
            pink[1] = pinkPole[1] * pink[1] + s * pinkIn[1];
            pink[2] = pinkPole[2] * pink[2] + s * pinkIn[2];
            s = (pink[0] + pink[1] + pink[2] + s * 0.1848f) * 0.25f;
        }
        s *= noiseGain;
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
        const float curve = vals[(size_t) e.curve];
        auto stageCurve = [&] (int id) { return std::clamp (curve + vals[(size_t) id], -1.0f, 1.0f); };
        es[k].delay = vals[(size_t) e.delay];
        es[k].attack = vals[(size_t) e.attack];
        es[k].hold = vals[(size_t) e.hold];
        es[k].decay = vals[(size_t) e.decay];
        es[k].sustain = clamp01 (vals[(size_t) e.sustain]);
        es[k].release = vals[(size_t) e.release];
        es[k].attackCurve = stageCurve (e.attackCurve);
        es[k].decayCurve = stageCurve (e.decayCurve);
        es[k].releaseCurve = stageCurve (e.releaseCurve);
    }

    if (currentNote != targetNote)
    {
        glideElapsed += (float) n / sampleRate;
        if (glideDuration <= 0.0f || glideElapsed >= glideDuration)
            currentNote = targetNote;
        else
            currentNote = glideFrom + (targetNote - glideFrom) * shapeCurve (glideElapsed / glideDuration, vals[(size_t) P.glideSlope]);
    }

    const float pitch = computePitch (ctx);

    float bufL[3][kMaxVoiceBlock] = {}, bufR[3][kMaxVoiceBlock] = {};
    float* busL[3] = { bufL[0], bufL[1], bufL[2] };
    float* busR[3] = { bufR[0], bufR[1], bufR[2] };

    for (int i = 0; i < kNumOscillators; ++i)
    {
        auto& state = osc[(size_t) i];
        if (! oscSplit[(size_t) i])
        {
            if (state.split)
                state.lastLevel[1] = state.lastLevel[0];
            state.split = false;
            renderOscillator (i, busL, busR, n, pitch, ctx);
            continue;
        }
        // The Stereo source modulates this oscillator: render each channel with its own values.
        if (! state.split)
            state.phaseR = state.phase;
        state.split = true;
        patchStereo (0);
        renderOscillator (i, busL, busR, n, computePitch (ctx), ctx, 1);
        patchStereo (1);
        renderOscillator (i, busL, busR, n, computePitch (ctx), ctx, 2);
        patchStereo (-1);
    }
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

        auto& filter = filters[(size_t) f];
        auto updateFilter = [&] (int channel)
        {
            const float keytrack = vals[(size_t) fp.keytrack];
            const float cutoff = std::clamp (vals[(size_t) fp.cutoff] * std::exp2 ((currentNote - 60.0f) / 12.0f * keytrack), 20.0f, 20000.0f);
            filter.update (channel, (int) vals[(size_t) fp.type], cutoff, vals[(size_t) fp.resonance], vals[(size_t) fp.drive],
                           vals[(size_t) fp.formant]);
            return clamp01 (vals[(size_t) fp.mix]);
        };
        if (filterSplit[(size_t) f])
        {
            patchStereo (0);
            const float mixL = updateFilter (0);
            patchStereo (1);
            const float mixR = updateFilter (1);
            patchStereo (-1);
            filter.process (bufL[f], bufR[f], n, mixL, mixR);
        }
        else
        {
            const float mix = updateFilter (-1);
            filter.process (bufL[f], bufR[f], n, mix, mix);
        }
    }

    // Amplitude
    const float sens = clamp01 (vals[(size_t) P.velocitySensitivity]);
    const float velGain = 1.0f - sens + sens * velocity * velocity;
    float amp = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        amp = envs[0].next (es[0]) * velGain;
        for (int k = 1; k < kNumEnvelopes; ++k)
            envs[(size_t) k].next (es[k]);
        bufL[0][i] = (bufL[0][i] + bufL[1][i] + bufL[2][i]) * amp;
        bufR[0][i] = (bufR[0][i] + bufR[1][i] + bufR[2][i]) * amp;
    }
    lastAmp = amp;

    // Per-voice distortion (Distortion Mode = Per Voice): this note's own modulated settings.
    if (ctx.perVoiceDistortion && ctx.distortionFade > 0.0f)
    {
        if (! distActive)
            dist.reset();
        distActive = true;
        dist.process (bufL[0], bufR[0], n, distortionSettings (vals.data(), P, ctx.distortionFade * clamp01 (vals[(size_t) P.distMix])));
    }
    else
        distActive = false;

    // Per-note modulation of the master volume is applied per voice, as a gain relative to the
    // unmodulated master volume (the engine applies that one to the sum, after the effects).
    const float masterRatio = dbToGain (vals[(size_t) P.masterVolume] - ctx.plain[P.masterVolume]);
    if (masterRatio != 1.0f || lastMasterRatio != 1.0f)
    {
        for (int i = 0; i < n; ++i)
        {
            const float g = lastMasterRatio + (masterRatio - lastMasterRatio) * (float) (i + 1) / (float) n;
            bufL[0][i] *= g;
            bufR[0][i] *= g;
        }
        lastMasterRatio = masterRatio;
    }

    for (int i = 0; i < n; ++i)
    {
        outL[i] += bufL[0][i];
        outR[i] += bufR[0][i];
    }

    if (! envs[0].isActive())
        reset();
}

} // namespace autosynth
