#include "ui/lfo/LfoEditor.h"

#include "plugin/PluginProcessor.h"
#include "ui/Fonts.h"
#include "ui/Format.h"
#include "ui/LookAndFeel.h"
#include "ui/ParamLayout.h"

namespace autosynth::ui
{
namespace
{
const char* kBackIcon = "M15 5l-7 7 7 7";
const char* kUndoIcon = "M9 14L4 9l5-5 M4 9h10a6 6 0 010 12h-3";
const char* kRedoIcon = "M15 14l5-5-5-5 M20 9H10a6 6 0 000 12h3";

void strokeIcon (juce::Graphics& g, const char* svg, juce::Rectangle<float> box, float units, float stroke)
{
    auto p = juce::Drawable::parseSVGPath (svg);
    const float k = box.getWidth() / units;
    g.strokePath (p, juce::PathStrokeType (stroke, juce::PathStrokeType::mitered, juce::PathStrokeType::butt),
                  juce::AffineTransform::scale (k).translated (box.getX(), box.getY()));
}

int buttonWidth (const juce::String& text, float px, int pad, bool semibold = false)
{
    return (int) std::ceil (textWidth (fonts::barlow (px, semibold ? fonts::Weight::SemiBold : fonts::Weight::Regular), text)) + 2 * pad + 2;
}

class IconButton final : public juce::TextButton
{
public:
    IconButton (const char* svg, const juce::String& label) : icon (svg)
    {
        setTitle (label);
        setTooltip (label);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        getLookAndFeel().drawButtonBackground (g, *this, {}, over, down);
        auto* lnf = dynamic_cast<LookAndFeel*> (&getLookAndFeel());
        const auto& t = lnf != nullptr ? lnf->theme() : Theme::light();
        g.setColour (t.ink.withMultipliedAlpha (isEnabled() ? 1.0f : 0.35f));
        strokeIcon (g, icon, getLocalBounds().toFloat().withSizeKeepingCentre (14.0f, 14.0f), 24.0f, 1.5f * 14.0f / 24.0f);
    }

private:
    const char* icon;
};

constexpr int kSamples = 1024;  // what the canvas draws and strokes write (the curve is what plays)

std::vector<float> renderSamples (const draw::Curve& c)
{
    std::vector<float> s ((size_t) kSamples);
    c.render (s);
    return s;
}
} // namespace

// "Hold to play C3": a note while the button is held.
class LfoEditor::HoldButton final : public juce::TextButton
{
public:
    explicit HoldButton (AutoSynthProcessor& p) : juce::TextButton ("Hold to play C3"), proc (p)
    {
        getProperties().set ("inkBorder", true);
        getProperties().set ("fontPx", 13.0);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }
    ~HoldButton() override { release(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        juce::TextButton::mouseDown (e);
        if (! held)
            proc.pushUiMidi (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100));
        held = true;
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        juce::TextButton::mouseUp (e);
        release();
    }
    void release()
    {
        if (held)
            proc.pushUiMidi (juce::MidiMessage::noteOff (1, 48));
        held = false;
    }

private:
    AutoSynthProcessor& proc;
    bool held = false;
};

//==============================================================================
LfoEditor::LfoEditor (UiContext& c, int index) : ctx (c), lfoIndex (juce::jlimit (0, kNumLfos - 1, index))
{
    themeFn = [this]() -> const Theme& { return ctx.theme(); };
    shapeParam = findParamIndex ("lfo" + std::to_string (lfoIndex + 1) + "_shape");
    originalOption = shapeParam >= 0 ? ctx.proc.getParameterValue (juce::String (ctx.specs[(size_t) shapeParam].id)) : 0.0f;
    original = ctx.proc.getLfoShape (lfoIndex);
    // Start from the drawn shape; if there is none, from the shape the LFO plays now.
    current = original.isValid() ? original : lfo::shapeForOption ((int) std::lround (originalOption));
    if (! original.isValid() && (int) std::lround (originalOption) == dsp::kLfoCustom)
        current = lfo::defaultCustom();

    // Header
    nameEditor.setFont (fonts::barlow (15.0f, fonts::Weight::Medium));
    nameEditor.setText (current.name, false);
    nameEditor.setIndents (0, 0);
    nameEditor.setBorder ({});
    nameEditor.setTitle ("LFO shape, saved inside the preset");
    nameEditor.onTextChange = [this]
    {
        current.name = nameEditor.getText().trim().isNotEmpty() ? nameEditor.getText().trim() : juce::String ("Custom");
        apply();
    };
    nameEditor.onReturnKey = [this] { grabKeyboardFocus(); };
    addAndMakeVisible (nameEditor);

    undoButton = std::make_unique<IconButton> (kUndoIcon, "Undo");
    redoButton = std::make_unique<IconButton> (kRedoIcon, "Redo");
    undoButton->onClick = [this] { undo(); };
    redoButton->onClick = [this] { redo(); };
    addAndMakeVisible (*undoButton);
    addAndMakeVisible (*redoButton);
    themeButton = makeButton ("Dark", false, 12.0f);
    themeButton->onClick = [this] { ctx.session.setDark (! ctx.session.isDark()); };
    cancelButton = makeButton ("Cancel");
    cancelButton->getProperties().set ("inkBorder", true);
    cancelButton->onClick = [this] { cancel(); };
    doneButton = makeButton ("Done", true);
    doneButton->onClick = [this] { done(); };
    for (auto* b : { themeButton.get(), cancelButton.get(), doneButton.get() })
        addAndMakeVisible (b);

    // Draw toolbar and canvas (the same tools as the wavetable editor).
    tools = std::make_unique<Segmented> (themeFn, juce::StringArray { "Freehand", "Line", "Curve" });
    tools->setPadding (12);
    tools->setSelected (2);
    drawCanvas = std::make_unique<DrawCanvas> (themeFn);
    drawCanvas->setSnap ({ 16, 8 });
    drawCanvas->setDefaultGrid (16, 8);
    tools->onChange = [this] (int i)
    {
        tools->setSelected (i);
        drawCanvas->setTool ((DrawCanvas::Tool) i);
        repaint();
    };
    drawCanvas->onStrokeStart = [this] { push(); };
    drawCanvas->onChange = [this] (const std::vector<float>& s)
    {
        // The curve tool edits points directly; freehand and line strokes are fitted with points.
        current.curve = drawCanvas->tool() == DrawCanvas::Tool::Curve ? drawCanvas->curve() : draw::fitCurve (s, 0.01f, 64);
        current.curve = lfo::sanitise (current.curve);
        apply();
    };
    drawCanvas->onStrokeEnd = [this]
    {
        if (drawCanvas->tool() != DrawCanvas::Tool::Curve)
            showCanvasShape();  // show what plays: the fitted points
        update();
    };
    addAndMakeVisible (*tools);
    addAndMakeVisible (*drawCanvas);

    // START FROM: the plain shapes (fitted with points) and the built-in drawn shapes.
    for (int option : { dsp::kLfoSine, dsp::kLfoTriangle, dsp::kLfoSawUp, dsp::kLfoSawDown, dsp::kLfoSquare })
        startOptions.push_back (option);
    for (int k = 0; k < dsp::kLfoNumDrawn; ++k)
        startOptions.push_back (dsp::kLfoFirstDrawn + k);
    for (int option : startOptions)
    {
        auto* b = startButtons.add (makeButton (juce::String (choices::lfoShapes()[(size_t) option])).release());
        b->onClick = [this, option] { startFrom (option); };
        addAndMakeVisible (b);
    }
    // SHAPE: whole-shape operations.
    const char* ops[] = { "Invert", "Reverse", "Mirror", "Straighten" };
    for (int i = 0; i < 4; ++i)
    {
        auto* b = shapeButtons.add (makeButton (ops[i]).release());
        b->onClick = [this, i]
        {
            auto s = current;
            auto& pts = s.curve.points;
            if (i == 0)
                for (auto& p : pts)
                    p.y = -p.y;
            else if (i == 1)
            {
                std::reverse (pts.begin(), pts.end());
                for (auto& p : pts)
                    p.x = 1.0f - p.x;
                std::reverse (s.curve.bends.begin(), s.curve.bends.end());
                for (auto& b2 : s.curve.bends)
                    b2 = -b2;
            }
            else if (i == 2)
            {
                // The first half becomes the whole cycle, played forward then backward.
                draw::Curve m;
                for (const auto& p : pts)
                    m.points.push_back ({ p.x * 0.5f, p.y });
                m.bends = s.curve.bends;
                for (int k = (int) pts.size() - 2; k >= 0; --k)
                {
                    m.points.push_back ({ 1.0f - pts[(size_t) k].x * 0.5f, pts[(size_t) k].y });
                    m.bends.push_back (-s.curve.bends[(size_t) k]);
                }
                s.curve = m;
            }
            else
                std::fill (s.curve.bends.begin(), s.curve.bends.end(), 0.0f);
            s.curve = lfo::sanitise (s.curve);
            setShape (s);
        };
        addAndMakeVisible (b);
    }
    shapeButtons[0]->setTooltip ("Flips the shape upside down");
    shapeButtons[1]->setTooltip ("Plays the shape backwards");
    shapeButtons[2]->setTooltip ("Squeezes the shape into the first half and plays it backwards in the second");
    shapeButtons[3]->setTooltip ("Removes every segment's bend");

    // Right column: the LFO's own settings, as on the main page.
    const auto layout = buildMainLayout (ctx.specs);
    if (lfoIndex < (int) layout.lfos.size())
        for (const auto& slot : layout.lfos[(size_t) lfoIndex].slots)
            if (slot.param != shapeParam)
                addAndMakeVisible (cells.add (new SlotCell (ctx, slot)));
    holdButton = std::make_unique<HoldButton> (ctx.proc);
    addAndMakeVisible (*holdButton);

    showCanvasShape();
    setWantsKeyboardFocus (true);
    setSize (1440, 840);
    update();
    startTimerHz (15);
}

LfoEditor::~LfoEditor()
{
    holdButton->release();
}

//==============================================================================
void LfoEditor::push()
{
    undoStack.push_back (current);
    if (undoStack.size() > 100)
        undoStack.erase (undoStack.begin());
    redoStack.clear();
}

void LfoEditor::apply()
{
    ctx.proc.setLfoShape (lfoIndex, current);
    if (shapeParam >= 0 && (int) std::lround (ctx.proc.getParameterValue (juce::String (ctx.specs[(size_t) shapeParam].id))) != dsp::kLfoCustom)
        ctx.setValue (shapeParam, (float) dsp::kLfoCustom);
    update();
    repaint();
}

void LfoEditor::showCanvasShape()
{
    drawCanvas->setSamples (renderSamples (current.curve));
    drawCanvas->setCurve (current.curve);
}

void LfoEditor::setShape (const LfoShapeData& s, bool undoable)
{
    if (undoable)
        push();
    current = s;
    current.curve = lfo::sanitise (current.curve);
    if (! nameEditor.hasKeyboardFocus (false))
        nameEditor.setText (current.name, false);
    showCanvasShape();
    apply();
}

void LfoEditor::startFrom (int option)
{
    setShape (lfo::shapeForOption (option));
}

bool LfoEditor::undo()
{
    if (undoStack.empty())
        return false;
    redoStack.push_back (current);
    auto s = undoStack.back();
    undoStack.pop_back();
    setShape (s, false);
    return true;
}

bool LfoEditor::redo()
{
    if (redoStack.empty())
        return false;
    undoStack.push_back (current);
    auto s = redoStack.back();
    redoStack.pop_back();
    setShape (s, false);
    return true;
}

void LfoEditor::cancel()
{
    ctx.proc.setLfoShape (lfoIndex, original);
    if (shapeParam >= 0)
        ctx.setValue (shapeParam, originalOption);
    if (ctx.closeOverlay)
        ctx.closeOverlay();
}

void LfoEditor::done()
{
    if (ctx.closeOverlay)
        ctx.closeOverlay();
}

void LfoEditor::update()
{
    undoButton->setEnabled (! undoStack.empty());
    redoButton->setEnabled (! redoStack.empty());
    themeButton->setButtonText (ctx.session.isDark() ? "Light" : "Dark");
    nameEditor.setColour (juce::TextEditor::textColourId, ctx.theme().ink);
    for (auto* c : cells)
        c->update();
}

void LfoEditor::timerCallback()
{
    for (auto* c : cells)
        c->update();
}

bool LfoEditor::keyPressed (const juce::KeyPress& k)
{
    const auto mods = k.getModifiers();
    if ((k.getKeyCode() == 'Z' || k.getKeyCode() == 'z') && mods.isCommandDown())
    {
        if (mods.isShiftDown())
            redo();
        else
            undo();
        return true;
    }
    if (k == juce::KeyPress::escapeKey)
    {
        done();
        return true;
    }
    return false;
}

//==============================================================================
void LfoEditor::resized()
{
    auto r = getLocalBounds();
    auto header = r.removeFromTop (kHeader);
    backArea = header.removeFromLeft (120);
    nameCell = header.removeFromLeft (340);
    nameEditor.setBounds (nameCell.reduced (20, 0).withTrimmedTop (24).withHeight (20));
    {
        auto ur = header.removeFromLeft (32 + 8 + 32 + 32 + 1);
        undoButton->setBounds (ur.getX() + 16, ur.getCentreY() - 15, 32, 30);
        redoButton->setBounds (ur.getX() + 16 + 40, ur.getCentreY() - 15, 32, 30);
    }
    {
        auto cell = header.withTrimmedRight (16);
        const int y = cell.getCentreY() - 15;
        int x = cell.getRight();
        auto place = [&] (juce::TextButton& b, int w)
        {
            x -= w;
            b.setBounds (x, y, w, 30);
            x -= 8;
        };
        place (*doneButton, buttonWidth ("Done", 13.0f, 20, true));
        place (*cancelButton, buttonWidth ("Cancel", 13.0f, 14));
        place (*themeButton, buttonWidth ("Light", 12.0f, 12));
    }

    asideArea = r.removeFromRight (kAside);
    auto main = r;
    shapeRow = main.removeFromBottom (1 + 10 + 30 + 12);
    startRow = main.removeFromBottom (1 + 10 + 30 + 10);
    auto layoutRow = [] (juce::Rectangle<int> row, juce::OwnedArray<juce::TextButton>& buttons)
    {
        auto a = row.withTrimmedTop (11).reduced (20, 0).withHeight (30);
        int x = a.getX() + 96;
        for (auto* b : buttons)
        {
            const int w = buttonWidth (b->getButtonText(), 13.0f, 10);
            b->setBounds (x, a.getY(), w, 30);
            x += w + 6;
        }
    };
    layoutRow (startRow, startButtons);
    layoutRow (shapeRow, shapeButtons);

    auto toolbar = main.removeFromTop (kToolbar).withTrimmedBottom (1).reduced (20, 0);
    const int cy = toolbar.getCentreY();
    tools->setBounds (toolbar.getX(), cy - 15, tools->idealWidth(), 30);
    {
        const auto f13 = fonts::barlow (13.0f);
        int x = tools->getRight() + 18;
        auto take = [&] (const juce::String& text)
        {
            const int w = (int) std::ceil (textWidth (f13, text));
            juce::Rectangle<int> a (x, cy - 10, w, 20);
            x += w + 18;
            return a;
        };
        snapLabel = take ("Snap");
        acrossArea = take ("Across: 32");
        upDownArea = take ("Up/down: 16");
    }
    {
        auto s = main.reduced (20, 0).withTrimmedTop (16).withTrimmedBottom (8);
        canvasFooter = s.removeFromBottom (18);
        drawCanvas->setBounds (s);
    }

    auto a = asideArea.withTrimmedLeft (1);
    asideHeader = a.removeFromTop (40);
    settingsArea = a.removeFromTop (2 * (Knob::cellHeight + 8) + 16);
    {
        auto g = settingsArea.reduced (18, 8);
        const int columns = 4;
        const float colW = (float) g.getWidth() / (float) columns;
        for (int i = 0; i < cells.size(); ++i)
            cells[i]->setBounds ((int) std::round ((float) g.getX() + (float) (i % columns) * colW), g.getY() + (i / columns) * (Knob::cellHeight + 8),
                                 (int) colW, Knob::cellHeight);
    }
    holdArea = a.removeFromTop (12 + 32 + 12);
    holdButton->setBounds (holdArea.getX() + 18, holdArea.getY() + 12, buttonWidth ("Hold to play C3", 13.0f, 14), 32);
    noteArea = a.reduced (18, 14);
}

juce::String LfoEditor::hintText() const
{
    switch (drawCanvas->tool())
    {
        case DrawCanvas::Tool::Freehand: return "Freehand: drag to draw. With snap across, each grid cell is set flat. Hold Shift to ignore snap.";
        case DrawCanvas::Tool::Line:     return "Line tool: drag from where the line starts to where it ends. Hold Shift to ignore snap.";
        case DrawCanvas::Tool::Curve:    break;
    }
    return "Curve tool: drag a square to move a point, double-click to add or remove one, drag the blue handle to bend a segment.";
}

void LfoEditor::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    g.fillAll (t.paper);
    const int w = getWidth(), h = getHeight();

    g.setColour (t.rule);
    g.fillRect (backArea.getRight() - 1, 0, 1, kHeader);
    g.fillRect (nameCell.getRight() - 1, 0, 1, kHeader);
    g.fillRect (redoButton->getRight() + 16, 0, 1, kHeader);
    g.fillRect (themeButton->getX() - 16, 0, 1, kHeader);
    g.setColour (t.ink);
    g.fillRect (0, kHeader - 1, w, 1);
    strokeIcon (g, kBackIcon, juce::Rectangle<float> (18.0f, (float) kHeader * 0.5f - 7.0f, 14.0f, 14.0f), 24.0f, 1.5f * 14.0f / 24.0f);
    g.setFont (fonts::barlow (14.0f));
    g.drawText ("LFO " + juce::String (lfoIndex + 1), 40, 0, 80, kHeader, juce::Justification::centredLeft);
    g.setColour (t.muted);
    g.setFont (fonts::barlow (11.0f));
    g.drawText ("LFO shape, saved inside the preset", nameCell.reduced (20, 0).withTrimmedTop (9).withHeight (14), juce::Justification::centredLeft);

    const int mainW = asideArea.getX();
    g.setColour (t.rule);
    g.fillRect (0, kHeader + kToolbar - 1, mainW, 1);
    g.fillRect (0, startRow.getY(), mainW, 1);
    g.fillRect (0, shapeRow.getY(), mainW, 1);
    g.setColour (t.ink);
    g.fillRect (asideArea.getX(), kHeader, 1, h - kHeader);

    const auto f13 = fonts::barlow (13.0f);
    g.setFont (f13);
    g.setColour (t.muted);
    g.drawText ("Snap", snapLabel, juce::Justification::centredLeft);
    const auto snap = drawCanvas->snap();
    auto underlined = [&] (juce::Rectangle<int> a, const juce::String& s)
    {
        g.setColour (t.ink);
        g.drawText (s, a, juce::Justification::centredLeft);
        g.fillRect ((float) a.getX(), (float) a.getBottom() - 1.0f, textWidth (f13, s), 1.0f);
    };
    underlined (acrossArea, "Across: " + (snap.across > 0 ? juce::String (snap.across) : juce::String ("off")));
    underlined (upDownArea, "Up/down: " + (snap.upDown > 0 ? juce::String (snap.upDown) : juce::String ("off")));
    {
        auto right = juce::Rectangle<int> (upDownArea.getRight() + 18, upDownArea.getY(), mainW - 20 - upDownArea.getRight() - 18, 20);
        g.setColour (t.muted);
        g.drawText ("One cycle, -1 to +1. Plays as LFO " + juce::String (lfoIndex + 1) + " Shape: Custom.", right, juce::Justification::centredRight, true);
    }

    g.setFont (fonts::barlow (11.0f));
    g.setColour (t.muted);
    auto fr = canvasFooter.withTrimmedTop (4);
    g.drawText ("0", fr, juce::Justification::centredLeft);
    g.drawText (hintText(), fr, juce::Justification::centred);
    g.drawText (juce::String ((int) current.curve.points.size()) + " points", fr, juce::Justification::centredRight);

    drawSectionLabel (g, t, "START FROM", startRow.withTrimmedTop (11).reduced (20, 0).withHeight (30).withWidth (90).toFloat());
    drawSectionLabel (g, t, "SHAPE", shapeRow.withTrimmedTop (11).reduced (20, 0).withHeight (30).withWidth (90).toFloat());

    drawSectionLabel (g, t, "LFO " + juce::String (lfoIndex + 1), asideHeader.reduced (18, 0).withTrimmedTop (14).withHeight (16).toFloat());
    g.setFont (f13);
    g.setColour (t.muted);
    g.drawText ("Shape: Custom", asideHeader.reduced (18, 0).withTrimmedTop (14).withHeight (16), juce::Justification::centredRight);
    g.setColour (t.rule);
    g.fillRect (asideArea.getX() + 1, settingsArea.getBottom() - 1, kAside - 1, 1);
    g.setColour (t.muted);
    g.drawText ("Edits are heard while you play", holdArea.withLeft (holdButton->getRight() + 10), juce::Justification::centredLeft);
    g.setColour (t.rule);
    g.fillRect (asideArea.getX() + 1, holdArea.getBottom() - 1, kAside - 1, 1);
    g.setColour (t.muted);
    g.setFont (fonts::barlow (12.0f));
    g.drawFittedText ("The shape is saved with the preset. Claude reads its name. Cancel puts back the shape and the LFO's shape option "
                      "from when the editor opened; Done, the back arrow or Esc keep the edits.",
                      noteArea.withHeight (80), juce::Justification::topLeft, 5, 1.0f);

    g.setColour (t.ink);
    g.drawRect (getLocalBounds(), 1);
}

void LfoEditor::mouseDown (const juce::MouseEvent& e)
{
    const auto p = e.getPosition();
    if (backArea.contains (p))
        done();
    else if (acrossArea.contains (p))
        showSnapMenu (true);
    else if (upDownArea.contains (p))
        showSnapMenu (false);
}

void LfoEditor::showSnapMenu (bool across)
{
    juce::PopupMenu m;
    const auto snap = drawCanvas->snap();
    const int cur = across ? snap.across : snap.upDown;
    const std::vector<int> options = across ? std::vector<int> { 0, 4, 8, 16, 32 } : std::vector<int> { 0, 2, 4, 8, 16 };
    for (int v : options)
        m.addItem (v + 1, v == 0 ? juce::String ("off") : juce::String (v), true, v == cur);
    juce::Component::SafePointer<LfoEditor> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withTargetScreenArea (localAreaToGlobal (across ? acrossArea : upDownArea)),
                     [safe, across] (int r)
                     {
                         if (safe == nullptr || r <= 0)
                             return;
                         auto s = safe->drawCanvas->snap();
                         (across ? s.across : s.upDown) = r - 1;
                         safe->drawCanvas->setSnap (s);
                         safe->repaint();
                     });
}

} // namespace autosynth::ui
