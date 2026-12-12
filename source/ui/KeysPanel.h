#pragma once

// The on-screen keyboard strip along the bottom of the editor (shown by default in the
// standalone app, toggled with "Keys" in the header). Drawn in the plain style: paper keys with
// rule hairlines, black keys in the faint token, pressed keys in ink; no shadows or gradients.
//
// Notes go to the processor's juce::MidiKeyboardState, which processBlock merges into the
// incoming MIDI. The computer keys follow JUCE's layout: A W S E D F T G Y H U J K O L P ;
// play from the base note up (A = C), Z and X shift an octave. EditorRoot routes key presses
// here only when no text field has focus, so typing in the chat never plays notes.

#include "ui/Controls.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <array>

namespace autosynth::ui
{

class KeysPanel final : public juce::Component
{
public:
    static constexpr int lowestNote = 21, highestNote = 108;  // the whole piano, A0..C8: 52 white keys
    static constexpr int minOctave = 2, maxOctave = 8;        // base note C1..C7 for the computer keys
    static constexpr int labelWidth = 160;

    explicit KeysPanel (UiContext& ctx);
    ~KeysPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // A key went down (EditorRoot::keyPressed, auto-repeat included). Returns true if it plays a
    // note or shifts the octave. Keys with Cmd, Ctrl or Alt are left alone.
    bool handleKeyDown (const juce::KeyPress&);
    // Releases notes whose computer key is no longer held. Returns true if any was released.
    bool releaseUpKeys();
    // Releases every note started from the computer keys.
    void releaseAll();

    int octave() const noexcept { return baseOctave; }
    void setOctave (int o);
    int baseNote() const noexcept { return baseOctave * 12; }
    bool anyComputerKeyHeld() const noexcept;

    juce::MidiKeyboardComponent& keyboard() noexcept;
    void applyTheme();

    // The layout JUCE's MidiKeyboardComponent uses: semitone offset = index in this string.
    static constexpr const char* keyLayout = "awsedftgyhujkolp;";

private:
    class Keyboard;
    UiContext& ctx;
    std::unique_ptr<Keyboard> keys;
    int baseOctave = 5;  // A plays C4 (middle C, MIDI 60)
    std::array<int, 17> held;  // note started by each computer key, or -1
    juce::Rectangle<int> labelArea;
};

} // namespace autosynth::ui
