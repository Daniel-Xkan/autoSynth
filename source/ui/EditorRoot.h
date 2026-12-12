#pragma once

// The whole editor at its design size (1440 x 840): header, synth page, chat panel and the
// overlays (mod matrix, more controls, preset browser, settings). The plugin editor scales it
// to the window. A 30 Hz timer on the message thread re-reads parameter values (atomics) and
// the session; nothing here touches the audio thread.

#include "ui/ChatPanel.h"
#include "ui/Header.h"
#include "ui/LookAndFeel.h"
#include "ui/MainPage.h"
#include "ui/ModMatrixPage.h"
#include "ui/PresetBrowser.h"
#include "ui/SettingsPanel.h"

namespace autosynth::ui
{

class EditorRoot final : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    static constexpr int designWidth = 1440, designHeight = 840, chatWidth = 400, headerHeight = 52;

    EditorRoot (AutoSynthProcessor& proc, EditorSession& session);
    ~EditorRoot() override;

    enum class Overlay
    {
        None,
        ModMatrix,
        More,
        Presets,
        Settings
    };
    void show (Overlay o);
    Overlay overlay() const noexcept { return current; }

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

    // Re-reads everything now (the timer does this 30 times a second).
    void refresh (bool force = false);
    void applyTheme();

    UiContext& context() noexcept { return ctx; }
    ChatPanel& chat() noexcept { return *chatPanel; }
    MainPage& main() noexcept { return *mainPage; }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void askToSave();

    LookAndFeel lnf;
    UiContext ctx;
    std::unique_ptr<Header> header;
    std::unique_ptr<MainPage> mainPage;
    std::unique_ptr<ChatPanel> chatPanel;
    std::unique_ptr<juce::Component> overlayComp;
    Overlay current = Overlay::None;
    int cpuTick = 0;
};

} // namespace autosynth::ui
