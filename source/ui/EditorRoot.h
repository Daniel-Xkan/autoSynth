#pragma once

// The whole editor at its design size (1440 x 840, plus 84 px when the on-screen keyboard is
// shown): header, synth page, chat panel, the keyboard strip and the overlays (mod matrix, more
// controls, preset browser, settings). The plugin editor scales it to the window. A 30 Hz timer on the message thread re-reads parameter values (atomics) and
// the session, and a display-link callback steps control animations; nothing here touches the
// audio thread.

#include "ui/ChatPanel.h"
#include "ui/Header.h"
#include "ui/KeysPanel.h"
#include "ui/LookAndFeel.h"
#include "ui/MainPage.h"
#include "ui/ModMatrixPage.h"
#include "ui/PresetBrowser.h"
#include "ui/SettingsPanel.h"
#include "ui/wavetable/WavetableEditor.h"

namespace autosynth::ui
{

class EditorRoot final : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    static constexpr int designWidth = 1440, designHeight = 840, chatWidth = 400, headerHeight = 52, keysHeight = 84;
    static constexpr int heightFor (bool keys) noexcept { return designHeight + (keys ? keysHeight : 0); }

    EditorRoot (AutoSynthProcessor& proc, EditorSession& session);
    ~EditorRoot() override;

    enum class Overlay
    {
        None,
        ModMatrix,
        More,
        Presets,
        Settings,
        Wavetable  // the wavetable editor, full window over the synth
    };
    void show (Overlay o);
    // Opens the wavetable editor for an oscillator (0-based).
    void openWavetableEditor (int oscillator);
    WavetableEditor* wavetableEditor() const { return dynamic_cast<WavetableEditor*> (overlayComp.get()); }
    Overlay overlay() const noexcept { return current; }

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    bool keyStateChanged (bool isKeyDown) override;

    // The on-screen keyboard (the processor remembers the choice in the plugin state). Showing or
    // hiding it changes this component's height; onHeightChanged lets the window follow.
    bool keysShown() const noexcept { return keysPanel->isVisible(); }
    void setKeysShown (bool shown);
    KeysPanel& keys() noexcept { return *keysPanel; }
    std::function<void()> onHeightChanged;

    // True while a text field (chat input, search, API key) has focus: keys type, not play.
    static bool textInputHasFocus();

    // Re-reads everything now (the timer does this 30 times a second).
    void refresh (bool force = false);
    void applyTheme();

    UiContext& context() noexcept { return ctx; }
    ChatPanel& chat() noexcept { return *chatPanel; }
    MainPage& main() noexcept { return *mainPage; }
    Header& headerBar() noexcept { return *header; }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void askToSave();

    LookAndFeel lnf;
    UiContext ctx;
    std::unique_ptr<Header> header;
    std::unique_ptr<MainPage> mainPage;
    std::unique_ptr<ChatPanel> chatPanel;
    std::unique_ptr<KeysPanel> keysPanel;
    std::unique_ptr<juce::Component> overlayComp;
    Overlay current = Overlay::None;
    int wavetableOsc = 0;
    int cpuTick = 0;
    int lastLearnTarget = -1;
    // Steps control animations (after Apply / Undo / Redo / A/B) at the display's frame rate;
    // idle otherwise. The 30 Hz timer also advances them where there is no display link.
    juce::VBlankAttachment vblank { this, [this] { if (ctx.animating()) refresh(); } };
};

} // namespace autosynth::ui
