#pragma once

// The chat panel (400 px, right of the synth): SOUND DESIGNER + provider menu, the transcript
// as plain text, the proposal box (old -> new in red, Hold to audition / Discard / Apply), the
// applied and reverted states, refine buttons, and the input row (Reference audio,
// start-from toggle, Send / Stop).

#include "ui/Header.h"

namespace autosynth::ui
{

class ChatPanel final : public juce::Component
{
public:
    explicit ChatPanel (UiContext& ctx);
    ~ChatPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;
    void update();  // session state changed
    void focusInput (const juce::String& text = {});
    void send (const juce::String& text);

    class Transcript;

private:
    void showProviderMenu();
    void chooseReference();
    void referenceClicked();

    UiContext& ctx;
    std::unique_ptr<Transcript> transcript;
    juce::Viewport viewport;
    juce::OwnedArray<juce::TextButton> refine;
    juce::TextEditor input;
    IconButton sendButton;
    std::unique_ptr<juce::TextButton> reference, startFrom;
    juce::Rectangle<int> headerArea, providerArea, inputArea, inputLabel;
    bool fromCurrent = true;
    juce::String signature;
    std::unique_ptr<juce::FileChooser> chooser;
};

} // namespace autosynth::ui
