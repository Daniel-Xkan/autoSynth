#include "ui/Header.h"

#include "plugin/PluginProcessor.h"
#include "ui/Fonts.h"
#include "ui/Format.h"
#include "ui/LookAndFeel.h"

namespace autosynth::ui
{

//==============================================================================
// Voice settings pop-over (from "Voices" / "Glide" in the header): voice mode, polyphony,
// priority and the glide settings, as the same cells as the main page; below them the tuning
// (an underlined menu: equal temperament, the built-in tunings, load .scl / .tun / .kbm).
class VoiceSettings final : public juce::Component, private juce::Timer
{
public:
    VoiceSettings (UiContext& c, std::function<void (bool kbm)> loadFile) : ctx (c), loadTuningFile (std::move (loadFile))
    {
        const std::pair<const char*, const char*> labels[] = { { "voice_mode", "Mode" },         { "polyphony", "Voices" },
                                                               { "voice_priority", "Priority" }, { "glide_time", "Glide" },
                                                               { "glide_slope", "Slope" },       { "glide_octave_scale", "Per oct" },
                                                               { "glide_always", "Always" } };
        for (int p : buildMainLayout (ctx.specs).voiceSettings)
        {
            Slot slot;
            slot.param = p;
            slot.kind = kindFor (ctx.specs[(size_t) p]);
            slot.label = shortLabel (ctx.specs[(size_t) p]);
            for (const auto& [id, label] : labels)
                if (ctx.specs[(size_t) p].id == id)
                    slot.label = label;
            addAndMakeVisible (cells.add (new SlotCell (ctx, slot)));
        }
        setSize (2 * kPad + juce::jmax (1, cells.size()) * Knob::cellWidth, kPad + 14 + 10 + Knob::cellHeight + kTuningRow + kPad);
        startTimerHz (15);
    }

    static juce::String tuningText (const TuningData& t) { return t.isStandard() ? juce::String ("Equal temperament (12-TET)") : t.name; }

    juce::Rectangle<int> tuningArea() const
    {
        const auto f = fonts::barlow (13.0f);
        const int y = kPad + 24 + Knob::cellHeight + 14;
        return { kPad + 72, y, (int) std::ceil (textWidth (f, tuningText (ctx.proc.getTuning()))) + 2, 18 };
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (! tuningArea().contains (e.getPosition()))
            return;
        juce::PopupMenu m;
        const auto& now = ctx.proc.getTuning();
        m.addItem (1, "Equal temperament (12-TET)", true, now.isStandard());
        m.addSeparator();
        const auto& builtIns = tuning::builtIns();
        for (size_t i = 0; i < builtIns.size(); ++i)
            m.addItem (100 + (int) i, builtIns[i].name, true, now.name == builtIns[i].name && now.scl == builtIns[i].scl);
        m.addSeparator();
        m.addItem (2, "Load .scl or .tun file...");
        m.addItem (3, "Load .kbm keyboard mapping...", now.scl.isNotEmpty());
        juce::Component::SafePointer<VoiceSettings> safe (this);
        auto& proc = ctx.proc;
        auto load = loadTuningFile;
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withTargetScreenArea (localAreaToGlobal (tuningArea())),
                         [safe, &proc, load] (int r)
                         {
                             if (r == 1)
                                 proc.setTuning ({});
                             else if (r >= 100 && r - 100 < (int) tuning::builtIns().size())
                             {
                                 const auto& b = tuning::builtIns()[(size_t) (r - 100)];
                                 proc.setTuning ({ b.name, b.scl, {}, {} });
                             }
                             else if ((r == 2 || r == 3) && load)
                                 load (r == 3);
                             if (safe != nullptr)
                                 safe->repaint();
                         });
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        setMouseCursor (tuningArea().contains (e.getPosition()) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }

    void resized() override
    {
        for (int i = 0; i < cells.size(); ++i)
            cells[i]->setBounds (kPad + i * Knob::cellWidth, kPad + 24, Knob::cellWidth, Knob::cellHeight);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (ctx.theme().paper);
        g.setColour (ctx.theme().ink);
        g.drawRect (getLocalBounds(), 1);
        drawSectionLabel (g, ctx.theme(), "VOICES AND GLIDE", juce::Rectangle<float> ((float) kPad, (float) kPad, 200.0f, 14.0f));

        // Tuning row: a rule, the label and the underlined tuning name.
        const auto& t = ctx.theme();
        const int ruleY = kPad + 24 + Knob::cellHeight + 4;
        g.setColour (t.rule);
        g.fillRect (kPad, ruleY, getWidth() - 2 * kPad, 1);
        const auto area = tuningArea();
        drawSectionLabel (g, t, "TUNING", juce::Rectangle<float> ((float) kPad, (float) area.getY() + 2.0f, 70.0f, 14.0f));
        const auto f = fonts::barlow (13.0f);
        const auto text = tuningText (ctx.proc.getTuning());
        g.setFont (f);
        g.setColour (t.ink);
        g.drawText (text, area, juce::Justification::centredLeft, false);
        g.fillRect ((float) area.getX(), (float) area.getBottom() - 1.0f, textWidth (f, text), 1.0f);
        g.setColour (t.muted);
        g.drawText (".scl + .kbm or .tun; saved in the preset", area.getRight() + 12, area.getY(), getWidth() - kPad - area.getRight() - 12,
                    area.getHeight(), juce::Justification::centredRight, true);
    }

private:
    void timerCallback() override
    {
        for (auto* c : cells)
            c->update();
    }

    static constexpr int kPad = 16, kTuningRow = 40;
    UiContext& ctx;
    std::function<void (bool kbm)> loadTuningFile;
    juce::OwnedArray<SlotCell> cells;
};


//==============================================================================
IconButton::IconButton (UiContext& c, Icon i, bool b, bool p) : juce::Button ({}), ctx (c), icon (i), bordered (b), primary (p)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void IconButton::drawIcon (juce::Graphics& g, Icon icon, juce::Rectangle<float> box, juce::Colour c, float stroke)
{
    const float s = box.getWidth() / 24.0f;
    auto P = [&] (float x, float y) { return juce::Point<float> (box.getX() + x * s, box.getY() + y * s); };
    juce::Path p;
    switch (icon)
    {
        case Icon::Prev:
            p.startNewSubPath (P (15, 5));
            p.lineTo (P (8, 12));
            p.lineTo (P (15, 19));
            break;
        case Icon::Next:
            p.startNewSubPath (P (9, 5));
            p.lineTo (P (16, 12));
            p.lineTo (P (9, 19));
            break;
        case Icon::Undo:
            p.startNewSubPath (P (9, 14));
            p.lineTo (P (4, 9));
            p.lineTo (P (9, 4));
            p.startNewSubPath (P (4, 9));
            p.lineTo (P (14, 9));
            p.addCentredArc (box.getX() + 14 * s, box.getY() + 15 * s, 6 * s, 6 * s, 0.0f, 0.0f, juce::MathConstants<float>::pi);
            p.lineTo (P (11, 21));
            break;
        case Icon::Redo:
            p.startNewSubPath (P (15, 14));
            p.lineTo (P (20, 9));
            p.lineTo (P (15, 4));
            p.startNewSubPath (P (20, 9));
            p.lineTo (P (10, 9));
            p.addCentredArc (box.getX() + 10 * s, box.getY() + 15 * s, 6 * s, 6 * s, 0.0f, 0.0f, -juce::MathConstants<float>::pi);
            p.lineTo (P (13, 21));
            break;
        case Icon::Send:
            p.startNewSubPath (P (5, 12));
            p.lineTo (P (19, 12));
            p.startNewSubPath (P (13, 6));
            p.lineTo (P (19, 12));
            p.lineTo (P (13, 18));
            break;
        case Icon::Stop:
            g.setColour (c);
            g.fillRect (juce::Rectangle<float> (P (7, 7), P (17, 17)));
            return;
        case Icon::Wave:
            for (auto [x, y0, y1] : { std::tuple { 3.0f, 11.0f, 13.0f }, std::tuple { 7.0f, 8.0f, 16.0f }, std::tuple { 11.0f, 5.0f, 19.0f },
                                      std::tuple { 15.0f, 9.0f, 15.0f }, std::tuple { 19.0f, 11.0f, 13.0f } })
            {
                p.startNewSubPath (P (x, y0));
                p.lineTo (P (x, y1));
            }
            break;
    }
    g.setColour (c);
    g.strokePath (p, juce::PathStrokeType (stroke * s));
}

void IconButton::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto& t = ctx.theme();
    const float alpha = isEnabled() ? 1.0f : 0.35f;
    auto r = getLocalBounds().toFloat();
    if (primary)
    {
        g.setColour (t.ink.withMultipliedAlpha (alpha));
        g.fillRect (r);
    }
    else
    {
        if ((highlighted || down) && isEnabled())
        {
            g.setColour (t.fill);
            g.fillRect (r);
        }
        if (bordered)
        {
            g.setColour (t.rule.withMultipliedAlpha (alpha));
            g.drawRect (r, 1.0f);
        }
    }
    drawIcon (g, icon, juce::Rectangle<float> (14.0f, 14.0f).withCentre (r.getCentre()), (primary ? t.paper : t.ink).withMultipliedAlpha (alpha),
              primary ? 2.0f : 1.5f);
}

//==============================================================================
// Master level: a hairline with a 3 px ink bar, dragged horizontally.
struct Header::MasterBar final : public juce::Component, public juce::SettableTooltipClient
{
    MasterBar (UiContext& c, int p) : ctx (c), index (p)
    {
        if (index >= 0)
        {
            attachment = std::make_unique<juce::ParameterAttachment> (*ctx.param (index), [this] (float) { repaint(); }, nullptr);
            attachment->sendInitialUpdate();
            setTooltip (juce::String (ctx.specs[(size_t) index].description));
        }
        setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
    }
    void paint (juce::Graphics& g) override
    {
        if (index < 0)
            return;
        const auto& t = ctx.theme();
        const float y = std::round ((float) getHeight() * 0.5f);
        g.setColour (t.rule);
        g.fillRect (0.0f, y, (float) getWidth(), 1.0f);
        const auto& s = ctx.specs[(size_t) index];
        const bool pend = ctx.view.hasPending (index);
        const float v = juce::jlimit (0.0f, 1.0f, s.toNormalised (ctx.view.shown (index)));
        g.setColour (pend ? t.red : t.ink);
        g.fillRect (0.0f, y - 1.0f, v * (float) getWidth(), 3.0f);
    }
    void set (const juce::MouseEvent& e)
    {
        if (index < 0)
            return;
        const auto& s = ctx.specs[(size_t) index];
        attachment->setValueAsPartOfGesture (s.fromNormalised (juce::jlimit (0.0f, 1.0f, e.position.x / (float) getWidth())));
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (index < 0)
            return;
        if (e.getNumberOfClicks() > 1)
        {
            attachment->setValueAsCompleteGesture (ctx.specs[(size_t) index].defaultValue);
            return;
        }
        attachment->beginGesture();
        set (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override { set (e); }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (index >= 0)
            attachment->endGesture();
    }

    UiContext& ctx;
    int index;
    std::unique_ptr<juce::ParameterAttachment> attachment;
};

//==============================================================================
Header::Header (UiContext& c)
    : ctx (c), prev (c, IconButton::Icon::Prev, false), next (c, IconButton::Icon::Next, false), undo (c, IconButton::Icon::Undo, true),
      redo (c, IconButton::Icon::Redo, true)
{
    save = makeButton ("Save");
    save->getProperties().set ("inkBorder", true);
    theme = makeButton ("Dark", false, 12.0f);
    keys = makeButton ("Keys", false, 12.0f);
    keys->setClickingTogglesState (true);
    a = makeButton ("A");
    b = makeButton ("B");
    for (auto* x : { a.get(), b.get() })
    {
        x->getProperties().set ("noBorder", true);
        x->getProperties().set ("fontPx", 13.0);
        x->setClickingTogglesState (true);
    }
    for (juce::Component* x : { (juce::Component*) &prev, (juce::Component*) &next, (juce::Component*) &undo, (juce::Component*) &redo,
                                (juce::Component*) save.get(), (juce::Component*) theme.get(), (juce::Component*) keys.get(), (juce::Component*) a.get(), (juce::Component*) b.get() })
        addAndMakeVisible (x);
    prev.setTooltip ("Previous preset");
    next.setTooltip ("Next preset");
    undo.setTooltip ("Undo the last applied AI change");
    redo.setTooltip ("Redo");
    theme->setTooltip ("Switch light or dark");
    keys->setTooltip ("Show or hide the on-screen keyboard (play with A to K, Z and X shift the octave)");

    prev.onClick = [this] { ctx.session.stepPreset (-1); };
    next.onClick = [this] { ctx.session.stepPreset (1); };
    undo.onClick = [this] { ctx.session.undo(); };
    redo.onClick = [this] { ctx.session.redo(); };
    save->onClick = [this] { if (onSave) onSave(); };
    a->onClick = [this] { ctx.session.selectAB (false); update(); };
    b->onClick = [this] { ctx.session.selectAB (true); update(); };
    keys->onClick = [this]
    {
        if (ctx.toggleKeys)
            ctx.toggleKeys();
        update();
    };
    theme->onClick = [this]
    {
        ctx.session.setDark (! ctx.session.isDark());
        if (ctx.onThemeChanged)
            ctx.onThemeChanged();
    };

    const auto layout = buildMainLayout();
    master = std::make_unique<MasterBar> (ctx, layout.masterVolume);
    addAndMakeVisible (*master);
    // Oversampling (engine upgrades) sits with the voice readouts when the parameter exists.
    if (const int os = findParamIndex ("oversampling"); os >= 0 && ctx.specs[(size_t) os].type == ParamType::Choice)
    {
        oversampling = std::make_unique<MenuLabel> (ctx, os, 12.0f, juce::Justification::centredLeft);
        addAndMakeVisible (*oversampling);
    }
    update();
}

Header::~Header() = default;

void Header::resized()
{
    const int h = getHeight() - 1;
    separators.clear();
    nameCell = { 0, 0, 160, h };
    int x = 160;
    separators.push_back (x);
    x += 12;
    prev.setBounds (x, (h - 32) / 2, 32, 32);
    x += 36;
    presetArea = { x, 0, 212, h };  // 260 in the mockup; 48 px went to the Keys button
    x += 216;
    next.setBounds (x, (h - 32) / 2, 32, 32);
    x += 32 + 12;
    separators.push_back (x);
    x += 16;
    save->setBounds (x, (h - 30) / 2, 58, 30);
    x += 66;
    undo.setBounds (x, (h - 30) / 2, 32, 30);
    x += 40;
    redo.setBounds (x, (h - 30) / 2, 32, 30);
    x += 32 + 16;
    separators.push_back (x);
    x += 16;
    compareLabel = { x, 0, 52, h };
    x += 52 + 10;
    a->setBounds (x + 1, (h - 28) / 2, 34, 28);
    b->setBounds (x + 36, (h - 28) / 2, 34, 28);
    x += 71 + 16;
    separators.push_back (x);
    const int themeCellX = x;

    int r = getWidth();
    const auto small = fonts::barlow (12.0f);
    masterValue = { r - 20 - 46, 0, 46, h };
    master->setBounds (masterValue.getX() - 10 - 96, (h - 9) / 2, 96, 9);
    masterLabel = { master->getX() - 10 - 40, 0, 40, h };
    r = masterLabel.getX() - 20;
    separators.push_back (r);

    // Voices, glide, CPU (and oversampling when the parameter exists), each as wide as its
    // longest reading. Gaps shrink from the mockup's 20 px when oversampling needs the room.
    statWidths = { (int) textWidth (small, "Voices 32") + 2, (int) textWidth (small, "Glide 999 ms") + 2,
                   (int) textWidth (small, "CPU 100%") + 2 };
    const int osW = oversampling ? (int) oversampling->idealWidth() + 4 : 0;
    statGap = oversampling ? 16 : 20;
    int statsW = statGap;
    for (int w : statWidths)
        statsW += w + statGap;
    if (oversampling)
        statsW += osW + statGap;
    statsArea = { r - statsW, 0, statsW, h };
    if (oversampling)
        oversampling->setBounds (statsArea.getRight() - statGap - osW, (h - 22) / 2, osW, 22);
    r = statsArea.getX();
    separators.push_back (r);
    // Keys and Dark/Light share the cell between Compare and the readouts.
    const int tw = (int) textWidth (small, "Light") + 22;
    const int kw = (int) textWidth (small, "Keys") + 22;
    const int pad = juce::jmax (8, juce::jmin (16, (r - themeCellX - tw - kw - 6) / 2));
    keys->setBounds (themeCellX + pad, (h - 30) / 2, kw, 30);
    theme->setBounds (keys->getRight() + 6, (h - 30) / 2, tw, 30);
}

void Header::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    g.setColour (t.ink);
    g.fillRect (0, getHeight() - 1, getWidth(), 1);
    g.setColour (t.rule);
    for (int x : separators)
        g.fillRect (x, 0, 1, getHeight() - 1);

    g.setColour (t.ink);
    g.setFont (fonts::barlow (17.0f, fonts::Weight::SemiBold));
    g.drawText ("autoSynth", nameCell.withTrimmedLeft (20), juce::Justification::centredLeft, false);

    const auto nameFont = fonts::barlow (15.0f, fonts::Weight::Medium);
    const auto name = ctx.proc.presetName;
    const float nw = juce::jmin ((float) presetArea.getWidth() - 90.0f, textWidth (nameFont, name));
    g.setFont (nameFont);
    g.drawText (name, juce::Rectangle<float> ((float) presetArea.getX(), 0.0f, nw + 2.0f, (float) presetArea.getHeight()),
                juce::Justification::centredLeft, true);
    g.setFont (fonts::barlow (12.0f));
    g.setColour (ctx.session.editedNotSaved() ? t.red : t.muted);
    g.drawText (ctx.session.presetSourceText(),
                juce::Rectangle<float> ((float) presetArea.getX() + nw + 10.0f, 2.0f, 120.0f, (float) presetArea.getHeight()),
                juce::Justification::centredLeft, false);

    g.setColour (t.muted);
    g.drawText ("Compare", compareLabel, juce::Justification::centredLeft, false);
    const auto box = a->getBounds().getUnion (b->getBounds()).expanded (1).toFloat();
    const float abAlpha = ctx.session.hasAB() ? 1.0f : 0.35f;
    g.setColour (t.ink.withMultipliedAlpha (abAlpha));
    g.drawRect (box, 1.0f);
    g.fillRect ((float) b->getX() - 1.0f, box.getY(), 1.0f, box.getHeight());

    // Voices, glide, CPU.
    g.setColour (t.muted);
    auto st = statsArea.withTrimmedLeft (statGap);
    juce::String voices = "Voices", glide = "Glide";
    if (const int p = findParamIndex ("polyphony"); p >= 0)
        voices << " " << formatValue (ctx.specs[(size_t) p], ctx.view.value (p));
    if (const int p = findParamIndex ("glide_time"); p >= 0)
        glide << " " << formatValue (ctx.specs[(size_t) p], ctx.view.value (p));
    const juce::String cpu = "CPU " + juce::String (juce::roundToInt (ctx.proc.getCpuLoad() * 100.0f)) + "%";
    for (auto [text, w] : { std::pair { voices, statWidths[0] }, std::pair { glide, statWidths[1] }, std::pair { cpu, statWidths[2] } })
    {
        g.drawText (text, st.removeFromLeft (w), juce::Justification::centredLeft, false);
        st.removeFromLeft (statGap);
    }

    g.drawText ("Master", masterLabel, juce::Justification::centredLeft, false);
    if (const int p = findParamIndex ("master_volume"); p >= 0)
    {
        g.setColour (ctx.view.hasPending (p) ? t.red : t.ink);
        g.drawText (formatValue (ctx.specs[(size_t) p], ctx.view.shown (p)), masterValue, juce::Justification::centredLeft, false);
    }
}

juce::Rectangle<int> Header::voiceArea() const
{
    // "Voices N" and "Glide X" (not the CPU reading).
    return statsArea.withTrimmedLeft (statGap).withWidth (statWidths[0] + statGap + statWidths[1]);
}

std::unique_ptr<juce::Component> Header::makeVoiceSettings()
{
    return std::make_unique<VoiceSettings> (ctx, [this] (bool kbm)
    {
        tuningChooser = std::make_unique<juce::FileChooser> (kbm ? "Load a keyboard mapping (.kbm)" : "Load a tuning (.scl or .tun)", juce::File(),
                                                             kbm ? "*.kbm" : "*.scl;*.tun");
        tuningChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                    [this] (const juce::FileChooser& fc)
                                    {
                                        if (fc.getResult() == juce::File())
                                            return;
                                        juce::String error;
                                        if (! ctx.proc.loadTuningFile (fc.getResult(), error))
                                            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Tuning not loaded", error);
                                    });
    });
}

juce::CallOutBox* Header::openVoiceSettings()
{
    auto* top = getTopLevelComponent();
    if (top == nullptr)
        return nullptr;
    auto& box = juce::CallOutBox::launchAsynchronously (makeVoiceSettings(), top->getLocalArea (this, voiceArea()), top);
    box.setArrowSize (0.0f);
    return &box;
}

void Header::mouseUp (const juce::MouseEvent& e)
{
    if (presetArea.contains (e.getPosition()) && ctx.openPresets)
        ctx.openPresets();
    else if (voiceArea().contains (e.getPosition()))
        openVoiceSettings();
}

void Header::mouseMove (const juce::MouseEvent& e)
{
    const bool overPreset = presetArea.contains (e.getPosition());
    const bool overVoices = voiceArea().contains (e.getPosition());
    setMouseCursor (overPreset || overVoices ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    setTooltip (overPreset ? "Open the preset browser" : (overVoices ? "Voice mode, priority, glide and tuning" : ""));
}

void Header::update()
{
    undo.setEnabled (ctx.session.canUndo());
    redo.setEnabled (ctx.session.canRedo());
    const bool ab = ctx.session.hasAB();
    a->setEnabled (ab);
    b->setEnabled (ab);
    a->setToggleState (ab && ! ctx.session.isB(), juce::dontSendNotification);
    b->setToggleState (ab && ctx.session.isB(), juce::dontSendNotification);
    theme->setButtonText (ctx.session.isDark() ? "Light" : "Dark");
    keys->setToggleState (ctx.proc.isKeyboardShown(), juce::dontSendNotification);
    master->repaint();
    if (oversampling)
        oversampling->repaint();
    repaint();
}

} // namespace autosynth::ui
