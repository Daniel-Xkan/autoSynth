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

void Voice::start (int newNote, float vel, float glideFrom, float glideTime, uint32_t seed, const VoiceContext& ctx, float pitch)
{
    const float tuned = std::isnan (pitch) ? (float) newNote : pitch;
    const bool wasActive = active;
    if (! wasActive)
        reset();

    note = newNote;
    velocity = vel;
    active = true;
    releasing = false;
    keyDown = true;
    sustained = false;
    targetNote = tuned;
    lift = 0.0f;

    std::copy (ctx.plain, ctx.plain + vals.size(), vals.begin());

    if (glideFrom >= 0.0f && glideTime > 0.0f)
        currentNote = glideFrom;
    else
        currentNote = targetNote;
    legatoTo (newNote, vel, glideFrom >= 0.0f ? glideTime : 0.0f, tuned);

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
        osc[(size_t) i].heldRaw = osc[(size_t) i].heldGain = {};
        syncPhase[(size_t) i] = startPhase - std::floor (startPhase);
    }
    subPhase = 0.0f;
    for (auto& b : srcBuf)
        b.fill (0.0f);
    srcInc.fill (0.0f);
}

void Voice::legatoTo (int newNote, float vel, float glideTime, float pitch)
{
    note = newNote;
    velocity = vel;
    keyDown = true;
    sustained = false;
    targetNote = std::isnan (pitch) ? (float) newNote : pitch;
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
        const auto* table = ctx.lfoTables[k];
        if (freeMode)
            value = lfo.advance (shape, rate * ctx.controlSeconds, table);
        else if (waiting)
            value = lfo.value (shape, table);  // holds its start value until the delay is over
        else
            value = lfo.advanceMode (shape, rate * ctx.controlSeconds, mode, vals[(size_t) l.phase], ! releasing, table);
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

int Voice::renderOrder (std::array<int, kNumOscillators>& order) const noexcept
{
    // Oscillator j must render before i when i takes FM, RM or sync from j.
    auto dependsOn = [this] (int i, int j)
    {
        const auto& o = P.osc[(size_t) i];
        const int fm = (int) vals[(size_t) o.fmSource] - 1, rm = (int) vals[(size_t) o.rmSource] - 1;
        const int sync = (int) vals[(size_t) o.syncSource] - 1;
        return i != j && ((fm == j && vals[(size_t) o.fmAmount] > 0.0f) || (rm == j && vals[(size_t) o.rmAmount] > 0.0f) || sync == j);
    };
    std::array<bool, kNumOscillators> done {};
    for (int k = 0; k < kNumOscillators; ++k)
    {
        int pick = -1;
        for (int i = 0; i < kNumOscillators && pick < 0; ++i)
        {
            if (done[(size_t) i])
                continue;
            bool ready = true;
            for (int j = 0; j < kNumOscillators; ++j)
                ready = ready && (done[(size_t) j] || ! dependsOn (i, j));
            if (ready)
                pick = i;
        }
        if (pick < 0)  // a loop: take the lowest one left
            for (int i = 0; i < kNumOscillators && pick < 0; ++i)
                if (! done[(size_t) i])
                    pick = i;
        done[(size_t) pick] = true;
        order[(size_t) k] = pick;
    }
    return kNumOscillators;
}

void Voice::renderOscillator (int index, float* busL[3], float* busR[3], int n, float pitch, const VoiceContext& ctx, int channels)
{
    const auto& o = P.osc[(size_t) index];
    auto& state = osc[(size_t) index];
    const bool writesSource = channels != 2;  // the right half of a stereo split re-uses the left's source data
    if (vals[(size_t) o.enable] < 0.5f)
    {
        state.lastLevel = {};
        state.heldRaw = state.heldGain = {};
        if (writesSource)
        {
            std::fill (srcBuf[(size_t) index].begin(), srcBuf[(size_t) index].begin() + n, 0.0f);
            std::fill (restartAt[(size_t) index].begin(), restartAt[(size_t) index].begin() + n, -1.0f);
            srcInc[(size_t) index] = 0.0f;
        }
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
    const float baseInc = std::min (midiToHz (oscPitch) / sampleRate, 0.49f);

    const int U = std::clamp ((int) vals[(size_t) o.unisonVoices], 1, kMaxUnison);
    const float detune = vals[(size_t) o.unisonDetune];
    const float spread = vals[(size_t) o.unisonSpread];
    const float blend = vals[(size_t) o.unisonBlend];
    const int stack = (int) vals[(size_t) o.unisonStack];
    const float detunePower = vals[(size_t) o.unisonDetunePower];
    const float frameSpread = vals[(size_t) o.unisonFrameSpread];
    const float pan = vals[(size_t) o.pan];

    // Cross-modulation sources (rendered earlier this block; see renderOrder()).
    auto source = [&] (int choice, int amountId, float& amount) -> const float*
    {
        const int src = choice - 1;  // "Off" = 0
        amount = clamp01 (vals[(size_t) amountId]);
        if (src < 0 || src == index || src >= kNumSrcBufs || amount <= 0.0f)
            return nullptr;
        return srcBuf[(size_t) src].data();
    };
    float fmAmount = 0.0f, rmAmount = 0.0f;
    const int fmChoice = (int) vals[(size_t) o.fmSource], rmChoice = (int) vals[(size_t) o.rmSource];
    const float* fm = source (fmChoice, o.fmAmount, fmAmount);
    const float* rm = source (rmChoice, o.rmAmount, rmAmount);
    const int syncSrc = (int) vals[(size_t) o.syncSource] - 1;
    const bool syncOn = syncSrc >= 0 && syncSrc < kNumOscillators && syncSrc != index;
    const float* restarts = syncOn ? restartAt[(size_t) syncSrc].data() : nullptr;

    // FM depth in cycles of phase. The index is capped so the sidebands stay below the voice
    // rate's Nyquist frequency with a margin: Carson's rule puts ~98% of the power within
    // carrier + (index + 1) x modulator, and the Bessel tail past that still aliases audibly, so
    // the cap keeps about 3.5 more sidebands in band (the folded tail is then below -40 dB).
    float fmDepth = 0.0f, fmRatio = 0.0f;
    if (fm != nullptr)
    {
        const int src = fmChoice - 1;
        fmRatio = src == kSrcBufNoise ? 1.0f : std::clamp (srcInc[(size_t) src] / std::max (baseInc, 1.0e-6f), 0.0f, 64.0f);
        float index_ = fmAmount * 4.0f * kPi;  // up to about 12.6 radians
        if (src != kSrcBufNoise && srcInc[(size_t) src] > 0.0f)
            index_ = std::min (index_, std::max (0.0f, (0.48f - baseInc) / srcInc[(size_t) src] - 3.5f));
        fmDepth = index_ / kTwoPi;
    }
    float rmRatio = 0.0f;
    if (rm != nullptr)
        rmRatio = rmChoice - 1 == kSrcBufNoise ? 0.0f : std::clamp (srcInc[(size_t) (rmChoice - 1)] / std::max (baseInc, 1.0e-6f), 0.0f, 64.0f);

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
    // Sidebands of FM and RM sit above the carrier's own harmonics: read a darker mip level so the
    // carrier's harmonics plus the sidebands stay in band.
    const float modMul = (1.0f + (fmDepth * kTwoPi + 1.0f) * fmRatio * (fm != nullptr ? 1.0f : 0.0f)) * (1.0f + rmRatio);

    float inc[kMaxUnison], gl[kMaxUnison], gr[kMaxUnison], gm[kMaxUnison], pos[kMaxUnison];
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
        mips[u] = WavetableBank::levelForIncrement (inc[u] * warpMul * modMul);
        pos[u] = clamp01 (position + d * frameSpread * 0.5f);
        const float g = U == 1 ? 1.0f : (centre ? centreGain : sideGain);
        panGains (pan + d * spread, gl[u], gr[u]);
        gl[u] *= g;
        gr[u] *= g;
        gm[u] = g;
        power += g * g;
    }
    const float norm = power > 0.0f ? 1.0f / std::sqrt (power) : 0.0f;

    float* outL;
    float* outR;
    bool both;
    routeTo ((int) vals[(size_t) o.destination], outL, outR, busL, busR, both);

    // One sample of the (warped) wave at phase p.
    auto readAt = [&] (float p, int mip, float position_u) noexcept
    {
        switch (warpMode)
        {
            case 1: p = p - warp * 0.9f * std::sin (kTwoPi * p) / kTwoPi; return table.read (mip, position_u, p);
            case 2: p = std::min (p * syncMul, 0.99999f); return table.read (mip, position_u, p);
            case 3: p *= syncMul; p -= std::floor (p); return table.read (mip, position_u, p);
            case 4:
            {
                const float m = p < 0.5f ? 2.0f * p : 2.0f * (1.0f - p);
                const float a = table.read (mip, position_u, p);
                const float b = table.read (mip, position_u, std::min (m, 0.99999f));
                return a + warp * (b - a);
            }
            case 5:
            {
                const float v = table.read (mip, position_u, p);
                return std::round (v * quantSteps) / quantSteps;
            }
            case 6:
                p += warp * 0.25f * std::sin (kTwoPi * 2.0f * p);
                p -= std::floor (p);
                return table.read (mip, position_u, p);
            case 7:
            {
                float q = p * formantMul;
                q -= std::floor (q);
                const float window = 1.0f - windowDepth * (0.5f + 0.5f * std::cos (kTwoPi * p));
                return table.read (mip, position_u, q) * window * windowGain;
            }
            case 8:
            {
                const float q = p < pulseWidth ? 0.5f * p / pulseWidth : 0.5f + 0.5f * (p - pulseWidth) / (1.0f - pulseWidth);
                return table.read (mip, position_u, std::min (q, 0.99999f));
            }
            default: return table.read (mip, position_u, p);
        }
    };

    const bool toL = (channels & 1) != 0, toR = (channels & 2) != 0;
    auto& phases = channels == 2 ? state.phaseR : state.phase;
    const float startL = state.lastLevel[0] * norm, startR = state.lastLevel[1] * norm;
    const float endLevel = level * norm;
    float* raw = writesSource ? srcBuf[(size_t) index].data() : nullptr;
    float* restartOut = writesSource ? restartAt[(size_t) index].data() : nullptr;
    float& masterPhase = syncPhase[(size_t) index];
    if (! syncOn)
        state.heldRaw = state.heldGain = {};
    for (int i = 0; i < n; ++i)
    {
        // This oscillator as a sync master: where its own cycle restarts.
        if (restartOut != nullptr)
        {
            masterPhase += baseInc;
            if (masterPhase >= 1.0f)
            {
                masterPhase -= 1.0f;
                restartOut[i] = std::min (1.0f, masterPhase / std::max (baseInc, 1.0e-9f));
            }
            else
                restartOut[i] = -1.0f;
        }
        const float restart = restarts != nullptr ? restarts[i] : -1.0f;
        const float fmOffset = fm != nullptr ? fmDepth * fm[i] : 0.0f;

        float sL = 0.0f, sR = 0.0f, sM = 0.0f, prevL = 0.0f, prevR = 0.0f;
        for (int u = 0; u < U; ++u)
        {
            float& ph = phases[(size_t) u];
            const int mip = mips[u];
            const float position_u = pos[u];
            float jump = 0.0f, kink = 0.0f, f = 0.0f;
            if (restart >= 0.0f)
            {
                // Hard sync: the cycle restarted `restart` samples ago. The step from where the wave
                // was to its start is smoothed by a polyBLEP over this sample and the previous one.
                f = restart;
                float before = ph + (1.0f - f) * inc[u] + fmOffset;
                before -= std::floor (before);
                float after = fmOffset;
                after -= std::floor (after);
                jump = readAt (after, mip, position_u) - readAt (before, mip, position_u);
                // The slope changes too: a polyBLAMP smooths that corner (per-sample slopes from
                // central differences of the wave, limited so a sharp corner cannot blow it up).
                auto slope = [&] (float q) noexcept
                {
                    constexpr float e = 1.0f / 1024.0f;
                    float a = q - e, b = q + e;
                    a -= std::floor (a);
                    b -= std::floor (b);
                    return (readAt (b, mip, position_u) - readAt (a, mip, position_u)) / (2.0f * e) * inc[u];
                };
                kink = std::clamp (slope (after) - slope (before), -2.0f, 2.0f);
                ph = f * inc[u];
            }
            else
            {
                ph += inc[u];
                if (ph >= 1.0f)
                    ph -= 1.0f;
            }
            float p = ph + fmOffset;
            if (fm != nullptr)
                p -= std::floor (p);
            float s = readAt (p, mip, position_u);
            if (jump != 0.0f || kink != 0.0f)
            {
                // Two-sample polyBLEP (step) and polyBLAMP (corner) residuals around the restart.
                const float g = 1.0f - f;
                const float h = 0.5f * jump, k = kink / 6.0f;
                s += -h * g * g + k * g * g * g;
                const float back = h * f * f + k * f * f * f;
                prevL += back * gl[u];
                prevR += back * gr[u];
            }
            sL += s * gl[u];
            sR += s * gr[u];
            sM += s * gm[u];
        }
        if (rm != nullptr)
        {
            const float ring = 1.0f - rmAmount + rmAmount * rm[i];
            sL *= ring;
            sR *= ring;
            sM *= ring;
            prevL *= ring;
            prevR *= ring;
        }
        if (raw != nullptr)
            raw[i] = sM * norm;
        const float t = (float) (i + 1) / (float) n;
        const float gainL = startL + (endLevel - startL) * t, gainR = startR + (endLevel - startR) * t;
        if (syncOn)
        {
            // One sample late: emit the held sample with its correction, hold this one.
            const float outSL = (state.heldRaw[0] + prevL) * state.heldGain[0];
            const float outSR = (state.heldRaw[1] + prevR) * state.heldGain[1];
            if (toL)
            {
                state.heldRaw[0] = sL;
                state.heldGain[0] = gainL;
            }
            if (toR)
            {
                state.heldRaw[1] = sR;
                state.heldGain[1] = gainR;
            }
            sL = outSL;
            sR = outSR;
        }
        else
        {
            sL *= gainL;
            sR *= gainR;
        }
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
    if (writesSource)
        srcInc[(size_t) index] = baseInc;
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
        std::fill (srcBuf[kSrcBufSub].begin(), srcBuf[kSrcBufSub].begin() + n, 0.0f);
        srcInc[kSrcBufSub] = 0.0f;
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
        srcBuf[kSrcBufSub][(size_t) i] = s;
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
    srcInc[kSrcBufSub] = dt;
}

void Voice::renderNoise (float* busL[3], float* busR[3], int n)
{
    if (vals[(size_t) P.noiseEnable] < 0.5f)
    {
        noiseLastLevel = 0.0f;
        std::fill (srcBuf[kSrcBufNoise].begin(), srcBuf[kSrcBufNoise].begin() + n, 0.0f);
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
        srcBuf[kSrcBufNoise][(size_t) i] = s;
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

    // Sub and noise first: they can be FM / RM sources of the oscillators.
    renderSub (busL, busR, n, pitch);
    renderNoise (busL, busR, n);
    std::array<int, kNumOscillators> order {};
    renderOrder (order);
    for (int i : order)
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
            dsp::StereoMultiFilter::Settings fs;
            fs.type = (int) vals[(size_t) fp.type];
            fs.cutoff = cutoff;
            fs.resonance = vals[(size_t) fp.resonance];
            fs.driveDb = vals[(size_t) fp.drive];
            fs.vowel = vals[(size_t) fp.formant];
            fs.blend = vals[(size_t) fp.blend];
            fs.spreadOct = vals[(size_t) fp.spread];
            filter.update (channel, fs);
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
