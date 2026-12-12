#pragma once

// AI settings, shown over the chat panel: provider, model, and the user's API key (stored in the
// macOS Keychain; never written to the settings file). Saving a key or switching model swaps the
// provider behind the session, so the conversation, proposals and undo history are kept.

#include "ui/Controls.h"

namespace autosynth::ui
{

class SettingsPanel final : public juce::Component
{
public:
    explicit SettingsPanel (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void resized() override;
    void update();

private:
    void saveKey();
    void removeKey();
    void applyModel();
    juce::String keyStatus() const;

    UiContext& ctx;
    std::unique_ptr<juce::TextButton> claude, mock, modelMenu, save, remove, done;
    juce::TextEditor model, key;
    juce::String message;
    juce::Rectangle<int> title, providerLabel, modelLabel, keyLabel, statusArea, messageArea;
};

} // namespace autosynth::ui
