#include "ui/EditorRoot.h"

#include "plugin/PluginProcessor.h"
#include "ui/Fonts.h"

namespace autosynth::ui
{

EditorRoot::EditorRoot (AutoSynthProcessor& proc, EditorSession& session) : ctx (proc, session)
{
    setLookAndFeel (&lnf);
    lnf.setTheme (session.theme());
    juce::LookAndFeel::setDefaultLookAndFeel (&lnf);  // popups and alert windows

    ctx.openModMatrix = [this] { show (Overlay::ModMatrix); };
    ctx.openMore = [this] { show (Overlay::More); };
    ctx.openPresets = [this] { show (Overlay::Presets); };
    ctx.openSettings = [this] { show (Overlay::Settings); };
    ctx.closeOverlay = [this] { juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<EditorRoot> (this)] { if (safe) safe->show (Overlay::None); }); };
    ctx.onThemeChanged = [this] { applyTheme(); };
    ctx.askClaude = [this] (const juce::String& text, bool sendNow)
    {
        if (sendNow)
            chatPanel->send (text);
        else
            chatPanel->focusInput (text);
    };

    header = std::make_unique<Header> (ctx);
    header->onSave = [this] { askToSave(); };
    mainPage = std::make_unique<MainPage> (ctx);
    chatPanel = std::make_unique<ChatPanel> (ctx);
    addAndMakeVisible (*header);
    addAndMakeVisible (*mainPage);
    addAndMakeVisible (*chatPanel);

    session.addChangeListener (this);
    setWantsKeyboardFocus (true);
    setSize (designWidth, designHeight);
    refresh (true);
    startTimerHz (30);
}

EditorRoot::~EditorRoot()
{
    ctx.session.removeChangeListener (this);
    ctx.session.stopAudition();
    overlayComp.reset();
    if (&juce::LookAndFeel::getDefaultLookAndFeel() == &lnf)
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    setLookAndFeel (nullptr);
}

void EditorRoot::show (Overlay o)
{
    overlayComp.reset();
    current = o;
    switch (o)
    {
        case Overlay::ModMatrix: overlayComp = std::make_unique<ModMatrixPage> (ctx); break;
        case Overlay::More:      overlayComp = std::make_unique<MorePage> (ctx); break;
        case Overlay::Presets:
        {
            auto browser = std::make_unique<PresetBrowser> (ctx);
            browser->selectByName (ctx.proc.presetName);
            overlayComp = std::move (browser);
            break;
        }
        case Overlay::Settings:  overlayComp = std::make_unique<SettingsPanel> (ctx); break;
        case Overlay::None:      break;
    }
    if (overlayComp != nullptr)
    {
        addAndMakeVisible (*overlayComp);
        resized();
        overlayComp->grabKeyboardFocus();
    }
    refresh (true);
}

void EditorRoot::resized()
{
    auto r = getLocalBounds();
    header->setBounds (r.removeFromTop (headerHeight));
    auto chatArea = r.removeFromRight (chatWidth);
    chatPanel->setBounds (chatArea);
    mainPage->setBounds (r);
    if (overlayComp == nullptr)
        return;
    switch (current)
    {
        case Overlay::ModMatrix:
        case Overlay::More:     overlayComp->setBounds (r); break;
        case Overlay::Presets:  overlayComp->setBounds (getLocalBounds()); break;
        case Overlay::Settings: overlayComp->setBounds (chatArea); break;
        case Overlay::None:     break;
    }
}

void EditorRoot::paint (juce::Graphics& g)
{
    g.fillAll (ctx.theme().paper);
}

bool EditorRoot::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::escapeKey && current != Overlay::None)
    {
        show (Overlay::None);
        return true;
    }
    return false;
}

void EditorRoot::applyTheme()
{
    lnf.setTheme (ctx.theme());
    sendLookAndFeelChange();
    refresh (true);
    std::function<void (juce::Component&)> repaintAll = [&] (juce::Component& c)
    {
        c.repaint();
        for (auto* child : c.getChildren())
            repaintAll (*child);
    };
    repaintAll (*this);
}

void EditorRoot::refresh (bool force)
{
    const bool changed = ctx.refresh();
    if (! (changed || force))
        return;
    header->update();
    mainPage->update();
    chatPanel->update();
    if (auto* m = dynamic_cast<ModMatrixPage*> (overlayComp.get()))
        m->update();
    else if (auto* more = dynamic_cast<MorePage*> (overlayComp.get()))
        more->update();
    else if (auto* s = dynamic_cast<SettingsPanel*> (overlayComp.get()))
        s->update();
}

void EditorRoot::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (lnf.theme().dark != ctx.session.isDark())
        applyTheme();
    refresh (true);
}

void EditorRoot::timerCallback()
{
    refresh (false);
    if (++cpuTick >= 15)  // CPU readout twice a second
    {
        cpuTick = 0;
        header->repaint();
    }
}

void EditorRoot::askToSave()
{
    auto* w = new juce::AlertWindow ("Save preset", "Saved to your presets folder.", juce::MessageBoxIconType::NoIcon, this);
    const auto suggested = ctx.proc.presetName == "Init" ? juce::String ("New Patch") : ctx.proc.presetName;
    w->addTextEditor ("name", suggested, "Name");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    if (auto* e = w->getTextEditor ("name"))
        e->setFont (fonts::barlow (15.0f));
    juce::Component::SafePointer<EditorRoot> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        juce::String error;
        if (safe->ctx.session.saveCurrent (w->getTextEditorContents ("name"), error) < 0)
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Not saved", error);
        safe->refresh (true);
    }), true);
}

} // namespace autosynth::ui
