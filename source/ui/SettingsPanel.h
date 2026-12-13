#pragma once

// AI settings, shown over the chat panel: provider, model, and the user's API key (stored in the
// macOS Keychain; never written to the settings file). Saving a key or switching model swaps the
// provider behind the session, so the conversation, proposals and undo history are kept.
// Motion: whether controls glide to their new values after Apply / Undo / Redo / A/B, or jump
// (follows the system's Reduce motion setting until chosen here).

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
    std::unique_ptr<juce::TextButton> animate, reduce;  // Motion: controls glide to new values, or jump
    juce::TextEditor model, key;
    juce::String message;
    juce::Rectangle<int> title, providerLabel, modelLabel, keyLabel, statusArea, messageArea, motionLabel, motionNote;
};

} // namespace autosynth::ui
