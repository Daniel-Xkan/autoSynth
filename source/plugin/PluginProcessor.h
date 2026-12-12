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

    juce::MidiKeyboardState keyboardState;
    juce::MidiBuffer keyboardMidi;  // scratch for merging; preallocated so processBlock never grows it
    std::atomic<int> keyboardShown { -1 };  // -1: not chosen yet (use the default for this wrapper)

    static constexpr int kUiFifoSize = 256;
    juce::AbstractFifo uiFifo { kUiFifoSize };
    std::array<uint32_t, kUiFifoSize> uiEvents {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoSynthProcessor)
};

} // namespace autosynth
