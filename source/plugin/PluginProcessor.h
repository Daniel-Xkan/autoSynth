#pragma once

#include "engine/SynthEngine.h"
#include "preset/Preset.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <memory>
#include <vector>

namespace autosynth
{
namespace ui
{
class EditorSession;
}

class AutoSynthProcessor : public juce::AudioProcessor
{
public:
    AutoSynthProcessor();
    ~AutoSynthProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "AutoSynth"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //==============================================================================
    // Presets (message thread). Values are keyed by parameter id; see Preset.h.
    preset::Preset getCurrentPreset() const;
    juce::String getPresetJson() const;
    preset::LoadReport loadPresetJson (const juce::String& json);
    void applyPreset (const preset::Preset& p);
    bool savePresetToFile (const juce::File& file) const;
    preset::LoadReport loadPresetFromFile (const juce::File& file);

    // User wavetables (message thread). Import and mip-map building happen here, never on the
    // audio thread; the engine swaps the finished table in lock-free.
    // Loads a .wav (single cycle or Serum-style multi-frame) into an oscillator and selects "User".
    bool loadUserWavetableFile (int oscillator, const juce::File& file, juce::String& error);
    // Installs already-decoded frames (returns false if `data` is not a valid table).
    bool setUserWavetable (int oscillator, WavetableData data);
    // Live editing: rebuilds only `changedFrames` (the rest is copied from the current table)
    // and swaps the table in with a short crossfade on the audio thread.
    bool updateUserWavetable (int oscillator, WavetableData data, const std::vector<int>& changedFrames);
    // Renames / re-describes the current table without rebuilding it.
    void setUserWavetableInfo (int oscillator, const juce::String& name, const juce::String& description);
    void clearUserWavetable (int oscillator);
    // The table currently loaded into an oscillator, or nullptr.
    const WavetableData* getUserWavetable (int oscillator) const;

    // Microtuning (message thread): the tuning's source text is kept (presets store it) and its
    // note -> pitch table goes to the engine. Returns false (tuning unchanged) if it does not parse.
    bool setTuning (const TuningData& t, juce::String* error = nullptr);
    const TuningData& getTuning() const noexcept { return tuningData; }
    // Loads a .scl, .kbm (adds a mapping to the current scale) or .tun file.
    bool loadTuningFile (const juce::File& file, juce::String& error);

    // Drawn LFO shapes (message thread): what lfoN_shape "Custom" plays. An invalid shape (no
    // points) resets the LFO to the default shape.
    void setLfoShape (int lfoIndex, const LfoShapeData& shape);
    const LfoShapeData& getLfoShape (int lfoIndex) const noexcept { return lfoShapes[(size_t) juce::jlimit (0, kNumLfos - 1, lfoIndex)]; }

    // Plain value of a parameter by id (message thread / tests).
    float getParameterValue (const juce::String& id) const;
    void setParameterValue (const juce::String& id, float plainValue);
    // Same by index into parameterList() (the AI proposal path). Writes the parameter's atomic;
    // the audio thread picks it up at the next block and smooths continuous values.
    void setParameterValueByIndex (int index, float plainValue);

    // MIDI from the test-note button (message thread -> audio thread, lock-free).
    void pushUiMidi (const juce::MidiMessage& m) noexcept;

    // The on-screen keyboard's state. Notes played on it (mouse or computer keys, message thread)
    // are merged into the incoming MIDI at the start of the next processBlock, so they take the
    // same path as notes from a MIDI device or the host.
    juce::MidiKeyboardState& getKeyboardState() noexcept { return keyboardState; }

    // Whether the editor shows the on-screen keyboard. Shown by default in the standalone app,
    // hidden by default in a plugin host; the choice is saved in the plugin state.
    bool isKeyboardShown() const noexcept;
    void setKeyboardShown (bool shown) noexcept { keyboardShown.store (shown ? 1 : 0); }

    //==============================================================================
    // MIDI learn. The next controller (CC 0-119) arriving from the host or a MIDI device after
    // startMidiLearn() is mapped to the parameter; a mapped CC then sets the parameter across its
    // whole range (CC 0 = minimum, 127 = maximum). One CC drives one parameter and a parameter has
    // at most one CC. Mappings are saved in the plugin state, not in presets. The on-screen
    // keyboard's notes take their own path and are never learned.
    // The audio thread reads and writes the map through atomics; no locks, no allocation.
    void startMidiLearn (int paramIndex) noexcept { learnTarget.store (paramIndex); }
    void cancelMidiLearn() noexcept { learnTarget.store (-1); }
    int getMidiLearnTarget() const noexcept { return learnTarget.load(); }
    int getMidiCcFor (int paramIndex) const noexcept;  // -1 if none
    int getMidiMappedParam (int cc) const noexcept;    // -1 if none
    void setMidiMapping (int cc, int paramIndex) noexcept;  // paramIndex -1 clears the CC
    void forgetMidi (int paramIndex) noexcept;
    void clearMidiMappings() noexcept;
    // Message thread: tells the host (and attachments) about parameters a CC moved. The editor calls
    // it from its timer; without an editor the sound still follows the CC.
    void flushMidiLearnUpdates();
    // Applies the map to a MIDI buffer (audio thread; exposed for tests).
    void applyMidiLearn (const juce::MidiBuffer& midi) noexcept;

    //==============================================================================
    // Output scope. While enabled, the audio thread copies the output (mono sum) into a lock-free
    // FIFO; the editor pulls it at its frame rate. When the FIFO is full new samples are dropped.
    static constexpr int kScopeFifoSize = 8192;
    void setScopeEnabled (bool on) noexcept { scopeShown.store (on ? 1 : 0); }
    bool isScopeEnabled() const noexcept { return scopeShown.load() > 0; }
    // Copies up to maxSamples of the oldest unread output into dest; returns how many.
    int readScope (float* dest, int maxSamples) noexcept;
    // Audio thread: appends n samples (mono sum of L and R; R may be null). Exposed for tests.
    void pushScope (const float* L, const float* R, int n) noexcept;

    juce::AudioProcessorValueTreeState& getState() noexcept { return apvts; }
    // Oversampling factor used by the last processed block (offline renders use 4x).
    int getOversamplingFactor() const noexcept { return engine.getOversamplingFactor(); }
    juce::String presetName { "Init" };

    // Share of the block's duration spent in processBlock (0..1, smoothed), for the header's
    // CPU readout. Written by the audio thread as a relaxed atomic; no locks.
    float getCpuLoad() const noexcept { return cpuLoad.load (std::memory_order_relaxed); }

    // Editor state that outlives editor windows (AI conversation, proposals, preset bookkeeping).
    // Message thread only; created on first use.
    ui::EditorSession& getEditorSession();

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    juce::AudioProcessorValueTreeState apvts;
    std::vector<std::atomic<float>*> rawValues;
    std::vector<juce::RangedAudioParameter*> params;
    SynthEngine engine;
    std::atomic<float> cpuLoad { 0.0f };
    double currentSampleRate = 44100.0;
    std::unique_ptr<ui::EditorSession> editorSession;
    TuningData tuningData;
    std::array<LfoShapeData, kNumLfos> lfoShapes {};

    juce::MidiKeyboardState keyboardState;
    juce::MidiBuffer keyboardMidi;  // scratch for merging; preallocated so processBlock never grows it
    std::atomic<int> keyboardShown { -1 };  // -1: not chosen yet (use the default for this wrapper)

    std::array<std::atomic<int>, 128> ccMap {};  // CC -> parameter index, -1 = none
    std::atomic<int> learnTarget { -1 };
    static constexpr int kLearnFifoSize = 256;
    juce::AbstractFifo learnFifo { kLearnFifoSize };
    std::array<int, kLearnFifoSize> learnChanged {};  // parameters moved by a CC (audio -> message)

    std::atomic<int> scopeShown { 0 };
    juce::AbstractFifo scopeFifo { kScopeFifoSize };
    std::array<float, kScopeFifoSize> scopeData {};

    static constexpr int kUiFifoSize = 256;
    juce::AbstractFifo uiFifo { kUiFifoSize };
    std::array<uint32_t, kUiFifoSize> uiEvents {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoSynthProcessor)
};

} // namespace autosynth
