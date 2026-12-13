#include "ui/SettingsPanel.h"

#include "ui/Fonts.h"
#include "ui/LookAndFeel.h"

namespace autosynth::ui
{

namespace
{
constexpr int kPad = 18;
const char* kModels[] = { "claude-sonnet-5-5", "claude-opus-5-5", "claude-haiku-5-5", "claude-fable-5-2" };

void styleField (juce::TextEditor& e, const Theme& t)
{
    e.setFont (fonts::barlow (15.0f));
    e.setBorder ({});
    e.setIndents (0, 4);
    e.getProperties().set ("underline", true);
    e.applyColourToAllText (t.ink);
}
} // namespace

SettingsPanel::SettingsPanel (UiContext& c) : ctx (c)
{
    claude = makeButton ("Claude");
    mock = makeButton ("Offline mock");
    for (auto* b : { claude.get(), mock.get() })
    {
        b->setClickingTogglesState (true);
        b->getProperties().set ("noBorder", true);
        addAndMakeVisible (b);
    }
    claude->onClick = [this]
    {
        ctx.session.settings().provider.kind = "claude";
        ctx.session.saveSettings();
        update();
    };
    mock->onClick = [this]
    {
        ctx.session.settings().provider.kind = "mock";
        ctx.session.saveSettings();
        update();
    };

    styleField (model, ctx.theme());
    model.onReturnKey = [this] { applyModel(); };
    model.onFocusLost = [this] { applyModel(); };
    addAndMakeVisible (model);
    modelMenu = makeButton ("Choose", false, 12.0f);
    modelMenu->onClick = [this]
    {
        juce::PopupMenu m;
        for (int i = 0; i < (int) std::size (kModels); ++i)
            m.addItem (i + 1, kModels[i], true, model.getText() == kModels[i]);
        juce::Component::SafePointer<SettingsPanel> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (modelMenu.get()), [safe] (int r)
        {
            if (safe == nullptr || r == 0)
                return;
            safe->model.setText (kModels[r - 1], false);
            safe->applyModel();
        });
    };
    addAndMakeVisible (*modelMenu);

    styleField (key, ctx.theme());
    key.setPasswordCharacter ((juce::juce_wchar) 0x2022);
    key.setTextToShowWhenEmpty ("sk-ant-...", ctx.theme().faint);
    key.onReturnKey = [this] { saveKey(); };
    addAndMakeVisible (key);

    save = makeButton ("Save to Keychain", true);
    save->onClick = [this] { saveKey(); };
    remove = makeButton ("Remove key");
    remove->onClick = [this] { removeKey(); };
    done = makeButton ("Done", false);
    done->getProperties().set ("inkBorder", true);
    done->onClick = [this]
    {
        applyModel();
        if (ctx.closeOverlay)
            ctx.closeOverlay();
    };
    for (auto* b : { save.get(), remove.get(), done.get() })
        addAndMakeVisible (b);

    animate = makeButton ("Animate");
    reduce = makeButton ("Reduce motion");
    for (auto* b : { animate.get(), reduce.get() })
    {
        b->setClickingTogglesState (true);
        b->getProperties().set ("noBorder", true);
        addAndMakeVisible (b);
    }
    animate->onClick = [this] { ctx.session.setReduceMotion (false); update(); };
    reduce->onClick = [this] { ctx.session.setReduceMotion (true); update(); };
    update();
}

juce::String SettingsPanel::keyStatus() const
{
    using S = ai::keystore::Source;
    S source = S::None;
    const auto k = ai::keystore::resolveApiKey ("claude", &source);
    switch (source)
    {
        case S::Environment: return "Using the key from " + ai::keystore::envVarFor ("claude") + ".";
        case S::Keychain:    return "A key is saved in the Keychain (ends " + k.getLastCharacters (4) + ").";
        case S::None:        break;
    }
    return "No key saved. Keys stay on this Mac, in the Keychain.";
}

void SettingsPanel::saveKey()
{
    const auto text = key.getText().trim();
    if (text.isEmpty())
    {
        message = "Paste your Anthropic API key first.";
        repaint();
        return;
    }
    juce::String error;
    if (ai::keystore::storeKey ("claude", text, error))
    {
        key.clear();
        message = "Saved.";
        ctx.session.refreshProvider();
    }
    else
        message = error.isNotEmpty() ? error : juce::String ("Could not save the key.");
    update();
}

void SettingsPanel::removeKey()
{
    ai::keystore::deleteKey ("claude");
    message = "Key removed from the Keychain.";
    ctx.session.refreshProvider();
    update();
}

void SettingsPanel::applyModel()
{
    const auto m = model.getText().trim();
    if (m.isEmpty() || m == ctx.session.settings().provider.model)
        return;
    ctx.session.settings().provider.model = m;
    ctx.session.saveSettings();
    message = "Model set to " + m + ".";
    repaint();
}

void SettingsPanel::update()
{
    const bool isMock = ctx.session.settings().provider.kind == "mock";
    claude->setToggleState (! isMock, juce::dontSendNotification);
    mock->setToggleState (isMock, juce::dontSendNotification);
    animate->setToggleState (! ctx.session.reduceMotion(), juce::dontSendNotification);
    reduce->setToggleState (ctx.session.reduceMotion(), juce::dontSendNotification);
    if (! model.hasKeyboardFocus (true))
        model.setText (ctx.session.settings().provider.model, false);
    model.applyColourToAllText (ctx.theme().ink);
    key.applyColourToAllText (ctx.theme().ink);
    repaint();
}

void SettingsPanel::resized()
{
    auto r = getLocalBounds().withTrimmedLeft (1).reduced (kPad, 0);
    title = r.removeFromTop (44);
    done->setBounds (title.getRight() - 60, title.getCentreY() - 15, 60, 30);
    r.removeFromTop (20);
    providerLabel = r.removeFromTop (16);
    r.removeFromTop (6);
    auto seg = r.removeFromTop (32);
    claude->setBounds (seg.getX() + 1, seg.getY() + 1, 120, 30);
    mock->setBounds (seg.getX() + 122, seg.getY() + 1, 120, 30);
    r.removeFromTop (24);
    modelLabel = r.removeFromTop (16);
    r.removeFromTop (6);
    auto mr = r.removeFromTop (28);
    modelMenu->setBounds (mr.removeFromRight (70));
    mr.removeFromRight (10);
    model.setBounds (mr);
    r.removeFromTop (24);
    keyLabel = r.removeFromTop (16);
    r.removeFromTop (6);
    key.setBounds (r.removeFromTop (28));
    r.removeFromTop (8);
    statusArea = r.removeFromTop (36);
    r.removeFromTop (6);
    auto br = r.removeFromTop (32);
    save->setBounds (br.removeFromLeft (140));
    br.removeFromLeft (8);
    remove->setBounds (br.removeFromLeft (110));
    r.removeFromTop (12);
    messageArea = r.removeFromTop (40);
    r.removeFromTop (12);
    motionLabel = r.removeFromTop (16);
    r.removeFromTop (6);
    auto ms = r.removeFromTop (32);
    animate->setBounds (ms.getX() + 1, ms.getY() + 1, 120, 30);
    reduce->setBounds (ms.getX() + 122, ms.getY() + 1, 120, 30);
    r.removeFromTop (8);
    motionNote = r.removeFromTop (36);
}

void SettingsPanel::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    g.fillAll (t.paper);
    g.setColour (t.ink);
    g.fillRect (0, 0, 1, getHeight());
    g.setColour (t.rule);
    g.fillRect (1, title.getBottom(), getWidth() - 1, 1);
    drawSectionLabel (g, t, "Settings", title.toFloat());

    g.setColour (t.muted);
    g.setFont (fonts::barlow (11.0f));
    g.drawText ("Provider", providerLabel, juce::Justification::centredLeft, false);
    g.drawText ("Model", modelLabel, juce::Justification::centredLeft, false);
    g.drawText ("Anthropic API key (your own)", keyLabel, juce::Justification::centredLeft, false);
    g.drawText ("Motion", motionLabel, juce::Justification::centredLeft, false);
    g.setColour (t.ink);
    g.drawRect (claude->getBounds().getUnion (mock->getBounds()).expanded (1), 1);
    g.fillRect (mock->getX() - 1, mock->getY(), 1, mock->getHeight());
    g.drawRect (animate->getBounds().getUnion (reduce->getBounds()).expanded (1), 1);
    g.fillRect (reduce->getX() - 1, reduce->getY(), 1, reduce->getHeight());

    g.setFont (fonts::barlow (12.0f));
    g.setColour (t.muted);
    g.drawFittedText (keyStatus(), statusArea, juce::Justification::centredLeft, 2);
    g.drawFittedText (ctx.session.reduceMotionFollowsSystem()
                          ? juce::String ("Knobs glide to new values after Apply, Undo and A/B. Following the system's Reduce motion setting.")
                          : juce::String ("Knobs glide to new values after Apply, Undo and A/B, or jump with Reduce motion."),
                      motionNote, juce::Justification::topLeft, 2);
    g.setColour (t.text2);
    g.drawFittedText (message, messageArea, juce::Justification::topLeft, 2);
    g.setColour (t.muted);
    g.drawFittedText ("The offline mock needs no key: it follows simple keyword rules, for trying the flow.",
                      { getLocalBounds().getX() + kPad, getHeight() - 60, getWidth() - 2 * kPad, 40 }, juce::Justification::topLeft, 2);
}

} // namespace autosynth::ui
