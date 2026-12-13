#pragma once

#include "dsp/Oversampling.h"
#include "dsp/Tuning.h"
#include "ui/draw/DrawMath.h"
#include "dsp/UserWavetable.h"
#include "effects/EffectsChain.h"
#include "engine/Voice.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <atomic>
#include <memory>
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
    ~SynthEngine();

    void prepare (double sampleRate, int maxBlockSize);
    void reset();

    // Sets the target (plain units) of a parameter; continuous parameters glide to it.
    void setParameter (int index, float plainValue) noexcept;
    // Jumps all smoothed values to their targets (after prepare or when loading offline).
    void snapToTargets() noexcept;

    void setTempo (double bpm) noexcept { tempo = bpm > 0.0 ? bpm : 120.0; }
    // Offline rendering: always use the highest oversampling factor.
    void setNonRealtime (bool offline) noexcept { nonRealtime = offline; }
    // Oversampling factor used by the last processed block (1, 2 or 4).
    int getOversamplingFactor() const noexcept { return factor; }

    // User wavetables (message thread). Takes ownership of `table` (nullptr clears the slot).
    // The audio thread picks the new table up at the start of its next block without locking;
    // the old one is freed here once the audio thread can no longer be using it.
    void setUserWavetable (int oscillator, std::unique_ptr<UserWavetable> table);
    const UserWavetable* getUserWavetable (int oscillator) const noexcept;
    // Name and description of the current table (message thread; no rebuild, no swap).
    void setUserWavetableInfo (int oscillator, const juce::String& name, const juce::String& description);

    // Microtuning (message thread): the pitch (MIDI note units, NaN = unmapped) of every key.
    // Written as relaxed atomics; a note started while a new table is written may mix old and new
    // values for that key, never anything unsafe. Notes already playing keep their pitch.
    void setTuningTable (const tuning::PitchTable& table) noexcept;
    float pitchOf (int note) const noexcept { return notePitch[(size_t) (note & 127)].load (std::memory_order_relaxed); }

    // Custom LFO shapes (message thread): renders the curve into the LFO's table, which the audio
    // thread reads as relaxed atomics (a shape redrawn while it plays may mix old and new values
    // for one control block).
    void setLfoShape (int lfoIndex, const draw::Curve& curve);

    // Renders into the buffer (overwrites it). MIDI events are applied sample-accurately.
    void process (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi) noexcept;

    void handleMidiMessage (const juce::MidiMessage& m) noexcept;
    void allNotesOff() noexcept;

    int getActiveVoiceCount() const noexcept;
    const Voice& getVoice (int index) const noexcept { return voices[(size_t) index]; }  // inspection / tests
    float getSmoothedValue (int index) const noexcept { return plain[(size_t) index]; }

private:
    void noteOn (int note, float velocity) noexcept;
    void noteOff (int note, float releaseVelocity = 0.0f) noexcept;
    void releaseVoice (Voice& v, float releaseVelocity = 0.0f) noexcept;
    Voice* chooseVoice (int priority, int poly) noexcept;
    int monoNoteForPriority (int priority) const noexcept;
    void updateControl (int n) noexcept;
    void renderChunk (float* L, float* R, int n) noexcept;
    Voice* newestVoice() noexcept;
    void computeGlobalSources (float* src) noexcept;
    bool isPerNoteSource (int source) const noexcept;
    void consumeUserWavetables() noexcept;
    void advanceTableFades (int n) noexcept;
    void collectRetiredWavetables();

    const ParamIndices& P = ParamIndices::get();
    const std::vector<ParamSpec>& specs = parameterList();
    int numParams = 0;

    double sampleRate = 44100.0;
    double tempo = 120.0;

    std::vector<float> target, smoothNorm, plain;
    std::vector<uint8_t> isContinuous, isGlobal, isDistortion, settled;
    std::vector<float> globalVals, globalOffset;
    std::vector<int> destParamIndex;  // mod destination choice -> parameter index

    std::array<Voice, kMaxPolyphony> voices;
    std::array<ActiveModSlot, kNumModSlots> voiceSlots {}, globalSlots {};
    int numVoiceSlots = 0, numGlobalSlots = 0;
    std::array<dsp::LfoState, kNumLfos> freeLfos, freeLfosBefore;
    VoiceContext ctx;
    std::array<float, kNumModSources> heldPerNoteSources {};  // last combined per-note sources (held when no voice plays)

    // Oversampling
    bool nonRealtime = false;
    int factor = 1;
    std::array<float, kMaxVoiceBlock> osL {}, osR {};
    dsp::Decimator decimator;

    // User wavetables: see setUserWavetable().
    struct RetiredTable
    {
        std::unique_ptr<UserWavetable> table;
        uint64_t epoch;
    };
    std::array<std::atomic<UserWavetable*>, kNumOscillators> pendingTables {};  // nullptr = no change
    std::array<const UserWavetable*, kNumOscillators> activeTables {};          // audio thread only
    // A swapped-out table fades out over kTableFadeSeconds (live wavetable editing must not click).
    // While it fades the next pending table waits. The audio thread publishes the tables it may
    // still read, so the message thread never frees one of them.
    static constexpr float kTableFadeSeconds = 0.02f;
    std::array<const UserWavetable*, kNumOscillators> fadingTables {};          // audio thread only
    std::array<int, kNumOscillators> fadeRemaining {}, fadeLength {};           // audio thread only
    std::array<std::atomic<const UserWavetable*>, kNumOscillators * 2> tablesInUse {};
    std::array<std::unique_ptr<UserWavetable>, kNumOscillators> ownedTables;    // message thread: latest
    std::vector<RetiredTable> retiredTables;
    std::atomic<uint64_t> audioEpoch { 0 };  // blocks finished by the audio thread

    // MIDI / performance state
    float pitchBendTarget = 0.0f, modWheelTarget = 0.0f, aftertouchTarget = 0.0f, slideTarget = 0.0f;
    int roundRobinNext = 0;
    bool sustainPedal = false;
    std::array<int, 128> heldStack {};  // mono note priority (last pressed wins)
    std::array<float, 128> heldVelocity {};
    int heldCount = 0;
    float lastPitch = -1.0f;
    uint64_t voiceCounter = 0;
    uint32_t seedCounter = 12345u;

    std::array<std::atomic<float>, tuning::kNumNotes> notePitch {};
    std::array<dsp::LfoTable, kNumLfos> customLfo {};

    float lastMasterGain = 0.0f;
    EffectsChain effects;
};

} // namespace autosynth
