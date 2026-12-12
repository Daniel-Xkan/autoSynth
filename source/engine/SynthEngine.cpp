#include "engine/SynthEngine.h"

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
    static const char* groups[] = { "Distortion", "Compressor", "Chorus", "Phaser", "EQ", "Delay", "Reverb" };
    for (auto* g : groups)
        if (p.group == g)
            return true;
    return p.id == "master_volume";
}
} // namespace

SynthEngine::SynthEngine()
{
    numParams = (int) specs.size();
    target.resize ((size_t) numParams);
    smoothNorm.resize ((size_t) numParams);
    plain.resize ((size_t) numParams);
    isContinuous.resize ((size_t) numParams);
    isGlobal.resize ((size_t) numParams);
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
    }

    for (const auto& id : choices::modDestinations())
        destParamIndex.push_back (findParamIndex (id));  // "none" -> -1

    ctx.plain = plain.data();
    ctx.norm = smoothNorm.data();
    ctx.slots = voiceSlots.data();

    WavetableBank::get();  // build the tables now, never on the audio thread
}

void SynthEngine::prepare (double sr, int maxBlockSize)
{
    juce::ignoreUnused (maxBlockSize);
    sampleRate = sr;
    for (auto& v : voices)
        v.prepare ((float) sr, numParams);
    effects.prepare (sr);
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
    heldCount = 0;
    lastPitch = -1.0f;
    sustainPedal = false;
    ctx.pitchBend = pitchBendTarget = 0.0f;
    ctx.modWheel = modWheelTarget = 0.0f;
    ctx.aftertouch = aftertouchTarget = 0.0f;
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
        noteOff (m.getNoteNumber());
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

void SynthEngine::releaseVoice (Voice& v) noexcept
{
    if (sustainPedal)
    {
        v.keyDown = false;
        v.sustained = true;
    }
    else
        v.release();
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
    const float glideTime = plain[(size_t) P.glideTime];
    const bool glideAlways = plain[(size_t) P.glideAlways] > 0.5f;
    seedCounter = seedCounter * 1664525u + 1013904223u;

    if (mode == 0)  // Poly
    {
        const int poly = std::clamp ((int) plain[(size_t) P.polyphony], 1, kMaxPolyphony);
        Voice* chosen = nullptr;
        for (int i = 0; i < poly && chosen == nullptr; ++i)
            if (! voices[(size_t) i].isActive())
                chosen = &voices[(size_t) i];
        if (chosen == nullptr)
        {
            // Steal: prefer the oldest releasing voice, else the oldest voice.
            for (int pass = 0; pass < 2 && chosen == nullptr; ++pass)
                for (int i = 0; i < poly; ++i)
                {
                    auto& v = voices[(size_t) i];
                    if (pass == 0 && ! v.isReleasing())
                        continue;
                    if (chosen == nullptr || v.age < chosen->age)
                        chosen = &v;
                }
        }
        const float glideFrom = (glideAlways && glideTime > 0.0f && lastPitch >= 0.0f) ? lastPitch : -1.0f;
        chosen->start (note, velocity, glideFrom, glideTime, seedCounter, ctx);
        chosen->age = ++voiceCounter;
    }
    else  // Mono / Legato: always voice 0
    {
        auto& v = voices[0];
        const bool overlapping = otherKeysHeld && v.isActive() && ! v.isReleasing();
        const bool glide = glideTime > 0.0f && (glideAlways || overlapping) && v.isActive();
        if (mode == 2 && overlapping)
            v.legatoTo (note, velocity, glide ? glideTime : 0.0f);
        else
            v.start (note, velocity, glide ? v.getCurrentPitch() : -1.0f, glideTime, seedCounter, ctx);
        v.age = ++voiceCounter;
    }
    lastPitch = (float) note;
}

void SynthEngine::noteOff (int note) noexcept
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
                releaseVoice (v);
        return;
    }

    auto& v = voices[0];
    if (! v.isActive() || v.getNote() != note)
        return;
    if (heldCount > 0)
    {
        // Fall back to the most recent key still held.
        const int prev = heldStack[(size_t) (heldCount - 1)];
        const float glideTime = plain[(size_t) P.glideTime];
        v.legatoTo (prev, heldVelocity[(size_t) prev], glideTime);
        lastPitch = (float) prev;
    }
    else
        releaseVoice (v);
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

    // Free-running LFOs and tempo-synced rates.
    for (int k = 0; k < kNumLfos; ++k)
    {
        const auto& l = P.lfo[(size_t) k];
        const float synced = (float) (tempo / 60.0 / syncDivisionInBeats ((int) plain[(size_t) l.syncRate]));
        ctx.lfoCyclesPerSecondSynced[k] = synced;
        const float rate = plain[(size_t) l.sync] > 0.5f ? synced : plain[(size_t) l.rate];
        ctx.freeLfoValue[k] = freeLfos[(size_t) k].advance ((int) plain[(size_t) l.shape], rate * (float) n / sr);
    }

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
        if (isGlobal[(size_t) dest])
            globalSlots[(size_t) numGlobalSlots++] = { source, dest, amount };
        else
            voiceSlots[(size_t) numVoiceSlots++] = { source, dest, amount };
    }

    ctx.plain = plain.data();
    ctx.norm = smoothNorm.data();
    ctx.slots = voiceSlots.data();
    ctx.numSlots = numVoiceSlots;
    ctx.sampleRate = sr;
}

void SynthEngine::renderChunk (float* L, float* R, int n) noexcept
{
    updateControl (n);

    std::fill (L, L + n, 0.0f);
    std::fill (R, R + n, 0.0f);
    for (auto& v : voices)
        if (v.isActive())
            v.render (L, R, n, ctx);

    // Global (effects / master) modulation uses the newest voice's sources.
    std::copy (plain.begin(), plain.end(), globalVals.begin());
    if (numGlobalSlots > 0)
    {
        Voice* nv = newestVoice();
        float src[kNumModSources] {};
        if (nv != nullptr)
            for (int s = 0; s < kNumModSources; ++s)
                src[s] = nv->getSource (s);
        else
        {
            for (int k = 0; k < kNumLfos; ++k)
                src[kSrcLfo1 + k] = ctx.freeLfoValue[k];
            src[kSrcModWheel] = ctx.modWheel;
            src[kSrcPitchBend] = ctx.pitchBend;
            src[kSrcAftertouch] = ctx.aftertouch;
            for (int k = 0; k < kNumMacros; ++k)
                src[kSrcMacro1 + k] = plain[(size_t) P.macro[(size_t) k]];
        }
        for (int s = 0; s < numGlobalSlots; ++s)
            globalOffset[(size_t) globalSlots[(size_t) s].destination] += src[globalSlots[(size_t) s].source] * globalSlots[(size_t) s].amount;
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
}

} // namespace autosynth
