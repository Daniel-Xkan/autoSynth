#include "engine/SynthEngine.h"

#include "dsp/LfoShapes.h"

#include <algorithm>
#include <cmath>

namespace autosynth
{

namespace
{
constexpr float kSmoothingSeconds = 0.03f;  // time constant for parameter smoothing
constexpr float kPerformanceSmoothingSeconds = 0.01f;

bool isGlobalGroup (const ParamSpec& p)
{
    static const char* groups[] = { "Distortion", "Compressor", "Chorus", "Flanger", "Phaser", "Filter FX", "EQ", "Delay", "Reverb", "Effect Order" };
    for (auto* g : groups)
        if (p.group == g)
            return true;
    return p.id == "master_volume";
}

// Marks "clear this slot" in pendingTables (never dereferenced).
UserWavetable* clearedTableMarker() noexcept
{
    static char marker;
    return reinterpret_cast<UserWavetable*> (&marker);
}

int factorForChoice (int choice) noexcept
{
    return choice <= 0 ? 1 : (choice == 1 ? 2 : 4);
}
} // namespace

SynthEngine::SynthEngine()
{
    setTuningTable (tuning::standardTable());
    lfo::drawnTable (dsp::kLfoFirstDrawn);  // builds the drawn shapes' tables here, not on the audio thread
    for (int k = 0; k < kNumLfos; ++k)
        setLfoShape (k, lfo::defaultCustom().curve);
    numParams = (int) specs.size();
    target.resize ((size_t) numParams);
    smoothNorm.resize ((size_t) numParams);
    plain.resize ((size_t) numParams);
    isContinuous.resize ((size_t) numParams);
    isGlobal.resize ((size_t) numParams);
    isDistortion.resize ((size_t) numParams);
    settled.resize ((size_t) numParams, 1);
    globalVals.resize ((size_t) numParams);
    globalOffset.resize ((size_t) numParams, 0.0f);

    for (int i = 0; i < numParams; ++i)
    {
        const auto& s = specs[(size_t) i];
        target[(size_t) i] = s.defaultValue;
        plain[(size_t) i] = s.defaultValue;
        smoothNorm[(size_t) i] = s.toNormalised (s.defaultValue);
        isContinuous[(size_t) i] = s.type == ParamType::Float ? 1 : 0;
        isGlobal[(size_t) i] = isGlobalGroup (s) ? 1 : 0;
        isDistortion[(size_t) i] = s.group == "Distortion" ? 1 : 0;
    }

    for (const auto& id : choices::modDestinations())
        destParamIndex.push_back (findParamIndex (id));  // "none" -> -1

    ctx.plain = plain.data();
    ctx.norm = smoothNorm.data();
    ctx.slots = voiceSlots.data();

    WavetableBank::get();  // build the tables now, never on the audio thread
    retiredTables.reserve (16);
}

SynthEngine::~SynthEngine() = default;

//==============================================================================
void SynthEngine::setUserWavetable (int oscillator, std::unique_ptr<UserWavetable> table)
{
    if (oscillator < 0 || oscillator >= kNumOscillators)
        return;
    const auto o = (size_t) oscillator;
    UserWavetable* published = table != nullptr ? table.get() : clearedTableMarker();
    UserWavetable* unconsumed = pendingTables[o].exchange (published, std::memory_order_acq_rel);

    auto old = std::move (ownedTables[o]);
    ownedTables[o] = std::move (table);
    if (old != nullptr && old.get() != unconsumed)
        // The audio thread may be playing it: keep it until two more blocks have finished
        // (one may already be running; the next one starts with the new table).
        retiredTables.push_back ({ std::move (old), audioEpoch.load (std::memory_order_acquire) });
    // else: replaced before the audio thread ever saw it, so it can go now.
    collectRetiredWavetables();
}

const UserWavetable* SynthEngine::getUserWavetable (int oscillator) const noexcept
{
    return oscillator >= 0 && oscillator < kNumOscillators ? ownedTables[(size_t) oscillator].get() : nullptr;
}

void SynthEngine::setUserWavetableInfo (int oscillator, const juce::String& name, const juce::String& description)
{
    if (oscillator >= 0 && oscillator < kNumOscillators && ownedTables[(size_t) oscillator] != nullptr)
        ownedTables[(size_t) oscillator]->setInfo (name, description);
}

void SynthEngine::collectRetiredWavetables()
{
    // A retired table can go once two more blocks have finished (the block that may have taken it
    // from pendingTables has published what it uses) and the audio thread no longer lists it as
    // playing or fading out.
    const auto now = audioEpoch.load (std::memory_order_acquire);
    auto stillInUse = [this] (const UserWavetable* t)
    {
        for (auto& u : tablesInUse)
            if (u.load (std::memory_order_acquire) == t)
                return true;
        return false;
    };
    retiredTables.erase (std::remove_if (retiredTables.begin(), retiredTables.end(),
                                         [&] (const RetiredTable& r) { return now >= r.epoch + 2 && ! stillInUse (r.table.get()); }),
                         retiredTables.end());
}

void SynthEngine::consumeUserWavetables() noexcept
{
    for (int o = 0; o < kNumOscillators; ++o)
    {
        const auto i = (size_t) o;
        if (fadeRemaining[i] > 0)
            continue;  // the previous swap is still fading; take the next table after it
        UserWavetable* p = pendingTables[i].exchange (nullptr, std::memory_order_acq_rel);
        if (p == nullptr)
            continue;
        const UserWavetable* previous = activeTables[i];
        activeTables[i] = p == clearedTableMarker() ? nullptr : p;
        fadingTables[i] = nullptr;
        if (previous != nullptr && activeTables[i] != nullptr)
        {
            // Table replaced by another (live editing): fade the old one out.
            fadingTables[i] = previous;
            fadeLength[i] = fadeRemaining[i] = std::max (1, (int) (kTableFadeSeconds * (float) sampleRate));
        }
        tablesInUse[i * 2].store (activeTables[i], std::memory_order_release);
        tablesInUse[i * 2 + 1].store (fadingTables[i], std::memory_order_release);
        ctx.userTables[i] = activeTables[i] != nullptr ? activeTables[i]->view() : TableView {};
    }
}

void SynthEngine::advanceTableFades (int n) noexcept
{
    for (int o = 0; o < kNumOscillators; ++o)
    {
        const auto i = (size_t) o;
        auto& view = ctx.userTables[i];
        if (fadeRemaining[i] <= 0 || fadingTables[i] == nullptr)
        {
            view.fadeFrom = nullptr;
            view.fadeMix = 0.0f;
            continue;
        }
        const auto old = fadingTables[i]->view();
        view.fadeFrom = old.base;
        view.fadeFrames = old.numFrames;
        view.fadeStep = old.step;
        view.fadeMix = (float) fadeRemaining[i] / (float) fadeLength[i];  // old table's weight this control block
        fadeRemaining[i] -= n;
        if (fadeRemaining[i] <= 0)
        {
            fadeRemaining[i] = 0;
            fadingTables[i] = nullptr;
            // Still read during this control block; published as free from the next block on.
        }
    }
}

void SynthEngine::prepare (double sr, int maxBlockSize)
{
    juce::ignoreUnused (maxBlockSize);
    sampleRate = sr;
    for (auto& v : voices)
        v.prepare ((float) sr, numParams);
    factor = 1;
    decimator.reset();
    effects.prepare (sr);
    // The audio thread is stopped while preparing: finish any fade and take the latest table.
    for (int o = 0; o < kNumOscillators; ++o)
    {
        fadeRemaining[(size_t) o] = 0;
        fadingTables[(size_t) o] = nullptr;
        tablesInUse[(size_t) o * 2 + 1].store (nullptr, std::memory_order_release);
        ctx.userTables[(size_t) o].fadeFrom = nullptr;
    }
    consumeUserWavetables();
    audioEpoch.fetch_add (2, std::memory_order_acq_rel);
    reset();
    snapToTargets();
}

void SynthEngine::reset()
{
    for (auto& v : voices)
        v.reset();
    for (int k = 0; k < kNumLfos; ++k)
        freeLfos[(size_t) k].reset (0.0f, 777u + (uint32_t) k);
    effects.reset();
    decimator.reset();
    heldPerNoteSources.fill (0.0f);
    heldCount = 0;
    lastPitch = -1.0f;
    sustainPedal = false;
    ctx.pitchBend = pitchBendTarget = 0.0f;
    ctx.modWheel = modWheelTarget = 0.0f;
    ctx.aftertouch = aftertouchTarget = 0.0f;
    ctx.slide = slideTarget = 0.0f;
    roundRobinNext = 0;
}

void SynthEngine::setParameter (int index, float plainValue) noexcept
{
    if (index < 0 || index >= numParams)
        return;
    const float v = specs[(size_t) index].snap (plainValue);
    if (v != target[(size_t) index])
    {
        target[(size_t) index] = v;
        settled[(size_t) index] = 0;
    }
}

void SynthEngine::snapToTargets() noexcept
{
    for (int i = 0; i < numParams; ++i)
    {
        plain[(size_t) i] = target[(size_t) i];
        smoothNorm[(size_t) i] = specs[(size_t) i].toNormalised (target[(size_t) i]);
        settled[(size_t) i] = 1;
    }
    lastMasterGain = dsp::dbToGain (plain[(size_t) P.masterVolume]);
}

int SynthEngine::getActiveVoiceCount() const noexcept
{
    int n = 0;
    for (const auto& v : voices)
        n += v.isActive() ? 1 : 0;
    return n;
}

//==============================================================================
void SynthEngine::handleMidiMessage (const juce::MidiMessage& m) noexcept
{
    if (m.isNoteOn())
        noteOn (m.getNoteNumber(), m.getFloatVelocity());
    else if (m.isNoteOff())
        noteOff (m.getNoteNumber(), m.getFloatVelocity());
    else if (m.isPitchWheel())
        pitchBendTarget = std::clamp ((float) (m.getPitchWheelValue() - 8192) / 8192.0f, -1.0f, 1.0f);
    else if (m.isChannelPressure())
        aftertouchTarget = (float) m.getChannelPressureValue() / 127.0f;
    else if (m.isAftertouch())
        aftertouchTarget = (float) m.getAfterTouchValue() / 127.0f;
    else if (m.isController())
    {
        const int cc = m.getControllerNumber();
        const int value = m.getControllerValue();
        if (cc == 1)
            modWheelTarget = (float) value / 127.0f;
        else if (cc == 74)
            slideTarget = (float) value / 127.0f;
        else if (cc == 64)
        {
            const bool down = value >= 64;
            if (sustainPedal && ! down)
                for (auto& v : voices)
                    if (v.isActive() && v.sustained)
                    {
                        v.sustained = false;
                        v.release();
                    }
            sustainPedal = down;
        }
        else if (cc == 120)
        {
            for (auto& v : voices)
                v.kill();
            heldCount = 0;
        }
        else if (cc == 123)
            allNotesOff();
    }
    else if (m.isAllNotesOff())
        allNotesOff();
    else if (m.isAllSoundOff())
        for (auto& v : voices)
            v.kill();
}

void SynthEngine::allNotesOff() noexcept
{
    heldCount = 0;
    for (auto& v : voices)
    {
        v.sustained = false;
        v.release();
    }
}

void SynthEngine::releaseVoice (Voice& v, float releaseVelocity) noexcept
{
    if (sustainPedal)
    {
        v.keyDown = false;
        v.sustained = true;
    }
    else
        v.release (releaseVelocity);
}

// Poly voice allocation by voice_priority: a free voice (in turn for Round Robin), else a
// releasing voice (the oldest), else the voice the priority protects least.
Voice* SynthEngine::chooseVoice (int priority, int poly) noexcept
{
    constexpr int kOldest = 1, kHighest = 2, kLowest = 3, kRoundRobin = 4;
    const int start = priority == kRoundRobin ? roundRobinNext % poly : 0;
    for (int k = 0; k < poly; ++k)
    {
        auto& v = voices[(size_t) ((start + k) % poly)];
        if (! v.isActive())
            return &v;
    }

    Voice* chosen = nullptr;
    for (int i = 0; i < poly; ++i)
    {
        auto& v = voices[(size_t) i];
        if (v.isReleasing() && (chosen == nullptr || v.age < chosen->age))
            chosen = &v;
    }
    if (chosen != nullptr)
        return chosen;

    if (priority == kRoundRobin)
        return &voices[(size_t) start];
    for (int i = 0; i < poly; ++i)
    {
        auto& v = voices[(size_t) i];
        if (chosen == nullptr)
        {
            chosen = &v;
            continue;
        }
        bool better;
        switch (priority)
        {
            case kOldest:  better = v.age > chosen->age; break;   // steal the newest
            case kHighest: better = v.getNote() < chosen->getNote() || (v.getNote() == chosen->getNote() && v.age < chosen->age); break;
            case kLowest:  better = v.getNote() > chosen->getNote() || (v.getNote() == chosen->getNote() && v.age < chosen->age); break;
            default:       better = v.age < chosen->age; break;   // Newest: steal the oldest
        }
        if (better)
            chosen = &v;
    }
    return chosen;
}

// Mono / Legato: which held key sounds.
int SynthEngine::monoNoteForPriority (int priority) const noexcept
{
    if (heldCount <= 0)
        return -1;
    switch (priority)
    {
        case 1: return heldStack[0];  // Oldest: the first key still held
        case 2: return *std::max_element (heldStack.begin(), heldStack.begin() + heldCount);
        case 3: return *std::min_element (heldStack.begin(), heldStack.begin() + heldCount);
        default: return heldStack[(size_t) (heldCount - 1)];  // Newest, Round Robin
    }
}

Voice* SynthEngine::newestVoice() noexcept
{
    Voice* best = nullptr;
    for (auto& v : voices)
        if (v.isActive() && (best == nullptr || v.age > best->age))
            best = &v;
    return best;
}

void SynthEngine::noteOn (int note, float velocity) noexcept
{
    const float pitch = pitchOf (note);
    if (std::isnan (pitch))
        return;  // a key the keyboard mapping leaves unmapped
    // Track held keys (for mono/legato note priority).
    for (int i = 0; i < heldCount; ++i)
        if (heldStack[(size_t) i] == note)
        {
            std::move (heldStack.begin() + i + 1, heldStack.begin() + heldCount, heldStack.begin() + i);
            --heldCount;
            break;
        }
    const bool otherKeysHeld = heldCount > 0;
    if (heldCount < (int) heldStack.size())
        heldStack[(size_t) heldCount++] = note;
    heldVelocity[(size_t) note] = velocity;

    const int mode = (int) plain[(size_t) P.voiceMode];
    const int priority = (int) plain[(size_t) P.voicePriority];
    const float glideTime = plain[(size_t) P.glideTime];
    const bool glideAlways = plain[(size_t) P.glideAlways] > 0.5f;
    seedCounter = seedCounter * 1664525u + 1013904223u;

    if (mode == 0)  // Poly
    {
        const int poly = std::clamp ((int) plain[(size_t) P.polyphony], 1, kMaxPolyphony);
        Voice* chosen = chooseVoice (priority, poly);
        roundRobinNext = (int) (chosen - voices.data()) + 1;
        const float glideFrom = (glideAlways && glideTime > 0.0f && lastPitch >= 0.0f) ? lastPitch : -1.0f;
        chosen->start (note, velocity, glideFrom, glideTime, seedCounter, ctx, pitch);
        chosen->age = ++voiceCounter;
    }
    else  // Mono / Legato: always voice 0
    {
        auto& v = voices[0];
        // Another held key has priority over this one: keep playing it.
        if (otherKeysHeld && v.isActive() && ! v.isReleasing() && monoNoteForPriority (priority) != note)
            return;
        const bool overlapping = otherKeysHeld && v.isActive() && ! v.isReleasing();
        const bool glide = glideTime > 0.0f && (glideAlways || overlapping) && v.isActive();
        if (mode == 2 && overlapping)
            v.legatoTo (note, velocity, glide ? glideTime : 0.0f, pitch);
        else
            v.start (note, velocity, glide ? v.getCurrentPitch() : -1.0f, glideTime, seedCounter, ctx, pitch);
        v.age = ++voiceCounter;
    }
    lastPitch = pitch;
}

void SynthEngine::noteOff (int note, float releaseVelocity) noexcept
{
    for (int i = 0; i < heldCount; ++i)
        if (heldStack[(size_t) i] == note)
        {
            std::move (heldStack.begin() + i + 1, heldStack.begin() + heldCount, heldStack.begin() + i);
            --heldCount;
            break;
        }

    const int mode = (int) plain[(size_t) P.voiceMode];
    if (mode == 0)
    {
        for (auto& v : voices)
            if (v.isActive() && v.keyDown && v.getNote() == note)
                releaseVoice (v, releaseVelocity);
        return;
    }

    auto& v = voices[0];
    if (! v.isActive() || v.getNote() != note)
        return;
    if (heldCount > 0)
    {
        // Fall back to the held key with the highest priority (the most recent one for Newest).
        const int prev = monoNoteForPriority ((int) plain[(size_t) P.voicePriority]);
        const float glideTime = plain[(size_t) P.glideTime];
        const float prevPitch = std::isnan (pitchOf (prev)) ? (float) prev : pitchOf (prev);
        v.legatoTo (prev, heldVelocity[(size_t) prev], glideTime, prevPitch);
        lastPitch = prevPitch;
    }
    else
        releaseVoice (v, releaseVelocity);
}

//==============================================================================
void SynthEngine::updateControl (int n) noexcept
{
    const float sr = (float) sampleRate;
    const float coef = 1.0f - std::exp (-(float) n / (kSmoothingSeconds * sr));

    for (int i = 0; i < numParams; ++i)
    {
        if (settled[(size_t) i])
            continue;
        const auto& s = specs[(size_t) i];
        if (! isContinuous[(size_t) i])
        {
            plain[(size_t) i] = target[(size_t) i];
            smoothNorm[(size_t) i] = s.toNormalised (target[(size_t) i]);
            settled[(size_t) i] = 1;
            continue;
        }
        const float t = s.toNormalised (target[(size_t) i]);
        float& v = smoothNorm[(size_t) i];
        v += (t - v) * coef;
        if (std::abs (t - v) < 1.0e-5f)
        {
            v = t;
            plain[(size_t) i] = target[(size_t) i];
            settled[(size_t) i] = 1;
        }
        else
            plain[(size_t) i] = s.fromNormalised (v);
    }

    const float pcoef = 1.0f - std::exp (-(float) n / (kPerformanceSmoothingSeconds * sr));
    ctx.pitchBend += (pitchBendTarget - ctx.pitchBend) * pcoef;
    ctx.modWheel += (modWheelTarget - ctx.modWheel) * pcoef;
    ctx.aftertouch += (aftertouchTarget - ctx.aftertouch) * pcoef;
    ctx.slide += (slideTarget - ctx.slide) * pcoef;

    // Oversampling factor (offline renders always use the highest).
    const int newFactor = nonRealtime ? dsp::kMaxOversampling : factorForChoice ((int) plain[(size_t) P.oversampling]);
    if (newFactor != factor)
    {
        factor = newFactor;
        for (auto& v : voices)
            v.setOversampling (factor);
        decimator.reset();
    }

    // Free-running LFOs and tempo-synced rates. Voices advance their own copies of the
    // Free-mode LFOs with exactly the same arithmetic (see Voice::updateSources).
    const float dt = (float) n / sr;
    freeLfosBefore = freeLfos;
    for (int k = 0; k < kNumLfos; ++k)
    {
        const auto& l = P.lfo[(size_t) k];
        const float synced = (float) (tempo / 60.0 / syncDivisionInBeats ((int) plain[(size_t) l.syncRate]));
        ctx.lfoCyclesPerSecondSynced[k] = synced;
        const float rate = plain[(size_t) l.sync] > 0.5f ? synced : plain[(size_t) l.rate];
        const float smoothTime = plain[(size_t) l.smooth];
        auto& lfo = freeLfos[(size_t) k];
        const int shape = (int) plain[(size_t) l.shape];
        ctx.lfoTables[k] = shape == dsp::kLfoCustom ? customLfo[(size_t) k].data() : dsp::LfoState::tableFor (shape);
        ctx.freeLfoValue[k] = lfo.smooth (lfo.advance (shape, rate * dt, ctx.lfoTables[k]),
                                          smoothTime > 0.0f ? 1.0f - std::exp (-dt / smoothTime) : 1.0f);
    }
    ctx.freeLfosBefore = freeLfosBefore.data();
    ctx.controlSeconds = dt;
    ctx.oversampling = factor;
    ctx.perVoiceDistortion = plain[(size_t) P.distMode] > 0.5f;

    // Resolve the mod matrix once per control block.
    numVoiceSlots = numGlobalSlots = 0;
    for (int s = 0; s < kNumModSlots; ++s)
    {
        const auto& m = P.mod[(size_t) s];
        const int source = (int) plain[(size_t) m.source];
        const int destChoice = (int) plain[(size_t) m.destination];
        const float amount = plain[(size_t) m.amount];
        if (source <= 0 || destChoice <= 0 || amount == 0.0f)
            continue;
        if (destChoice >= (int) destParamIndex.size())
            continue;
        const int dest = destParamIndex[(size_t) destChoice];
        if (dest < 0)
            continue;
        bool global = isGlobal[(size_t) dest] != 0;
        if (global && isDistortion[(size_t) dest] && ctx.perVoiceDistortion)
            global = false;  // Per Voice distortion: every voice applies its own modulation
        const int scale = (int) plain[(size_t) m.scaleSource];
        if (global && dest == P.masterVolume && (isPerNoteSource (source) || isPerNoteSource (scale)))
            global = false;  // applied per voice as a relative gain (see Voice::render)
        ActiveModSlot slot { source, dest, amount };
        slot.scaleSource = std::clamp (scale, 0, kNumModSources - 1);
        slot.exponent = dsp::modCurveExponent (plain[(size_t) m.curve]);
        slot.bipolar = plain[(size_t) m.bipolar] > 0.5f;
        slot.stereo = source == kSrcStereo || scale == kSrcStereo;
        if (source >= kNumModSources)
            continue;
        if (global)
            globalSlots[(size_t) numGlobalSlots++] = slot;
        else
            voiceSlots[(size_t) numVoiceSlots++] = slot;
    }

    ctx.plain = plain.data();
    ctx.norm = smoothNorm.data();
    ctx.slots = voiceSlots.data();
    ctx.numSlots = numVoiceSlots;
    ctx.sampleRate = sr * (float) factor;
}

bool SynthEngine::isPerNoteSource (int source) const noexcept
{
    if (source >= kSrcLfo1 && source < kSrcLfo1 + kNumLfos)
        return plain[(size_t) P.lfo[(size_t) (source - kSrcLfo1)].mode] > 0.5f;  // Retrigger
    return (source >= kSrcEnv1 && source < kSrcEnv1 + kNumEnvelopes) || source == kSrcVelocity
           || source == kSrcNote || source == kSrcRandom || source == kSrcNoteInOctave || source == kSrcLift;
}

// Source values for global (effects / master) destinations. Engine-wide sources are used as
// they are. Per-note sources are combined over the sounding voices: envelopes, velocity, note
// and random are averaged, weighted by each voice's current loudness (so a quiet release tail
// does not dominate a new chord); retriggered LFOs come from the newest voice (averaging LFOs
// with different phases would cancel them out). With no voice sounding the last values are held
// so effect tails do not jump.
void SynthEngine::computeGlobalSources (float* src) noexcept
{
    for (int k = 0; k < kNumLfos; ++k)
        src[kSrcLfo1 + k] = ctx.freeLfoValue[k];
    src[kSrcModWheel] = ctx.modWheel;
    src[kSrcPitchBend] = ctx.pitchBend;
    src[kSrcAftertouch] = ctx.aftertouch;
    src[kSrcSlide] = ctx.slide;
    src[kSrcStereo] = 0.0f;  // effects have no per-channel parameters
    for (int k = 0; k < kNumMacros; ++k)
        src[kSrcMacro1 + k] = plain[(size_t) P.macro[(size_t) k]];

    static constexpr int averaged[] = { kSrcEnv1, kSrcEnv1 + 1, kSrcEnv1 + 2, kSrcEnv1 + 3,
                                        kSrcVelocity, kSrcNote, kSrcRandom, kSrcNoteInOctave, kSrcLift };
    float sum[kNumModSources] {};
    float weightSum = 0.0f;
    for (auto& v : voices)
    {
        if (! v.isActive())
            continue;
        const float w = v.getAmplitude() + 1.0e-4f;  // a just-started voice still counts a little
        weightSum += w;
        for (int s : averaged)
            sum[s] += w * v.getSource (s);
    }
    if (weightSum > 0.0f)
        for (int s : averaged)
            heldPerNoteSources[(size_t) s] = sum[s] / weightSum;
    if (Voice* nv = newestVoice())
        for (int k = 0; k < kNumLfos; ++k)
            heldPerNoteSources[(size_t) (kSrcLfo1 + k)] = nv->getSource (kSrcLfo1 + k);

    for (int s : averaged)
        src[s] = heldPerNoteSources[(size_t) s];
    for (int k = 0; k < kNumLfos; ++k)
        if (isPerNoteSource (kSrcLfo1 + k))
            src[kSrcLfo1 + k] = heldPerNoteSources[(size_t) (kSrcLfo1 + k)];
}

void SynthEngine::renderChunk (float* L, float* R, int n) noexcept
{
    updateControl (n);
    advanceTableFades (n);

    // Voices (and the distortion) run at the oversampled rate.
    const int nOs = n * factor;
    effects.updateOrder (plain.data(), ctx.perVoiceDistortion);
    ctx.distortionFade = effects.advanceDistortionFade (plain[(size_t) P.distEnable] > 0.5f, n);
    std::fill (osL.begin(), osL.begin() + nOs, 0.0f);
    std::fill (osR.begin(), osR.begin() + nOs, 0.0f);
    for (auto& v : voices)
        if (v.isActive())
            v.render (osL.data(), osR.data(), nOs, ctx);

    // Global (effects / master) modulation.
    std::copy (plain.begin(), plain.end(), globalVals.begin());
    if (numGlobalSlots > 0)
    {
        float src[kNumModSources] {};
        computeGlobalSources (src);
        for (int s = 0; s < numGlobalSlots; ++s)
            globalOffset[(size_t) globalSlots[(size_t) s].destination] += globalSlots[(size_t) s].value (src, 0.0f);
        for (int s = 0; s < numGlobalSlots; ++s)
        {
            const int d = globalSlots[(size_t) s].destination;
            if (globalOffset[(size_t) d] != 0.0f)
            {
                globalVals[(size_t) d] = specs[(size_t) d].fromNormalised (smoothNorm[(size_t) d] + globalOffset[(size_t) d]);
                globalOffset[(size_t) d] = 0.0f;
            }
        }
    }

    if (! ctx.perVoiceDistortion && effects.distortionBeforeChain())
        effects.distortion (osL.data(), osR.data(), nOs, factor, globalVals.data(), ctx.distortionFade);
    decimator.process (osL.data(), osR.data(), L, R, n, factor);

    effects.process (L, R, n, globalVals.data(), tempo);

    const float gain = dsp::dbToGain (globalVals[(size_t) P.masterVolume]);
    for (int i = 0; i < n; ++i)
    {
        const float g = lastMasterGain + (gain - lastMasterGain) * (float) (i + 1) / (float) n;
        L[i] *= g;
        R[i] *= g;
    }
    lastMasterGain = gain;

    // Last line of defence: if anything ever goes non-finite, silence and reset
    // rather than letting NaN/inf latch in filter or effect state.
    float sum = 0.0f;
    for (int i = 0; i < n; ++i)
        sum += L[i] + R[i];
    if (! std::isfinite (sum))
    {
        std::fill (L, L + n, 0.0f);
        std::fill (R, R + n, 0.0f);
        for (auto& v : voices)
            v.kill();
        effects.reset();
        decimator.reset();
    }
}

void SynthEngine::process (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi) noexcept
{
    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();
    float* outL = numChannels > 0 ? buffer.getWritePointer (0) : nullptr;
    float* outR = numChannels > 1 ? buffer.getWritePointer (1) : nullptr;
    for (int c = 2; c < numChannels; ++c)
        buffer.clear (c, 0, numSamples);

    consumeUserWavetables();

    auto it = midi.cbegin();
    const auto end = midi.cend();
    int pos = 0;
    float L[kControlBlock], R[kControlBlock];

    while (pos < numSamples)
    {
        while (it != end && (*it).samplePosition <= pos)
        {
            if ((*it).numBytes <= 3)  // ignore sysex (would allocate)
                handleMidiMessage ((*it).getMessage());
            ++it;
        }
        const int nextEvent = it != end ? std::min ((*it).samplePosition, numSamples) : numSamples;
        const int len = std::min (std::max (nextEvent - pos, 1), std::min (kControlBlock, numSamples - pos));

        renderChunk (L, R, len);
        if (outL != nullptr && outR != nullptr)
        {
            std::copy (L, L + len, outL + pos);
            std::copy (R, R + len, outR + pos);
        }
        else if (outL != nullptr)
            for (int i = 0; i < len; ++i)
                outL[pos + i] = 0.5f * (L[i] + R[i]);
        pos += len;
    }

    // Events stamped beyond the buffer end are still applied.
    for (; it != end; ++it)
        if ((*it).numBytes <= 3)
            handleMidiMessage ((*it).getMessage());

    for (int o = 0; o < kNumOscillators; ++o)
        if (fadingTables[(size_t) o] == nullptr)
            tablesInUse[(size_t) o * 2 + 1].store (nullptr, std::memory_order_release);  // fade finished: free to delete
    audioEpoch.fetch_add (1, std::memory_order_acq_rel);  // done with any table retired before this block
}

} // namespace autosynth

namespace autosynth
{
void SynthEngine::setTuningTable (const tuning::PitchTable& table) noexcept
{
    for (int k = 0; k < tuning::kNumNotes; ++k)
        notePitch[(size_t) k].store (table[(size_t) k], std::memory_order_relaxed);
}

void SynthEngine::setLfoShape (int lfoIndex, const draw::Curve& curve)
{
    if (lfoIndex < 0 || lfoIndex >= kNumLfos)
        return;
    float v[dsp::kLfoTableSize + 1];
    lfo::renderTable (curve, v);
    for (int i = 0; i <= dsp::kLfoTableSize; ++i)
        customLfo[(size_t) lfoIndex][(size_t) i].store (v[i], std::memory_order_relaxed);
}
} // namespace autosynth
