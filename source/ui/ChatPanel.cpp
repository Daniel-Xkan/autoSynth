#include "ui/ChatPanel.h"

#include "plugin/PluginProcessor.h"
#include "ui/Fonts.h"
#include "ui/LookAndFeel.h"
#include "ui/ProposalSummary.h"

namespace autosynth::ui
{

namespace
{
constexpr int kPadX = 18;

float layoutHeight (const juce::String& text, const juce::Font& font, float width, float lineSpacing = 1.4f)
{
    juce::AttributedString s;
    s.append (text, font);
    s.setLineSpacing (font.getHeight() * (lineSpacing - 1.0f));
    juce::TextLayout tl;
    tl.createLayout (s, width);
    return tl.getHeight();
}

void drawLayout (juce::Graphics& g, const juce::String& text, const juce::Font& font, juce::Colour c, juce::Rectangle<float> r,
                 float lineSpacing = 1.4f)
{
    juce::AttributedString s;
    s.append (text, font, c);
    s.setLineSpacing (font.getHeight() * (lineSpacing - 1.0f));
    juce::TextLayout tl;
    tl.createLayout (s, r.getWidth());
    tl.draw (g, r);
}

// A block of the transcript; heights depend on the width.
class Block : public juce::Component
{
public:
    virtual int heightFor (int width) = 0;
};

class MessageBlock final : public Block
{
public:
    MessageBlock (UiContext& c, EditorSession::Entry e) : ctx (c), entry (std::move (e)) {}

    juce::String who() const
    {
        switch (entry.kind)
        {
            case EditorSession::Entry::Kind::User:      return "You";
            case EditorSession::Entry::Kind::Assistant: return ctx.session.providerLabel();
            case EditorSession::Entry::Kind::Error:     return "Not sent";
            case EditorSession::Entry::Kind::Note:      break;
        }
        return {};
    }
    juce::Font font() const
    {
        return fonts::barlow (entry.kind == EditorSession::Entry::Kind::User ? 15.0f : 14.0f);
    }
    int heightFor (int width) override
    {
        const float label = who().isEmpty() ? 0.0f : 16.0f;
        return (int) std::ceil (label + layoutHeight (entry.text, font(), (float) width, 1.45f)) + 2;
    }
    void paint (juce::Graphics& g) override
    {
        const auto& t = ctx.theme();
        auto r = getLocalBounds().toFloat();
        if (who().isNotEmpty())
        {
            g.setFont (fonts::barlow (11.0f));
            g.setColour (t.muted);
            g.drawText (who(), r.removeFromTop (16.0f), juce::Justification::topLeft, false);
        }
        const auto col = entry.kind == EditorSession::Entry::Kind::User        ? t.ink
                         : entry.kind == EditorSession::Entry::Kind::Assistant ? t.text2
                         : entry.kind == EditorSession::Entry::Kind::Error     ? t.ink
                                                                               : t.muted;
        drawLayout (g, entry.text, font(), col, r, 1.45f);
    }

private:
    UiContext& ctx;
    EditorSession::Entry entry;
};

class ActionBlock final : public Block
{
public:
    ActionBlock (UiContext& c, juce::String text, juce::String buttonText, std::function<void()> action, bool redButton, bool inkRule)
        : ctx (c), message (std::move (text)), rule (inkRule)
    {
        if (buttonText.isNotEmpty())
        {
            button = makeButton (buttonText);
            button->getProperties().set ("red", redButton);
            button->onClick = std::move (action);
            addAndMakeVisible (*button);
        }
    }
    int heightFor (int) override { return 41; }
    void resized() override
    {
        if (button)
        {
            const int w = (int) textWidth (fonts::barlow (13.0f), button->getButtonText()) + 26;
            button->setBounds (getWidth() - w, 11, w, 30);
        }
    }
    void paint (juce::Graphics& g) override
    {
        const auto& t = ctx.theme();
        g.setColour (rule ? t.ink : t.rule);
        g.fillRect (0, 0, getWidth(), 1);
        g.setColour (t.muted);
        g.setFont (fonts::barlow (13.0f));
        g.drawText (message, juce::Rectangle<int> (0, 11, getWidth() - (button ? button->getWidth() + 8 : 0), 30),
                    juce::Justification::centredLeft, true);
    }

    std::unique_ptr<juce::TextButton> button;

private:
    UiContext& ctx;
    juce::String message;
    bool rule;
};

// "Proposed revision · N changes": the biggest changes, then collapsed groups.
class ProposalBox final : public Block
{
public:
    explicit ProposalBox (UiContext& c) : ctx (c)
    {
        if (const auto& p = ctx.session.pending(); p.has_value())
            summary = summarise (*p, 5, parameterList(), &ctx.view.values);
        audition = makeButton ("Hold to audition");
        discard = makeButton ("Discard");
        apply = makeButton ("Apply", true);
        audition->setTooltip ("Plays the proposal while held");
        audition->onStateChange = [this]
        {
            if (audition->isDown())
                ctx.session.startAudition();
            else if (ctx.session.auditioning())
                ctx.session.stopAudition();
        };
        discard->onClick = [this] { ctx.session.discard(); };
        apply->onClick = [this] { ctx.session.apply(); };
        for (auto* b : { audition.get(), discard.get(), apply.get() })
            addAndMakeVisible (b);
        expanded.resize (summary.groups.size(), false);
    }

    std::function<void()> onLayoutChanged;

    int rowsHeight() const
    {
        int n = (int) summary.top.size();
        for (size_t i = 0; i < summary.groups.size(); ++i)
            n += 1 + (expanded[i] ? (int) summary.groups[i].rows.size() : 0);
        return n * kRow;
    }
    int heightFor (int) override { return 36 + rowsHeight() + 54; }

    void resized() override
    {
        const int y = 36 + rowsHeight() + 10;
        audition->setBounds (12, y, (int) textWidth (fonts::barlow (13.0f), "Hold to audition") + 24, 34);
        discard->setBounds (audition->getRight() + 8, y, (int) textWidth (fonts::barlow (13.0f), "Discard") + 24, 34);
        const int aw = (int) textWidth (fonts::barlow (13.0f, fonts::Weight::SemiBold), "Apply") + 44;
        apply->setBounds (getWidth() - 12 - aw, y, aw, 34);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = ctx.theme();
        const int w = getWidth();
        g.setColour (t.red);
        g.drawRect (getLocalBounds(), 1);
        g.fillRect (0, 35, w, 1);
        g.setFont (fonts::barlow (13.0f, fonts::Weight::SemiBold));
        g.drawText ("Proposed revision", 12, 0, 200, 36, juce::Justification::centredLeft, false);
        g.setFont (fonts::barlow (12.0f));
        g.drawText (juce::String (summary.total) + (summary.total == 1 ? " change" : " changes"), w - 132, 1, 120, 36,
                    juce::Justification::centredRight, false);

        int y = 36;
        auto row = [&] (const ChangeRow& r, int indent)
        {
            g.setColour (t.fill);
            g.fillRect (1, y + kRow - 1, w - 2, 1);
            g.setFont (fonts::barlow (12.0f));
            g.setColour (t.muted);
            g.drawText (r.label, 12 + indent, y, 168 - indent, kRow, juce::Justification::centredLeft, true);
            g.drawText (r.before, 182, y, 76, kRow, juce::Justification::centredRight, true);
            g.setColour (t.faint);
            g.drawText (juce::String::charToString ((juce::juce_wchar) 0x2192), 262, y, 16, kRow, juce::Justification::centred, false);
            g.setColour (t.red);
            g.setFont (fonts::barlow (12.0f, fonts::Weight::Medium));
            g.drawText (r.after, 282, y, w - 282 - 12, kRow, juce::Justification::centredLeft, true);
            y += kRow;
        };
        for (const auto& r : summary.top)
            row (r, 0);
        groupAreas.clear();
        for (size_t i = 0; i < summary.groups.size(); ++i)
        {
            const auto& gr = summary.groups[i];
            groupAreas.push_back ({ 0, y, w, kRow });
            g.setColour (t.fill);
            g.fillRect (1, y + kRow - 1, w - 2, 1);
            g.setFont (fonts::barlow (12.0f));
            g.setColour (t.ink);
            g.drawText (gr.name, 12, y, 240, kRow, juce::Justification::centredLeft, false);
            g.setColour (t.muted);
            g.drawText (expanded[i] ? juce::String ("less") : juce::String ((int) gr.rows.size()) + " more", 282, y, w - 294, kRow,
                        juce::Justification::centredLeft, false);
            y += kRow;
            if (expanded[i])
                for (const auto& r : gr.rows)
                    row (r, 10);
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        for (size_t i = 0; i < groupAreas.size(); ++i)
            if (groupAreas[i].contains (e.getPosition()))
            {
                expanded[i] = ! expanded[i];
                if (onLayoutChanged)
                    onLayoutChanged();
                return;
            }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        bool over = false;
        for (const auto& a : groupAreas)
            over = over || a.contains (e.getPosition());
        setMouseCursor (over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }

private:
    static constexpr int kRow = 25;
    UiContext& ctx;
    ProposalSummary summary;
    std::vector<bool> expanded;
    std::vector<juce::Rectangle<int>> groupAreas;
    std::unique_ptr<juce::TextButton> audition, discard, apply;
};

// "Applied N changes" + Undo, and the full-width A, before | B, revised switch.
class AppliedBlock final : public Block
{
public:
    explicit AppliedBlock (UiContext& c) : ctx (c)
    {
        undo = makeButton ("Undo");
        undo->onClick = [this] { ctx.session.undo(); };
        a = makeButton ("A, before");
        b = makeButton ("B, revised");
        for (auto* x : { a.get(), b.get() })
        {
            x->setClickingTogglesState (true);
            x->getProperties().set ("noBorder", true);
        }
        a->onClick = [this] { ctx.session.selectAB (false); };
        b->onClick = [this] { ctx.session.selectAB (true); };
        a->setToggleState (! ctx.session.isB(), juce::dontSendNotification);
        b->setToggleState (ctx.session.isB(), juce::dontSendNotification);
        for (auto* x : { undo.get(), a.get(), b.get() })
            addAndMakeVisible (x);
    }
    int heightFor (int) override { return 11 + 30 + 10 + 34; }
    void resized() override
    {
        undo->setBounds (getWidth() - 62, 11, 62, 30);
        const int half = (getWidth() - 2) / 2;
        a->setBounds (1, 52, half, 32);
        b->setBounds (2 + half, 52, getWidth() - 3 - half, 32);
    }
    void paint (juce::Graphics& g) override
    {
        const auto& t = ctx.theme();
        g.setColour (t.ink);
        g.fillRect (0, 0, getWidth(), 1);
        g.drawRect (0, 51, getWidth(), 34, 1);
        g.fillRect (b->getX() - 1, 51, 1, 34);
        g.setFont (fonts::barlow (13.0f));
        const int n = ctx.session.lastChangeCount();
        g.drawText ("Applied " + juce::String (n) + (n == 1 ? " change" : " changes"), 0, 11, 240, 30, juce::Justification::centredLeft, false);
    }

private:
    UiContext& ctx;
    std::unique_ptr<juce::TextButton> undo, a, b;
};

class BusyBlock final : public Block
{
public:
    explicit BusyBlock (UiContext& c) : ctx (c)
    {
        stop = makeButton ("Stop");
        stop->setTooltip ("Stop the request (nothing is proposed)");
        stop->onClick = [this] { ctx.session.cancel(); };
        addAndMakeVisible (*stop);
        finish = makeButton ("Finish");
        finish->setTooltip ("Stop listening and propose the patch as it is now");
        finish->onClick = [this] { ctx.session.stopListening(); finish->setEnabled (false); };
        addChildComponent (*finish);
    }
    int heightFor (int) override { return 30; }
    void resized() override
    {
        stop->setBounds (getWidth() - 60, 0, 60, 28);
        finish->setBounds (stop->getX() - 8 - 68, 0, 68, 28);
    }
    // "Listening, round 2 of 3" while the listen-and-refine loop runs (round 0 is the draft's render).
    juce::String status() const
    {
        const int r = ctx.session.listenRound(), n = ctx.session.listenRounds();
        if (r < 0)
            return ctx.session.providerLabel() + " is working on it";
        if (n <= 0)
            return "Listening";
        return "Listening, round " + juce::String (juce::jmin (r + 1, n)) + " of " + juce::String (n);
    }
    void paint (juce::Graphics& g) override
    {
        const bool listening = ctx.session.listenRound() >= 0;
        if (finish->isVisible() != listening)
            finish->setVisible (listening);
        g.setColour (ctx.theme().muted);
        g.setFont (fonts::barlow (13.0f));
        const int right = (listening ? finish->getX() : stop->getX()) - 10;
        const auto dots = juce::String::repeatedString (".", 1 + (int) ((juce::Time::getMillisecondCounter() / 400) % 3));
        g.drawText (listening ? status() : status() + dots,
                    0, 0, right, 28, juce::Justification::centredLeft, true);
    }

private:
    UiContext& ctx;
    std::unique_ptr<juce::TextButton> stop, finish;
};
} // namespace

//==============================================================================
class ChatPanel::Transcript final : public juce::Component, private juce::Timer
{
public:
    explicit Transcript (UiContext& c) : ctx (c) {}

    void rebuild()
    {
        blocks.clear();
        const auto& entries = ctx.session.transcript();
        if (entries.empty() && ! ctx.session.busy())
        {
            juce::String hello = "Describe a sound, or what to change in this one. Changes are proposed in red and wait for Apply.";
            if (ctx.session.providerProblem().isNotEmpty())
                hello << "\n\n" << ctx.session.providerProblem();
            add (new MessageBlock (ctx, { EditorSession::Entry::Kind::Note, hello }));
            if (ctx.session.providerProblem().isNotEmpty())
                add (new ActionBlock (ctx, "No API key yet.", "Settings", [this] { if (ctx.openSettings) ctx.openSettings(); }, false, false));
        }
        for (const auto& e : entries)
            add (new MessageBlock (ctx, e));
        using Stage = EditorSession::Stage;
        if (ctx.session.busy())
            add (new BusyBlock (ctx));
        else if (ctx.session.stage() == Stage::Proposed && ctx.session.pending().has_value())
        {
            auto* box = new ProposalBox (ctx);
            box->onLayoutChanged = [this] { layout(); };
            add (box);
        }
        else if (ctx.session.stage() == Stage::Applied)
            add (new AppliedBlock (ctx));
        else if (ctx.session.stage() == Stage::Reverted)
            add (new ActionBlock (ctx, "Patch is as it was.", ctx.session.lastProposal() != nullptr ? "Show proposal" : "",
                                  [this] { ctx.session.showProposalAgain(); }, true, false));
        if (ctx.session.busy())
            startTimer (400);
        else
            stopTimer();
        layout();
    }

    void layout()
    {
        const int w = juce::jmax (100, width - 2 * kPadX);
        int y = 16;
        for (auto* b : blocks)
        {
            const int h = b->heightFor (w);
            b->setBounds (kPadX, y, w, h);
            y += h + 14;
        }
        setSize (width, y + 2);
    }

    void setWidth (int w)
    {
        width = w;
        layout();
    }

private:
    void add (Block* b)
    {
        blocks.add (b);
        addAndMakeVisible (b);
    }
    void timerCallback() override
    {
        for (auto* b : blocks)
            if (dynamic_cast<BusyBlock*> (b) != nullptr)
                b->repaint();
    }

    UiContext& ctx;
    juce::OwnedArray<Block> blocks;
    int width = 400;
};

//==============================================================================
ChatPanel::ChatPanel (UiContext& c) : ctx (c), sendButton (c, IconButton::Icon::Send, false, true)
{
    transcript = std::make_unique<Transcript> (ctx);
    viewport.setViewedComponent (transcript.get(), false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    addAndMakeVisible (viewport);

    for (auto* text : { "darker", "more movement", "wider", "shorter attack" })
    {
        auto* b = refine.add (makeButton (text).release());
        b->getProperties().set ("text2", true);
        b->onClick = [this, t = juce::String (text)] { send (t); };
        addAndMakeVisible (b);
    }

    input.setFont (fonts::barlow (15.0f));
    input.setIndents (0, 2);
    input.setBorder ({});
    input.setTextToShowWhenEmpty ("darker, more movement in the filter", ctx.theme().faint);
    input.onReturnKey = [this] { send (input.getText()); };
    input.setDescription ("Describe a sound, or what to change");
    addAndMakeVisible (input);

    // Reference audio (phase 4): a WAV the model listens to and matches. Loaded, the button shows
    // the clip's name and opens a menu to replace or clear it.
    reference = makeButton ("Reference audio", false, 12.0f);
    reference->getProperties().set ("text2", true);
    reference->getProperties().set ("waveIcon", true);
    reference->onClick = [this] { referenceClicked(); };
    addAndMakeVisible (*reference);

    startFrom = makeButton ("Start from current patch", false, 12.0f);
    startFrom->getProperties().set ("noBorder", true);
    startFrom->getProperties().set ("text2", true);
    startFrom->setTooltip ("Click to start the next request from Init instead");
    startFrom->onClick = [this]
    {
        fromCurrent = ! fromCurrent;
        startFrom->setButtonText (fromCurrent ? "Start from current patch" : "Start from Init");
        startFrom->setTooltip (fromCurrent ? "Click to start the next request from Init instead"
                                           : "Click to start from the current patch instead");
    };
    addAndMakeVisible (*startFrom);

    sendButton.setTooltip ("Send");
    sendButton.onClick = [this]
    {
        if (ctx.session.busy())
            ctx.session.cancel();
        else
            send (input.getText());
    };
    addAndMakeVisible (sendButton);
    update();
}

ChatPanel::~ChatPanel() = default;

void ChatPanel::send (const juce::String& text)
{
    if (text.trim().isEmpty() || ctx.session.busy())
        return;
    if (ctx.session.send (text, fromCurrent))
    {
        input.clear();
        if (! fromCurrent)
            startFrom->triggerClick();  // back to the default for the next request
    }
}

void ChatPanel::referenceClicked()
{
    if (! ctx.session.hasReference())
    {
        chooseReference();
        return;
    }
    juce::PopupMenu m;
    m.addSectionHeader ("Reference: " + ctx.session.referenceName());
    m.addItem (1, "Choose another clip...");
    m.addItem (2, "Clear reference");
    juce::Component::SafePointer<ChatPanel> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (reference.get()), [safe] (int r)
    {
        if (safe == nullptr || safe->ctx.session.busy())
            return;
        if (r == 1)
            safe->chooseReference();
        else if (r == 2)
            safe->ctx.session.clearReferenceAudio();
    });
}

void ChatPanel::chooseReference()
{
    chooser = std::make_unique<juce::FileChooser> ("Reference audio: a clip for the AI to match (.wav)", juce::File(), "*.wav");
    juce::Component::SafePointer<ChatPanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe] (const juce::FileChooser& fc)
                          {
                              const auto f = fc.getResult();
                              if (safe == nullptr || f == juce::File())
                                  return;
                              juce::String error;
                              if (! safe->ctx.session.setReferenceAudio (f, error))
                                  juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Reference not loaded", error);
                          });
}

void ChatPanel::focusInput (const juce::String& text)
{
    if (text.isNotEmpty())
        input.setText (text, false);
    input.grabKeyboardFocus();
    input.moveCaretToEnd();
}

void ChatPanel::resized()
{
    auto r = getLocalBounds().withTrimmedLeft (1);
    headerArea = r.removeFromTop (44);
    const float pw = textWidth (fonts::barlow (12.0f), ctx.session.providerLabel());
    providerArea = { headerArea.getRight() - kPadX - (int) pw - 2, headerArea.getY(), (int) pw + 2, headerArea.getHeight() };

    inputArea = r.removeFromBottom (12 + 14 + 8 + 22 + 8 + 30 + 14);
    auto in = inputArea.reduced (kPadX, 0).withTrimmedTop (12).withTrimmedBottom (14);
    inputLabel = in.removeFromTop (14);
    in.removeFromTop (8);
    input.setBounds (in.removeFromTop (22));
    in.removeFromTop (8);
    auto row = in.removeFromTop (30);
    reference->setBounds (row.removeFromLeft (128));
    row.removeFromLeft (12);
    sendButton.setBounds (row.removeFromRight (36));
    startFrom->setBounds (row.removeFromLeft ((int) textWidth (fonts::barlow (12.0f), "Start from current patch") + 4));

    auto refineRow = r.removeFromBottom (38).reduced (kPadX, 0).withTrimmedBottom (10);
    int x = refineRow.getX();
    for (auto* b : refine)
    {
        const int w = (int) textWidth (fonts::barlow (13.0f), b->getButtonText()) + 20;
        b->setBounds (x, refineRow.getY(), w, 28);
        x += w + 6;
    }
    r.removeFromTop (1);
    viewport.setBounds (r);
    transcript->setWidth (r.getWidth() - 8);
}

void ChatPanel::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    g.setColour (t.ink);
    g.fillRect (0, 0, 1, getHeight());
    g.fillRect (inputArea.getX(), inputArea.getY(), inputArea.getWidth(), 1);
    g.setColour (t.rule);
    g.fillRect (headerArea.getX(), headerArea.getBottom(), headerArea.getWidth(), 1);
    drawSectionLabel (g, t, "Sound designer", headerArea.withTrimmedLeft (kPadX).toFloat());
    g.setFont (fonts::barlow (12.0f));
    g.setColour (t.muted);
    g.drawText (ctx.session.providerLabel(), providerArea, juce::Justification::centredLeft, false);
    g.setColour (t.rule);
    g.fillRect (providerArea.getX(), providerArea.getCentreY() + 8, providerArea.getWidth(), 1);
    g.setColour (t.muted);
    g.setFont (fonts::barlow (11.0f));
    g.drawText ("Describe a sound, or what to change", inputLabel, juce::Justification::centredLeft, false);
}

void ChatPanel::mouseUp (const juce::MouseEvent& e)
{
    if (providerArea.expanded (6, 0).contains (e.getPosition()))
        showProviderMenu();
}

void ChatPanel::showProviderMenu()
{
    juce::PopupMenu m;
    const auto kind = ctx.session.settings().provider.kind;
    m.addItem (1, "Claude", true, kind == "claude");
    m.addItem (2, "Offline mock (no key, keyword rules)", true, kind == "mock");
    m.addSeparator();
    m.addItem (3, "Settings...");
    juce::Component::SafePointer<ChatPanel> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (providerArea)), [safe] (int r)
    {
        if (safe == nullptr || r == 0)
            return;
        auto& s = safe->ctx.session;
        if (r == 3)
        {
            if (safe->ctx.openSettings)
                safe->ctx.openSettings();
            return;
        }
        if (s.busy())
            return;
        s.settings().provider.kind = r == 2 ? "mock" : "claude";
        s.saveSettings();
        safe->resized();
        safe->repaint();
    });
}

void ChatPanel::update()
{
    input.setTextToShowWhenEmpty ("darker, more movement in the filter", ctx.theme().faint);
    input.applyColourToAllText (ctx.theme().ink);
    const bool busy = ctx.session.busy();
    sendButton.setIcon (busy ? IconButton::Icon::Stop : IconButton::Icon::Send);
    sendButton.setTooltip (busy ? "Stop the request" : "Send");
    for (auto* b : refine)
        b->setEnabled (! busy);
    reference->setEnabled (! busy);
    const bool hasRef = ctx.session.hasReference();
    const auto refText = hasRef ? ctx.session.referenceName() : juce::String ("Reference audio");
    if (reference->getButtonText() != refText)
        reference->setButtonText (refText);
    reference->getProperties().set ("text2", ! hasRef);
    reference->setTooltip (hasRef ? "Requests listen and match this clip. Click to replace or clear it."
                                  : "Pick a .wav for Claude to match: it listens to its proposal and closes the gaps");

    juce::String sig;
    sig << (int) ctx.session.transcript().size() << "|" << (int) ctx.session.stage() << "|" << (busy ? 1 : 0) << "|"
        << (ctx.session.pending().has_value() ? (int) ctx.session.pending()->changes.size() : -1) << "|" << (ctx.session.isB() ? 1 : 0) << "|"
        << ctx.session.providerProblem() << "|" << ctx.session.providerLabel() << "|" << (ctx.session.isDark() ? 1 : 0) << "|"
        << ctx.session.listenRound();
    if (sig != signature)
    {
        const bool grew = ! signature.isEmpty();
        signature = sig;
        transcript->rebuild();
        if (grew)
            viewport.setViewPosition (0, juce::jmax (0, transcript->getHeight() - viewport.getHeight()));
        resized();
    }
    repaint();
}

} // namespace autosynth::ui
