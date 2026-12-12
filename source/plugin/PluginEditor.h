#pragma once

#include "plugin/PluginProcessor.h"

#include <juce_audio_utils/juce_audio_utils.h>

namespace autosynth
{

// Test editor only: JUCE's generic parameter editor, preset buttons, a test-note
// button and an on-screen keyboard. The real UI comes in a later phase.
class AutoSynthEditor : public juce::AudioProcessorEditor, private juce::MidiKeyboardState::Listener
{
public:
    explicit AutoSynthEditor (AutoSynthProcessor&);
    ~AutoSynthEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void handleNoteOn (juce::MidiKeyboardState*, int channel, int note, float velocity) override;
    void handleNoteOff (juce::MidiKeyboardState*, int channel, int note, float velocity) override;
    void savePreset();
    void loadPreset();
    void loadWavetable();

    AutoSynthProcessor& synth;
    juce::GenericAudioProcessorEditor generic;
    juce::MidiKeyboardState keyboardState;
    juce::MidiKeyboardComponent keyboard { keyboardState, juce::MidiKeyboardComponent::horizontalKeyboard };
    juce::TextButton testNote { "Test note (hold)" }, saveButton { "Save preset..." }, loadButton { "Load preset..." },
        initButton { "Init" }, wavetableButton { "Load wavetable..." };
    juce::ComboBox wavetableTarget;
    juce::Label status;
    std::unique_ptr<juce::FileChooser> chooser;
    bool testNoteDown = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoSynthEditor)
};

} // namespace autosynth
