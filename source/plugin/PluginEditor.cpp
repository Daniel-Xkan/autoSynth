#include "plugin/PluginEditor.h"

namespace autosynth
{

AutoSynthEditor::AutoSynthEditor (AutoSynthProcessor& p)
    : AudioProcessorEditor (p), synth (p), generic (p)
{
    addAndMakeVisible (generic);
    addAndMakeVisible (keyboard);
    addAndMakeVisible (testNote);
    addAndMakeVisible (saveButton);
    addAndMakeVisible (loadButton);
    addAndMakeVisible (initButton);
    addAndMakeVisible (wavetableButton);
    addAndMakeVisible (wavetableTarget);
    for (int o = 1; o <= kNumOscillators; ++o)
        wavetableTarget.addItem ("Osc " + juce::String (o), o);
    wavetableTarget.setSelectedId (1, juce::dontSendNotification);
    wavetableTarget.setTooltip ("Oscillator that receives the imported wavetable");
    wavetableButton.onClick = [this] { loadWavetable(); };
    addAndMakeVisible (status);

    keyboardState.addListener (this);
    keyboard.setAvailableRange (24, 108);
    keyboard.setLowestVisibleKey (48);

    testNote.onStateChange = [this]
    {
        const bool down = testNote.isDown();
        if (down == testNoteDown)
            return;
        testNoteDown = down;
        synth.pushUiMidi (down ? juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100)
                                   : juce::MidiMessage::noteOff (1, 60));
    };
    saveButton.onClick = [this] { savePreset(); };
    loadButton.onClick = [this] { loadPreset(); };
    initButton.onClick = [this]
    {
        synth.applyPreset ({ "Init", preset::defaultValues() });
        status.setText ("Loaded Init", juce::dontSendNotification);
    };
    status.setText ("Preset: " + synth.presetName, juce::dontSendNotification);

    setResizable (true, true);
    setResizeLimits (800, 400, 2400, 1600);
    setSize (1000, 720);
}

AutoSynthEditor::~AutoSynthEditor()
{
    keyboardState.removeListener (this);
}

void AutoSynthEditor::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));
}

void AutoSynthEditor::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (36).reduced (4);
    testNote.setBounds (top.removeFromLeft (140));
    top.removeFromLeft (8);
    saveButton.setBounds (top.removeFromLeft (110));
    top.removeFromLeft (4);
    loadButton.setBounds (top.removeFromLeft (110));
    top.removeFromLeft (4);
    initButton.setBounds (top.removeFromLeft (60));
    top.removeFromLeft (8);
    wavetableButton.setBounds (top.removeFromLeft (130));
    top.removeFromLeft (4);
    wavetableTarget.setBounds (top.removeFromLeft (80));
    top.removeFromLeft (8);
    status.setBounds (top);
    keyboard.setBounds (r.removeFromBottom (80));
    generic.setBounds (r);
}

void AutoSynthEditor::handleNoteOn (juce::MidiKeyboardState*, int channel, int note, float velocity)
{
    synth.pushUiMidi (juce::MidiMessage::noteOn (channel, note, velocity));
}

void AutoSynthEditor::handleNoteOff (juce::MidiKeyboardState*, int channel, int note, float)
{
    synth.pushUiMidi (juce::MidiMessage::noteOff (channel, note));
}

void AutoSynthEditor::savePreset()
{
    chooser = std::make_unique<juce::FileChooser> ("Save preset", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                   "*.json");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              auto file = fc.getResult();
                              if (file == juce::File())
                                  return;
                              file = file.withFileExtension ("json");
                              synth.presetName = file.getFileNameWithoutExtension();
                              const bool ok = synth.savePresetToFile (file);
                              status.setText (ok ? "Saved " + file.getFileName() : "Could not save " + file.getFullPathName(),
                                              juce::dontSendNotification);
                          });
}

void AutoSynthEditor::loadWavetable()
{
    chooser = std::make_unique<juce::FileChooser> ("Load wavetable (.wav: single cycle or Serum-style)",
                                                   juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                   "*.wav;*.aif;*.aiff;*.flac");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto file = fc.getResult();
                              if (file == juce::File())
                                  return;
                              const int osc = wavetableTarget.getSelectedId() - 1;
                              juce::String error;
                              if (synth.loadUserWavetableFile (osc, file, error))
                              {
                                  const auto* t = synth.getUserWavetable (osc);
                                  status.setText ("Osc " + juce::String (osc + 1) + ": " + t->name + " (" + juce::String (t->numFrames)
                                                      + (t->numFrames == 1 ? " frame)" : " frames)"),
                                                  juce::dontSendNotification);
                              }
                              else
                                  status.setText ("Wavetable not loaded: " + error, juce::dontSendNotification);
                          });
}

void AutoSynthEditor::loadPreset()
{
    chooser = std::make_unique<juce::FileChooser> ("Load preset", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                   "*.json");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto file = fc.getResult();
                              if (file == juce::File())
                                  return;
                              const auto report = synth.loadPresetFromFile (file);
                              if (! report.ok)
                                  status.setText ("Load failed: " + report.error, juce::dontSendNotification);
                              else
                                  status.setText ("Loaded " + synth.presetName + " (" + juce::String (report.unknownIds.size())
                                                      + " unknown ids ignored, " + juce::String (report.missingIds.size())
                                                      + " missing ids set to default)",
                                                  juce::dontSendNotification);
                          });
}

} // namespace autosynth
