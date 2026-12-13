#include "ui/wavetable/WavetableEditor.h"

#include "ai/WavetableDescriber.h"
#include "plugin/PluginProcessor.h"
#include "ui/Fonts.h"
#include "ui/LookAndFeel.h"

namespace autosynth::ui
{
namespace
{
// Icons from the mockup (24-unit grid for the header, 20 x 12 for the start shapes).
const char* kBackIcon = "M15 5l-7 7 7 7";
const char* kUndoIcon = "M9 14L4 9l5-5 M4 9h10a6 6 0 010 12h-3";
const char* kRedoIcon = "M15 14l5-5-5-5 M20 9H10a6 6 0 000 12h3";

struct StartShape
{
    const char* name;
    const char* path;
    wt::Shape shape;
};
const StartShape kShapes[] = { { "Sine", "M1 6C4 -2 7 -2 10 6S16 14 19 6", wt::Shape::Sine },
                               { "Triangle", "M1 6L5.5 1L14.5 11L19 6", wt::Shape::Triangle },
                               { "Saw", "M1 11L19 1V11", wt::Shape::Saw },
                               { "Square", "M1 11V1H10V11H19V1", wt::Shape::Square },
                               { "Pulse", "M1 11V1H5V11H19", wt::Shape::Pulse },
                               { "Noise", "M1 6L3 2L5 9L7 4L9 10L11 3L13 8L15 2L17 9L19 6", wt::Shape::Noise } };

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
} // namespace

// "Hold to play C3": a note while the button is held.
class WavetableEditor::HoldButton final : public juce::TextButton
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
WavetableEditor::WavetableEditor (UiContext& c, int oscillator) : ctx (c), osc (oscillator)
{
    session = std::make_unique<WavetableEditSession> (ctx.proc, osc);
    themeFn = [this]() -> const Theme& { return ctx.theme(); };
    auto& doc = document();

    // Header
    nameEditor.setFont (fonts::barlow (15.0f, fonts::Weight::Medium));
    nameEditor.setText (doc.name, false);
    nameEditor.setIndents (0, 0);
    nameEditor.setBorder ({});
    nameEditor.setTitle ("Wavetable, saved inside the preset");
    nameEditor.onTextChange = [this] { document().name = nameEditor.getText(); edited(); };
    nameEditor.onReturnKey = [this] { grabKeyboardFocus(); };
    addAndMakeVisible (nameEditor);

    modes = std::make_unique<Segmented> (themeFn, juce::StringArray { "Draw", "Harmonics", "From audio" });
    modes->onChange = [this] (int i) { setMode ((Mode) i); };
    addAndMakeVisible (*modes);

    undoButton = std::make_unique<IconButton> (kUndoIcon, "Undo");
    redoButton = std::make_unique<IconButton> (kRedoIcon, "Redo");
    undoButton->onClick = [this] { if (document().undo()) edited(); };
    redoButton->onClick = [this] { if (document().redo()) edited(); };
    addAndMakeVisible (*undoButton);
    addAndMakeVisible (*redoButton);

    themeButton = makeButton ("Dark", false, 12.0f);
    themeButton->onClick = [this] { ctx.session.setDark (! ctx.session.isDark()); };
    exportButton = makeButton ("Export .wav");
    exportButton->onClick = [this] { exportWav(); };
    cancelButton = makeButton ("Cancel");
    cancelButton->getProperties().set ("inkBorder", true);
    cancelButton->onClick = [this] { cancel(); };
    doneButton = makeButton ("Done", true);
    doneButton->onClick = [this] { done(); };
    for (auto* b : { themeButton.get(), exportButton.get(), cancelButton.get(), doneButton.get() })
        addAndMakeVisible (b);

    // Draw mode
    tools = std::make_unique<Segmented> (themeFn, juce::StringArray { "Freehand", "Line", "Curve" });
    tools->setPadding (12);
    tools->setSelected (2);
    drawCanvas = std::make_unique<DrawCanvas> (themeFn);
    drawCanvas->setSnap ({ 16, 8 });
    tools->onChange = [this] (int i) { drawCanvas->setTool ((DrawCanvas::Tool) i); repaint(); };
    drawCanvas->onStrokeStart = [this] { document().beginEdit(); };
    drawCanvas->onChange = [this] (const std::vector<float>& s)
    {
        document().setFrame (document().current(), s);
        edited();
    };
    drawCanvas->onStrokeEnd = [this] { document().endEdit(); edited(); };
    addAndMakeVisible (*tools);
    addAndMakeVisible (*drawCanvas);

    // Harmonics mode
    harm = std::make_unique<HarmonicsView> (themeFn, doc);
    harm->onEdited = [this] { edited(); };
    oddButton = makeButton ("Odd only");
    clearAboveButton = makeButton ("Clear above 32");
    resetPhaseButton = makeButton ("Reset phases");
    oddButton->onClick = [this] { harm->oddOnly(); };
    clearAboveButton->onClick = [this] { harm->clearAbove (32); };
    resetPhaseButton->onClick = [this] { harm->resetPhases(); };
    for (auto* b : { oddButton.get(), clearAboveButton.get(), resetPhaseButton.get() })
        addChildComponent (b);
    addChildComponent (*harm);

    // Audio mode
    audio = std::make_unique<AudioView> (themeFn);
    audio->onChooseFile = [this] { chooseAudioFile(); };
    audio->onReplace = [this]
    {
        auto frames = audio->buildFrames();
        if (frames.empty())
            return;
        document().replaceAll (std::move (frames));
        edited();
    };
    chooseButton = makeButton ("Choose file");
    chooseButton->getProperties().set ("inkBorder", true);
    chooseButton->onClick = [this] { chooseAudioFile(); };
    addChildComponent (*chooseButton);
    addChildComponent (*audio);

    // SHAPE
    using Op = wt::WavetableDocument::Op;
    for (auto op : { Op::Normalize, Op::RemoveDc, Op::Mirror, Op::Invert, Op::Reverse, Op::Smooth, Op::Crossfade })
    {
        auto* b = shapeButtons.add (makeButton (wt::WavetableDocument::opName (op)).release());
        b->onClick = [this, op] { document().apply (op); edited(); };
        addAndMakeVisible (b);
    }
    shapeButtons[6]->setTooltip ("Crossfades the end of each frame into its start, so the cycle loops without a step");
    shapeButtons[5]->setTooltip ("Rolls off the high partials");
    shapeButtons[2]->setTooltip ("The second half becomes the first half played backwards");

    // FRAMES
    const char* frameOps[] = { "Add", "Duplicate", "Remove", "Interpolate selection", "Clear" };
    for (int i = 0; i < 5; ++i)
    {
        auto* b = frameButtons.add (makeButton (frameOps[i]).release());
        addAndMakeVisible (b);
    }
    frameButtons[0]->onClick = [this] { document().addFrame(); edited(); setPosition (position(), false); };
    frameButtons[1]->onClick = [this] { document().duplicateFrame(); edited(); };
    frameButtons[2]->onClick = [this] { document().removeFrames(); edited(); };
    frameButtons[3]->onClick = [this]
    {
        if (document().interpolateSelection (document().between == wt::BetweenFrames::Spectral))
            edited();
    };
    frameButtons[3]->setTooltip ("Fills the frames between the first and last selected frame with blends of the two");
    frameButtons[4]->onClick = [this] { document().clear(); edited(); };
    frameButtons[0]->setTooltip ("Adds a frame after the current one, halfway to the next");

    strip = std::make_unique<FrameStrip> (themeFn, doc);
    strip->onClick = [this] (int i, bool shift) { selectFrame (i, shift); };
    stripView.setViewedComponent (strip.get(), false);
    stripView.setScrollBarsShown (false, true, false, true);
    stripView.setScrollBarThickness (6);
    addAndMakeVisible (stripView);

    // Right column
    stack = std::make_unique<StackView> (themeFn, doc);
    stack->onPosition = [this] (float p) { setPosition (p, true); };
    addAndMakeVisible (*stack);
    between = std::make_unique<Segmented> (themeFn, juce::StringArray { "Step", "Crossfade", "Spectral" }, 13.0f, true);
    between->onChange = [this] (int i)
    {
        document().setBetween (i == 0 ? wt::BetweenFrames::Step : (i == 1 ? wt::BetweenFrames::Crossfade : wt::BetweenFrames::Spectral));
        edited();
    };
    addAndMakeVisible (*between);
    holdButton = std::make_unique<HoldButton> (ctx.proc);
    addAndMakeVisible (*holdButton);
    description.setMultiLine (true, true);
    description.setReturnKeyStartsNewLine (false);
    description.setFont (fonts::barlow (14.0f));
    description.setIndents (8, 6);
    description.setTitle ("Description, read by Claude");
    description.setText (doc.description, false);
    description.setTextToShowWhenEmpty ("How the table sounds, in a sentence. Claude reads this to pick tables.", ctx.theme().faint);
    description.onTextChange = [this] { document().description = description.getText(); edited(); };
    addAndMakeVisible (description);
    describeButton = makeButton ("Describe with Claude");
    describeButton->onClick = [this] { describe(); };
    addAndMakeVisible (*describeButton);

    setWantsKeyboardFocus (true);
    setSize (1440, 840);
    update();
    startTimerHz (30);
}

WavetableEditor::~WavetableEditor()
{
    alive->store (false);
    describeCancel.cancel();
    if (describer.joinable())
        describer.join();
    holdButton->release();
    // Closing the editor any other way keeps the edits (same as Done).
    if (! session->finished())
        session->done();
}

//==============================================================================
float WavetableEditor::position() const
{
    const int i = session->positionParam();
    return i >= 0 ? ctx.proc.getParameterValue (juce::String (ctx.specs[(size_t) i].id)) : 0.0f;
}

void WavetableEditor::setPosition (float p, bool moveFrame)
{
    p = juce::jlimit (0.0f, 1.0f, p);
    if (session->positionParam() >= 0 && std::abs (p - position()) > 1.0e-6f)
        ctx.setValue (session->positionParam(), p);
    seenPosition = p;
    stack->position = p;
    if (moveFrame)
    {
        auto& doc = document();
        const int f = (int) std::lround (p * (float) (doc.numFrames() - 1));
        if (f != doc.current())
        {
            doc.setCurrent (f);
            doc.clearSelection();
        }
    }
    update();
    repaint();
}

void WavetableEditor::selectFrame (int i, bool shift)
{
    auto& doc = document();
    if (shift)
        doc.selectRange (doc.current(), i);
    else
    {
        doc.clearSelection();
        doc.setCurrent (i);
        // Play the frame being edited: the morph position follows the frame.
        setPosition (doc.numFrames() > 1 ? (float) i / (float) (doc.numFrames() - 1) : 0.0f, false);
    }
    update();
    repaint();
}

void WavetableEditor::edited()
{
    session->changed();
    update();
    repaint();
}

void WavetableEditor::update()
{
    auto& doc = document();
    if (doc.revision() != seenRevision || doc.current() != seenFrame)
    {
        seenRevision = doc.revision();
        seenFrame = doc.current();
        drawCanvas->setSamples (doc.frame (doc.current()));
        drawCanvas->setGhost (showPrevious && doc.current() > 0 ? doc.frame (doc.current() - 1) : std::vector<float> {});
        harm->refresh();
        between->setSelected (doc.between == wt::BetweenFrames::Step ? 0 : (doc.between == wt::BetweenFrames::Crossfade ? 1 : 2));
        if (! nameEditor.hasKeyboardFocus (false) && nameEditor.getText() != doc.name)
            nameEditor.setText (doc.name, false);
        if (! description.hasKeyboardFocus (false) && description.getText() != doc.description)
            description.setText (doc.description, false);
        strip->setSize (strip->contentWidth (stripView.getWidth()), FrameStrip::kThumbHeight);
        strip->repaint();
        stack->repaint();
        // Keep the current frame in view.
        const int w = strip->thumbWidth() + FrameStrip::kGap;
        const int x = doc.current() * w;
        if (x < stripView.getViewPositionX() || x + w > stripView.getViewPositionX() + stripView.getWidth())
            stripView.setViewPosition (juce::jmax (0, x - stripView.getWidth() / 2), 0);
    }
    undoButton->setEnabled (doc.canUndo());
    redoButton->setEnabled (doc.canRedo());
    frameButtons[3]->setEnabled (doc.hasSelection() && doc.selectionLast() - doc.selectionFirst() >= 2);
    themeButton->setButtonText (ctx.session.isDark() ? "Light" : "Dark");
    description.setColour (juce::TextEditor::textColourId, ctx.theme().ink);
    nameEditor.setColour (juce::TextEditor::textColourId, ctx.theme().ink);
}

void WavetableEditor::timerCallback()
{
    // The Position knob (or automation) moved: follow it.
    const float p = position();
    if (! draggingMorph && std::abs (p - seenPosition) > 1.0e-4f)
    {
        seenPosition = p;
        stack->position = p;
        auto& doc = document();
        const int f = (int) std::lround (p * (float) (doc.numFrames() - 1));
        if (f != doc.current() && ! doc.hasSelection())
            doc.setCurrent (f);
        repaint (asideArea);
    }
    update();
}

//==============================================================================
void WavetableEditor::setMode (Mode m)
{
    currentMode = m;
    modes->setSelected ((int) m);
    const bool d = m == Mode::Draw, h = m == Mode::Harmonics, a = m == Mode::Audio;
    tools->setVisible (d);
    drawCanvas->setVisible (d);
    for (auto* b : { oddButton.get(), clearAboveButton.get(), resetPhaseButton.get() })
        b->setVisible (h);
    harm->setVisible (h);
    chooseButton->setVisible (a);
    audio->setVisible (a);
    if (h)
        harm->refresh();
    resized();
    repaint();
}

void WavetableEditor::cancel()
{
    session->cancel();
    if (ctx.closeOverlay)
        ctx.closeOverlay();
}

void WavetableEditor::done()
{
    session->done();
    if (ctx.closeOverlay)
        ctx.closeOverlay();
}

bool WavetableEditor::keyPressed (const juce::KeyPress& k)
{
    const auto mods = k.getModifiers();
    if (k.getKeyCode() == 'Z' || k.getKeyCode() == 'z')
        if (mods.isCommandDown())
        {
            if (mods.isShiftDown() ? document().redo() : document().undo())
                edited();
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
void WavetableEditor::resized()
{
    auto r = getLocalBounds();
    auto header = r.removeFromTop (kHeader);
    backArea = header.removeFromLeft (120);
    nameCell = header.removeFromLeft (340);
    nameEditor.setBounds (nameCell.reduced (20, 0).withTrimmedTop (24).withHeight (20));
    {
        auto cell = header.removeFromLeft (modes->idealWidth() + 32);
        modes->setBounds (cell.reduced (16, 0).withSizeKeepingCentre (modes->idealWidth(), 32));
        auto ur = header.removeFromLeft (32 + 8 + 32 + 32 + 1);
        undoButton->setBounds (ur.getX() + 16, ur.getCentreY() - 15, 32, 30);
        redoButton->setBounds (ur.getX() + 16 + 40, ur.getCentreY() - 15, 32, 30);
    }
    {
        // Right cell: Dark/Light, Export .wav, Cancel, Done.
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
        place (*exportButton, buttonWidth ("Export .wav", 13.0f, 12));
        place (*themeButton, buttonWidth ("Light", 12.0f, 12));
    }

    asideArea = r.removeFromRight (kAside);
    auto main = r;

    // Main column, bottom up: FRAMES strip, SHAPE row.
    framesRow = main.removeFromBottom (1 + 10 + 28 + 8 + FrameStrip::kThumbHeight + 12);
    shapeRow = main.removeFromBottom (1 + 10 + 30 + 10);
    {
        auto fr = framesRow.withTrimmedTop (11).reduced (20, 0);
        auto head = fr.removeFromTop (28);
        int x = head.getRight();
        for (int i = frameButtons.size() - 1; i >= 0; --i)
        {
            const int w = buttonWidth (frameButtons[i]->getButtonText(), 13.0f, 12);
            x -= w;
            frameButtons[i]->setBounds (x, head.getY(), w, 28);
            x -= 8;
        }
        framesText = head.withLeft (head.getX() + 78).withRight (x);
        fr.removeFromTop (8);
        stripView.setBounds (fr.removeFromTop (FrameStrip::kThumbHeight + 7));
        strip->available = stripView.getWidth();
        strip->setSize (strip->contentWidth (stripView.getWidth()), FrameStrip::kThumbHeight);
    }
    {
        auto sr = shapeRow.withTrimmedTop (11).reduced (20, 0).withHeight (30);
        int x = sr.getX() + 78;
        for (auto* b : shapeButtons)
        {
            const int w = buttonWidth (b->getButtonText(), 13.0f, 12);
            b->setBounds (x, sr.getY(), w, 30);
            x += w + 8;
        }
        appliesArea = sr.withLeft (x);
    }

    auto toolbar = main.removeFromTop (kToolbar);
    layoutToolbar (toolbar.withTrimmedBottom (1));
    auto surface = main;
    {
        auto s = surface.reduced (20, 0).withTrimmedTop (16).withTrimmedBottom (8);
        canvasFooter = s.removeFromBottom (18);
        drawCanvas->setBounds (s);
    }
    harm->setBounds (surface.reduced (20, 0).withTrimmedTop (14).withTrimmedBottom (8));
    audio->setBounds (surface.reduced (20, 0).withTrimmedTop (16).withTrimmedBottom (8));

    // Right column.
    auto a = asideArea.withTrimmedLeft (1);
    tableHeader = a.removeFromTop (40);
    stack->setBounds (a.removeFromTop (230).withWidth (340));
    morphArea = a.removeFromTop (6 + 16 + 6 + 15 + 4 + 30 + 8);
    morphTrack = morphArea.reduced (18, 0).withTrimmedTop (6 + 16 + 6).withHeight (15);
    betweenArea = a.removeFromTop (12 + 15 + 8 + 28 + 12);
    between->setBounds (betweenArea.reduced (18, 0).withTrimmedTop (12 + 15 + 8).withHeight (28));
    holdArea = a.removeFromTop (12 + 32 + 12);
    const int hw = buttonWidth ("Hold to play C3", 13.0f, 14);
    holdButton->setBounds (holdArea.getX() + 18, holdArea.getY() + 12, hw, 32);
    descArea = a;
    auto d = descArea.reduced (18, 12);
    d.removeFromTop (15 + 6);
    descBox = d.removeFromTop (3 * 20 + 16);
    description.setBounds (descBox.reduced (1));
    d.removeFromTop (6);
    describeButton->setBounds (d.getX(), d.getY(), buttonWidth ("Describe with Claude", 13.0f, 12), 28);
}

void WavetableEditor::layoutToolbar (juce::Rectangle<int> bar)
{
    auto r = bar.reduced (20, 0);
    const int cy = r.getCentreY();
    const auto f13 = fonts::barlow (13.0f);
    // Draw: tools | Snap Across Up/down | Show previous frame ... Start from [icons]
    tools->setBounds (r.getX(), cy - 15, tools->idealWidth(), 30);
    int x = tools->getRight() + 18;
    auto take = [&] (const juce::String& text, int extra = 0)
    {
        const int w = (int) std::ceil (textWidth (f13, text)) + extra;
        juce::Rectangle<int> a (x, cy - 10, w, 20);
        x += w + 18;
        return a;
    };
    snapLabel = take ("Snap");
    acrossArea = take ("Across: 64");
    upDownArea = take ("Up/down: 16");
    prevArea = take ("Show previous frame", 16);
    shapesArea = juce::Rectangle<int> (r.getRight() - 6 * 34 - 2, cy - 15, 6 * 34 + 2, 30);
    const int sw = (int) std::ceil (textWidth (f13, "Start from"));
    startLabel = { shapesArea.getX() - 18 - sw, cy - 10, sw, 20 };

    // Harmonics: title and hint left, buttons right.
    int bx = r.getRight();
    for (auto* b : { resetPhaseButton.get(), clearAboveButton.get(), oddButton.get() })
    {
        const int w = buttonWidth (b->getButtonText(), 13.0f, 12);
        bx -= w;
        b->setBounds (bx, cy - 14, w, 28);
        bx -= 8;
    }
    harmTitle = r.withRight (bx);

    // Audio: Choose file, then the file line.
    const int cw = buttonWidth ("Choose file", 13.0f, 12);
    chooseButton->setBounds (r.getX(), cy - 14, cw, 28);
    fileInfo = r.withLeft (r.getX() + cw + 14);
}

//==============================================================================
juce::String WavetableEditor::appliesToText() const
{
    const auto& doc = session->document();
    if (doc.hasSelection())
        return "selected frames (" + juce::String (doc.selectionFirst() + 1) + " to " + juce::String (doc.selectionLast() + 1) + ")";
    return "frame " + juce::String (doc.current() + 1);
}

juce::String WavetableEditor::hintText() const
{
    switch (drawCanvas->tool())
    {
        case DrawCanvas::Tool::Freehand: return "Freehand: drag to draw. With snap across, each grid cell is set flat. Hold Shift to ignore snap.";
        case DrawCanvas::Tool::Line:     return "Line tool: drag from where the line starts to where it ends. Hold Shift to ignore snap.";
        case DrawCanvas::Tool::Curve:    break;
    }
    return "Curve tool: drag a square to move a point, drag the blue handle to bend the segment. Hold Shift to ignore snap.";
}

void WavetableEditor::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    const auto& doc = session->document();
    g.fillAll (t.paper);
    const int w = getWidth(), h = getHeight();

    // Header: cells split by rules, ink rule below.
    g.setColour (t.rule);
    g.fillRect (backArea.getRight() - 1, 0, 1, kHeader);
    g.fillRect (nameCell.getRight() - 1, 0, 1, kHeader);
    g.fillRect (modes->getRight() + 16 - 1 + 1, 0, 1, kHeader);
    g.fillRect (redoButton->getRight() + 16, 0, 1, kHeader);
    g.fillRect (themeButton->getX() - 16, 0, 1, kHeader);
    g.setColour (t.ink);
    g.fillRect (0, kHeader - 1, w, 1);
    {
        g.setColour (t.ink);
        strokeIcon (g, kBackIcon, juce::Rectangle<float> (18.0f, (float) kHeader * 0.5f - 7.0f, 14.0f, 14.0f), 24.0f, 1.5f * 14.0f / 24.0f);
        g.setFont (fonts::barlow (14.0f));
        g.drawText ("OSC " + juce::String (osc + 1), 40, 0, 80, kHeader, juce::Justification::centredLeft);
        g.setColour (t.muted);
        g.setFont (fonts::barlow (11.0f));
        g.drawText ("Wavetable, saved inside the preset", nameCell.reduced (20, 0).withTrimmedTop (9).withHeight (14), juce::Justification::centredLeft);
    }

    // Main column rules.
    const int mainW = asideArea.getX();
    g.setColour (t.rule);
    g.fillRect (0, kHeader + kToolbar - 1, mainW, 1);
    g.fillRect (0, shapeRow.getY(), mainW, 1);
    g.setColour (t.ink);
    g.fillRect (0, framesRow.getY(), mainW, 1);
    g.fillRect (asideArea.getX(), kHeader, 1, h - kHeader);

    // Toolbar text.
    const auto f13 = fonts::barlow (13.0f);
    g.setFont (f13);
    if (currentMode == Mode::Draw)
    {
        g.setColour (t.muted);
        g.drawText ("Snap", snapLabel, juce::Justification::centredLeft);
        g.setColour (t.ink);
        const auto snap = drawCanvas->snap();
        auto underlined = [&] (juce::Rectangle<int> a, const juce::String& s)
        {
            g.setColour (t.ink);
            g.drawText (s, a, juce::Justification::centredLeft);
            g.fillRect ((float) a.getX(), (float) a.getBottom() - 1.0f, textWidth (f13, s), 1.0f);
        };
        underlined (acrossArea, "Across: " + (snap.across > 0 ? juce::String (snap.across) : juce::String ("off")));
        underlined (upDownArea, "Up/down: " + (snap.upDown > 0 ? juce::String (snap.upDown) : juce::String ("off")));
        const juce::Rectangle<float> box ((float) prevArea.getX(), (float) prevArea.getCentreY() - 5.0f, 10.0f, 10.0f);
        g.setColour (t.ink);
        if (showPrevious)
            g.fillRect (box);
        g.drawRect (box, 1.0f);
        g.drawText ("Show previous frame", prevArea.withTrimmedLeft (16), juce::Justification::centredLeft);
        g.setColour (t.muted);
        g.drawText ("Start from", startLabel, juce::Justification::centredLeft);
        g.setColour (t.rule);
        g.drawRect (shapesArea, 1);
        for (int i = 0; i < 6; ++i)
        {
            const juce::Rectangle<int> cell (shapesArea.getX() + 1 + i * 34, shapesArea.getY() + 1, 34, shapesArea.getHeight() - 2);
            if (i < 5)
            {
                g.setColour (t.rule);
                g.fillRect (cell.getRight() - 1, cell.getY(), 1, cell.getHeight());
            }
            g.setColour (t.ink);
            strokeIcon (g, kShapes[i].path, cell.toFloat().withSizeKeepingCentre (20.0f, 12.0f), 20.0f, 1.2f);
        }
        // Footer under the canvas.
        g.setFont (fonts::barlow (11.0f));
        g.setColour (t.muted);
        auto fr = canvasFooter.withTrimmedTop (4);
        g.drawText ("0", fr, juce::Justification::centredLeft);
        g.drawText (hintText(), fr, juce::Justification::centred);
        g.drawText ("2048 samples", fr, juce::Justification::centredRight);
    }
    else if (currentMode == Mode::Harmonics)
    {
        auto a = harmTitle;
        const auto title = "Partials 1 to 64 of frame " + juce::String (doc.current() + 1);
        g.setColour (t.ink);
        g.drawText (title, a, juce::Justification::centredLeft);
        a.removeFromLeft ((int) std::ceil (textWidth (f13, title)) + 18);
        g.setColour (t.muted);
        g.drawText ("Drag across bars to paint levels. Alt-drag sets phase.", a, juce::Justification::centredLeft, true);
    }
    else
    {
        auto a = fileInfo;
        const auto& src = audio->audio();
        const auto name = src.length() > 0 ? src.name : juce::String ("No file");
        const auto f14 = fonts::barlow (14.0f, fonts::Weight::Medium);
        g.setFont (f14);
        g.setColour (t.ink);
        g.drawText (name, a, juce::Justification::centredLeft, true);
        a.removeFromLeft ((int) std::ceil (textWidth (f14, name)) + 14);
        g.setFont (f13);
        g.setColour (t.muted);
        g.drawText (src.length() > 0 ? src.describe() + ". Or drop any audio file here." : juce::String ("Choose a file, or drop any audio file here."),
                    a, juce::Justification::centredLeft, true);
    }

    // SHAPE row.
    const auto shapeBar = shapeRow.withTrimmedTop (11).reduced (20, 0).withHeight (30);
    drawSectionLabel (g, t, "SHAPE", shapeBar.withWidth (70).toFloat());
    {
        const auto target = appliesToText();
        const float tw = textWidth (f13, target);
        auto a = appliesArea.toFloat();
        g.setFont (f13);
        g.setColour (t.ink);
        const juce::Rectangle<float> ta (a.getRight() - tw, a.getY(), tw, a.getHeight());
        g.drawText (target, ta, juce::Justification::centredLeft);
        g.fillRect (ta.getX(), ta.getCentreY() + 8.0f, tw, 1.0f);
        g.setColour (t.muted);
        g.drawText ("Applies to: ", a.withRight (ta.getX()), juce::Justification::centredRight);
    }

    // FRAMES header.
    const auto framesHead = framesRow.withTrimmedTop (11).reduced (20, 0).withHeight (28);
    drawSectionLabel (g, t, "FRAMES", framesHead.withWidth (70).toFloat());
    g.setFont (f13);
    g.setColour (t.muted);
    g.drawText (juce::String (doc.numFrames()) + (doc.numFrames() == 1 ? " frame" : " frames") + ". Click to edit, Shift-click to select a range.",
                framesText, juce::Justification::centredLeft, true);

    // Right column.
    drawSectionLabel (g, t, "TABLE", tableHeader.reduced (18, 0).withTrimmedTop (14).withHeight (16).toFloat());
    g.setFont (f13);
    g.setColour (t.muted);
    g.drawText ("Frame " + juce::String (doc.current() + 1) + " of " + juce::String (doc.numFrames()),
                tableHeader.reduced (18, 0).withTrimmedTop (14).withHeight (16), juce::Justification::centredRight);

    {
        auto m = morphArea.reduced (18, 0);
        const auto f12 = fonts::barlow (12.0f);
        g.setFont (f12);
        g.setColour (t.muted);
        const auto top = m.withTrimmedTop (6).withHeight (16);
        g.drawText ("Morph position", top, juce::Justification::centredLeft);
        g.setColour (t.ink);
        g.drawText (juce::String (position(), 2), top, juce::Justification::centredRight);
        const float p = position();
        const float ty = (float) morphTrack.getCentreY();
        g.setColour (t.rule);
        g.fillRect ((float) morphTrack.getX(), ty, (float) morphTrack.getWidth(), 1.0f);
        g.setColour (t.ink);
        g.fillRect ((float) morphTrack.getX(), ty - 1.0f, p * (float) morphTrack.getWidth(), 3.0f);
        g.fillRect ((float) morphTrack.getX() + p * (float) morphTrack.getWidth(), ty - 7.0f, 1.0f, 15.0f);
        g.setColour (t.muted);
        g.drawFittedText ("Same as the Position knob on OSC " + juce::String (osc + 1) + ". Drag here or in the 3D view.",
                          m.withTrimmedTop (6 + 16 + 6 + 15 + 4).withHeight (30), juce::Justification::topLeft, 2, 1.0f);
        g.setColour (t.rule);
        g.fillRect (asideArea.getX() + 1, morphArea.getBottom() - 1, kAside - 1, 1);

        g.setColour (t.muted);
        g.drawText ("Between frames", betweenArea.reduced (18, 0).withTrimmedTop (12).withHeight (15), juce::Justification::centredLeft);
        g.setColour (t.rule);
        g.fillRect (asideArea.getX() + 1, betweenArea.getBottom() - 1, kAside - 1, 1);

        g.setColour (t.muted);
        g.drawText ("Edits are heard while you play", holdArea.withLeft (holdButton->getRight() + 10), juce::Justification::centredLeft);
        g.setColour (t.rule);
        g.fillRect (asideArea.getX() + 1, holdArea.getBottom() - 1, kAside - 1, 1);

        g.setColour (t.muted);
        g.drawText ("Description, read by Claude", descArea.reduced (18, 12).withHeight (15), juce::Justification::centredLeft);
        g.setColour (description.hasKeyboardFocus (false) ? t.ink : t.rule);
        g.drawRect (descBox, 1);
    }

    // The editor's outline (it sits over the synth).
    g.setColour (t.ink);
    g.drawRect (getLocalBounds(), 1);
}

//==============================================================================
void WavetableEditor::mouseDown (const juce::MouseEvent& e)
{
    const auto p = e.getPosition();
    if (backArea.contains (p))
    {
        done();
        return;
    }
    if (morphTrack.expanded (0, 6).contains (p))
    {
        draggingMorph = true;
        mouseDrag (e);
        return;
    }
    if (currentMode != Mode::Draw)
        return;
    if (acrossArea.contains (p))
        showSnapMenu (true);
    else if (upDownArea.contains (p))
        showSnapMenu (false);
    else if (prevArea.contains (p))
    {
        showPrevious = ! showPrevious;
        seenRevision = -1;
        update();
        repaint();
    }
    else if (shapesArea.contains (p))
    {
        const int i = juce::jlimit (0, 5, (p.x - shapesArea.getX() - 1) / 34);
        document().replaceCurrent (wt::makeShape (kShapes[i].shape, (uint32_t) juce::Time::getMillisecondCounter()));
        edited();
    }
}

void WavetableEditor::mouseDrag (const juce::MouseEvent& e)
{
    if (! draggingMorph)
        return;
    setPosition ((float) (e.x - morphTrack.getX()) / (float) juce::jmax (1, morphTrack.getWidth()), true);
}

void WavetableEditor::mouseUp (const juce::MouseEvent&)
{
    draggingMorph = false;
}

void WavetableEditor::showSnapMenu (bool across)
{
    juce::PopupMenu m;
    const auto snap = drawCanvas->snap();
    const int current = across ? snap.across : snap.upDown;
    const std::vector<int> options = across ? std::vector<int> { 0, 8, 16, 32, 64 } : std::vector<int> { 0, 4, 8, 16 };
    for (int v : options)
        m.addItem (v + 1, v == 0 ? juce::String ("off") : juce::String (v), true, v == current);
    juce::Component::SafePointer<WavetableEditor> safe (this);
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

//==============================================================================
bool WavetableEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    return files.size() == 1;
}

void WavetableEditor::filesDropped (const juce::StringArray& files, int, int)
{
    juce::String error;
    if (audio->loadFile (juce::File (files[0]), error))
        setMode (Mode::Audio);
    else
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Audio not loaded", error);
    repaint();
}

void WavetableEditor::chooseAudioFile()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose any audio file to slice into frames", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.m4a;*.caf");
    juce::Component::SafePointer<WavetableEditor> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe] (const juce::FileChooser& fc)
    {
        if (safe == nullptr || fc.getResult() == juce::File())
            return;
        juce::String error;
        if (! safe->audio->loadFile (fc.getResult(), error))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Audio not loaded", error);
        safe->repaint();
    });
}

void WavetableEditor::exportWav()
{
    const auto data = document().toData();
    const auto name = juce::File::createLegalFileName (data.name.isNotEmpty() ? data.name : juce::String ("Wavetable"));
    chooser = std::make_unique<juce::FileChooser> ("Export the wavetable", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (name + ".wav"), "*.wav");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [data] (const juce::FileChooser& fc)
    {
        const auto f = fc.getResult();
        if (f != juce::File() && ! WavetableEditSession::exportWav (data, f.withFileExtension ("wav")))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Not exported", "Could not write " + f.getFullPathName());
    });
}

void WavetableEditor::describe()
{
    if (describing)
        return;
    if (ctx.session.providerProblem().isNotEmpty())
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Claude is not available", ctx.session.providerProblem());
        return;
    }
    if (describer.joinable())
        describer.join();
    describing = true;
    describeButton->setEnabled (false);
    describeButton->setButtonText ("Describing...");
    describeCancel.reset();
    auto& provider = ctx.session.llm();
    describer = std::thread ([this, &provider, data = document().toData(), stillAlive = alive]
    {
        auto result = ai::describeWavetable (provider, data, describeCancel);
        juce::MessageManager::callAsync ([this, stillAlive, result]
        {
            if (! stillAlive->load())
                return;
            describing = false;
            describeButton->setEnabled (true);
            describeButton->setButtonText ("Describe with Claude");
            if (result.ok)
            {
                document().description = result.text;
                description.setText (result.text, false);
                edited();
            }
            else if (result.error != "cancelled")
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "No description", result.error);
        });
    });
}

} // namespace autosynth::ui
