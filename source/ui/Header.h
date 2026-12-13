#pragma once

#include <array>

// Header (52 px): name; preset prev / name (opens the browser) / next with "edited, not saved"
// in red after an AI apply; Save, Undo, Redo; Compare A | B; Keys (on-screen keyboard); Dark/Light; voices, glide, CPU
// (and oversampling when the parameter exists); master level.

#include "ui/Controls.h"

namespace autosynth::ui
{

// Square-cornered icon button drawn from SVG-like strokes (24-unit viewBox).
class IconButton final : public juce::Button
{
public:
    enum class Icon
    {
        Prev,
        Next,
        Undo,
        Redo,
        Send,
        Stop,
        Wave
    };
    IconButton (UiContext& ctx, Icon icon, bool bordered, bool primary = false);
    void paintButton (juce::Graphics&, bool highlighted, bool down) override;
    static void drawIcon (juce::Graphics&, Icon, juce::Rectangle<float> box, juce::Colour, float stroke);
    void setIcon (Icon i) { icon = i; repaint(); }

private:
    UiContext& ctx;
    Icon icon;
    bool bordered, primary;
};

class Header final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit Header (UiContext& ctx);
    ~Header() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void update();
    // The voice settings pop-over (voice mode, polyphony, priority, glide); also used by the snapshot tool.
    juce::CallOutBox* openVoiceSettings();
    std::unique_ptr<juce::Component> makeVoiceSettings();  // its content (the snapshot tool draws it in place)
    juce::Rectangle<int> voiceSettingsAnchor() const { return voiceArea(); }

    std::function<void()> onSave;

private:
    struct MasterBar;
    juce::Rectangle<int> voiceArea() const;
    UiContext& ctx;
    IconButton prev, next, undo, redo;
    std::unique_ptr<juce::TextButton> save, theme, keys, a, b;
    std::unique_ptr<MasterBar> master;
    std::unique_ptr<juce::FileChooser> tuningChooser;  // outlives the pop-over (which closes when the dialog opens)
    std::unique_ptr<MenuLabel> oversampling;
    std::array<int, 3> statWidths { 70, 80, 52 };
    int statGap = 20;
    juce::Rectangle<int> nameCell, presetArea, compareLabel, statsArea, masterLabel, masterValue;
    std::vector<int> separators;
};

} // namespace autosynth::ui
