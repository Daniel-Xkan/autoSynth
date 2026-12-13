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
    ctx.openWavetableEditor = [this] (int o) { openWavetableEditor (o); };
    ctx.openLfoEditor = [this] (int l) { openLfoEditor (l); };
    ctx.closeOverlay = [this] { juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<EditorRoot> (this)] { if (safe) safe->show (Overlay::None); }); };
    ctx.onThemeChanged = [this] { applyTheme(); };
    ctx.toggleKeys = [this] { setKeysShown (! keysShown()); };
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
    keysPanel = std::make_unique<KeysPanel> (ctx);
    addChildComponent (*keysPanel);
    keysPanel->setVisible (proc.isKeyboardShown());

    session.addChangeListener (this);
    setWantsKeyboardFocus (true);
    setSize (designWidth, heightFor (keysShown()));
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

void EditorRoot::openWavetableEditor (int oscillator)
{
    wavetableOsc = juce::jlimit (0, kNumOscillators - 1, oscillator);
    show (Overlay::Wavetable);
}

void EditorRoot::openLfoEditor (int lfo)
{
    lfoShapeIndex = juce::jlimit (0, kNumLfos - 1, lfo);
    show (Overlay::LfoShape);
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
        case Overlay::Wavetable: overlayComp = std::make_unique<WavetableEditor> (ctx, wavetableOsc); break;
        case Overlay::LfoShape:  overlayComp = std::make_unique<LfoEditor> (ctx, lfoShapeIndex); break;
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

void EditorRoot::setKeysShown (bool shown)
{
    ctx.proc.setKeyboardShown (shown);
    if (shown == keysShown() && getHeight() == heightFor (shown))
        return;
    if (! shown)
        keysPanel->releaseAll();
    keysPanel->setVisible (shown);
    setSize (designWidth, heightFor (shown));
    header->update();
    if (onHeightChanged)
        onHeightChanged();
    if (shown && isShowing() && ! textInputHasFocus())
        grabKeyboardFocus();
}

bool EditorRoot::textInputHasFocus()
{
    for (auto* c = juce::Component::getCurrentlyFocusedComponent(); c != nullptr; c = c->getParentComponent())
        if (dynamic_cast<juce::TextEditor*> (c) != nullptr)
            return true;
    return false;
}

void EditorRoot::resized()
{
    auto r = getLocalBounds();
    if (keysPanel->isVisible())
        keysPanel->setBounds (r.removeFromBottom (keysHeight));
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
        case Overlay::Presets:
        case Overlay::Wavetable:
        case Overlay::LfoShape: overlayComp->setBounds (getLocalBounds().withHeight (designHeight)); break;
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
    // Computer keys play the on-screen keyboard. A focused text field consumes its own keys
    // before they reach here; the check also covers keys it passes on (e.g. with Shift).
    if (keysShown() && ! textInputHasFocus() && keysPanel->handleKeyDown (k))
        return true;
    return false;
}

bool EditorRoot::keyStateChanged (bool)
{
    // Key releases bubble up from whichever child has focus (a text field passes them on).
    return keysPanel->releaseUpKeys();
}

void EditorRoot::applyTheme()
{
    lnf.setTheme (ctx.theme());
    keysPanel->applyTheme();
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
    else if (auto* w = dynamic_cast<WavetableEditor*> (overlayComp.get()))
        w->update();
    else if (auto* l = dynamic_cast<LfoEditor*> (overlayComp.get()))
        l->update();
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
    // Parameters moved by learned MIDI controllers: tell the host and the attachments.
    ctx.proc.flushMidiLearnUpdates();
    refresh (lastLearnTarget != ctx.proc.getMidiLearnTarget());
    lastLearnTarget = ctx.proc.getMidiLearnTarget();

    // The host may restore a state that shows or hides the keyboard.
    if (ctx.proc.isKeyboardShown() != keysShown())
        setKeysShown (ctx.proc.isKeyboardShown());
    // Notes from computer keys stop when their key is up, even if the release went elsewhere
    // (focus moved, the window was deactivated).
    if (keysPanel->anyComputerKeyHeld())
    {
        if (! hasKeyboardFocus (true))
            keysPanel->releaseAll();
        else
            keysPanel->releaseUpKeys();
    }
    // With the keyboard shown, the editor takes focus whenever its window is active and nothing
    // inside it has focus (at launch, or after the window itself took it), so keys play at once.
    if (keysShown() && isShowing())
    {
        auto* focused = juce::Component::getCurrentlyFocusedComponent();
        const bool focusOutside = focused == nullptr || (focused != this && ! isParentOf (focused) && focused->isParentOf (this));
        if (focusOutside)
            if (auto* peer = getPeer(); peer != nullptr && peer->isFocused())
                grabKeyboardFocus();
    }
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
    w->addTextEditor ("author", ctx.session.suggestedAuthor(), "Author");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    for (auto* id : { "name", "author" })
        if (auto* e = w->getTextEditor (id))
            e->setFont (fonts::barlow (15.0f));
    juce::Component::SafePointer<EditorRoot> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        juce::String error;
        if (safe->ctx.session.saveCurrent (w->getTextEditorContents ("name"), error, w->getTextEditorContents ("author")) < 0)
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Not saved", error);
        safe->refresh (true);
    }), true);
}

} // namespace autosynth::ui
