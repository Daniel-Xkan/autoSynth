#pragma once

#include "effects/EffectsChain.h"
#include "engine/Voice.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <vector>

namespace autosynth
{

// The complete synth: voices, modulation, effects. Independent of the plugin wrapper.
// Threading: setParameter()/process() are called on the audio thread; prepare() is not.
// Nothing in process() allocates or locks.
class SynthEngine
{
public:
    SynthEngine();

    void prepare (double sampleRate, int maxBlockSize);
    void reset();

    // Sets the target (plain units) of a parameter; continuous parameters glide to it.
    void setParameter (int index, float plainValue) noexcept;
    // Jumps all smoothed values to their targets (after prepare or when loading offline).
    void snapToTargets() noexcept;

    void setTempo (double bpm) noexcept { tempo = bpm > 0.0 ? bpm : 120.0; }

    // Renders into the buffer (overwrites it). MIDI events are applied sample-accurately.
    void process (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi) noexcept;

    void handleMidiMessage (const juce::MidiMessage& m) noexcept;
    void allNotesOff() noexcept;

    int getActiveVoiceCount() const noexcept;
    float getSmoothedValue (int index) const noexcept { return plain[(size_t) index]; }

private:
    void noteOn (int note, float velocity) noexcept;
    void noteOff (int note) noexcept;
    void releaseVoice (Voice& v) noexcept;
    void updateControl (int n) noexcept;
    void renderChunk (float* L, float* R, int n) noexcept;
    Voice* newestVoice() noexcept;

    const ParamIndices& P = ParamIndices::get();
    const std::vector<ParamSpec>& specs = parameterList();
    int numParams = 0;

    double sampleRate = 44100.0;
    double tempo = 120.0;

    std::vector<float> target, smoothNorm, plain;
    std::vector<uint8_t> isContinuous, isGlobal, settled;
    std::vector<float> globalVals, globalOffset;
    std::vector<int> destParamIndex;  // mod destination choice -> parameter index

    std::array<Voice, kMaxPolyphony> voices;
    std::array<ActiveModSlot, kNumModSlots> voiceSlots {}, globalSlots {};
    int numVoiceSlots = 0, numGlobalSlots = 0;
    std::array<dsp::LfoState, kNumLfos> freeLfos;
    VoiceContext ctx;

    // MIDI / performance state
    float pitchBendTarget = 0.0f, modWheelTarget = 0.0f, aftertouchTarget = 0.0f;
    bool sustainPedal = false;
    std::array<int, 128> heldStack {};  // mono note priority (last pressed wins)
    std::array<float, 128> heldVelocity {};
    int heldCount = 0;
    float lastPitch = -1.0f;
    uint64_t voiceCounter = 0;
    uint32_t seedCounter = 12345u;

    float lastMasterGain = 0.0f;
    EffectsChain effects;
};

} // namespace autosynth
