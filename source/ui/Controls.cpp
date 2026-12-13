#include "ui/Controls.h"

#include "plugin/PluginProcessor.h"
#include "ui/Fonts.h"
#include "ui/Format.h"
#include "ui/LookAndFeel.h"

namespace autosynth::ui
{

namespace
{
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
const juce::String kModDragPrefix = "modsource:";

float norm (const ParamSpec& s, float plain)
{
    if (s.max <= s.min)
        return 0.0f;
    return juce::jlimit (0.0f, 1.0f, s.toNormalised (plain));
}
} // namespace

//==============================================================================
UiContext::UiContext (AutoSynthProcessor& p, EditorSession& s)
    : proc (p), session (s), clock ([] { return juce::Time::getMillisecondCounterHiRes(); })
{
    session.refreshSystemMotion();
    refresh();
    session.onValuesJumped = [this]
    {
        jumped = true;
        refresh();
    };
}

UiContext::~UiContext()
{
    session.onValuesJumped = nullptr;
}

juce::RangedAudioParameter* UiContext::param (int index) const
{
    if (const auto* sp = spec (index))
        return proc.getState().getParameter (sp->id);
    return nullptr;
}

void UiContext::setValue (int index, float plain)
{
    stopAnimation (index);
    proc.setParameterValueByIndex (index, plain);
}

void UiContext::applyChanges (const Changes& changes)
{
    for (const auto& [i, v] : changes)
        setValue (i, v);
    refresh();
}

void UiContext::stopAnimation (int index)
{
    if (! animator.animating (index))
        return;
    animator.stop (index);
    if (index >= 0 && index < (int) view.display.size())
    {
        view.display[(size_t) index] = view.actual (index);
        if (session.stage() != EditorSession::Stage::Proposed)
            view.pending[(size_t) index] = kNaN;
    }
}

void UiContext::startAnimations (const std::vector<float>& before, const std::vector<float>& pendingBefore)
{
    const double now = clock();
    for (size_t i = 0; i < view.values.size() && i < before.size() && i < specs.size(); ++i)
    {
        if (before[i] == view.values[i])
            continue;
        const auto& s = specs[i];
        if (s.max <= s.min)
            continue;
        // Apply: the control was showing the proposal in red; the marker shrinks as it arrives.
        const bool trail = i < pendingBefore.size() && ! std::isnan (pendingBefore[i]);
        animator.start ((int) i, norm (s, before[i]), norm (s, view.values[i]), kindFor (s) != ControlKind::Knob, trail, now);
    }
}

bool UiContext::refresh()
{
    auto values = proc.getCurrentPreset().values;
    std::vector<float> pending (values.size(), kNaN);
    if (session.stage() == EditorSession::Stage::Proposed)
        if (const auto& p = session.pending(); p.has_value())
            for (const auto& c : p->changes)
                if (c.index >= 0 && c.index < (int) pending.size())
                    pending[(size_t) c.index] = c.newValue;

    std::vector<float> depth (values.size(), 0.0f);
    for (const auto& r : routes.active (values))
        if (r.source != "None" && r.destParam >= 0 && r.destParam < (int) depth.size())
            depth[(size_t) r.destParam] += r.amount;

    // Animate from what was on screen (which may itself be mid-animation) to the new values.
    animator.setReduceMotion (session.reduceMotion());
    const auto displayedBefore = view.display.size() == values.size() ? view.display : view.values;
    const auto pendingBefore = view.pending;
    const bool startNow = std::exchange (jumped, false) && displayedBefore.size() == values.size();

    const bool changed = values != view.values || depth != view.modDepth;
    view.values = std::move (values);
    view.modDepth = std::move (depth);
    if (startNow)
        startAnimations (displayedBefore, pendingBefore);

    // Display values: the real ones, except for controls still travelling. A value that moved
    // again since (host automation, MIDI, the user) ends its animation: the real value wins.
    const double now = clock();
    animator.prune (now);
    auto display = view.values;
    for (size_t i = 0; i < display.size() && animator.any(); ++i)
    {
        if (! animator.animating ((int) i))
            continue;
        const auto& s = specs[i];
        if (std::abs (*animator.target01 ((int) i) - norm (s, view.values[i])) > 1.0e-6f)
        {
            animator.stop ((int) i);
            continue;
        }
        if (const auto v = animator.value01 ((int) i, now))
            display[i] = s.fromNormalised (*v);
        if (animator.trail ((int) i, now) && std::isnan (pending[i]))
            pending[i] = view.values[i];
    }

    auto sameNaN = [] (const std::vector<float>& a, const std::vector<float>& b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (! (a[i] == b[i] || (std::isnan (a[i]) && std::isnan (b[i]))))
                return false;
        return true;
    };
    const bool shownChanged = display != view.display || ! sameNaN (pending, view.pending);
    view.display = std::move (display);
    view.pending = std::move (pending);
    return changed || shownChanged;
}

//==============================================================================
void paintKnob (juce::Graphics& g, const Theme& t, juce::Point<float> c, float u, float v, float p, float m, bool dragOutline)
{
    // Geometry from the mockup's 44-unit viewBox: track r 15, ring r 19.5, pointer 12, dot 2.
    constexpr float start = juce::MathConstants<float>::pi * 1.25f, sweep = juce::MathConstants<float>::pi * 1.5f;
    auto arc = [&] (float radius, float a0, float a1, juce::Colour col, float width, bool dashed = false)
    {
        if (std::abs (a1 - a0) < 1.0e-4f)
            return;
        juce::Path path;
        path.addCentredArc (c.x, c.y, radius * u, radius * u, 0.0f, a0, a1, true);
        g.setColour (col);
        if (dashed)
        {
            juce::Path d;
            const float dash[] = { 2.0f, 2.0f };
            juce::PathStrokeType (width).createDashedStroke (d, path, dash, 2);
            g.fillPath (d);
        }
        else
            g.strokePath (path, juce::PathStrokeType (width * u, juce::PathStrokeType::curved, juce::PathStrokeType::butt));
    };

    if (dragOutline)
        arc (21.0f, 0.0f, juce::MathConstants<float>::twoPi, t.blue, 1.0f, true);
    arc (15.0f, start, start + sweep, t.rule, 1.5f);
    arc (15.0f, start, start + sweep * v, t.ink, 2.0f);
    if (! std::isnan (p))
        arc (19.5f, start + sweep * juce::jmin (v, p), start + sweep * juce::jmax (v, p), t.red, 1.5f);
    else if (std::abs (m) > 1.0e-4f)
    {
        const float a = start + sweep * v;
        const float b = juce::jlimit (start, start + sweep, a + sweep * m);
        arc (19.5f, juce::jmin (a, b), juce::jmax (a, b), t.blue, 1.5f);
    }
    const float ang = start + sweep * v;
    const juce::Point<float> tip (c.x + 12.0f * u * std::sin (ang), c.y - 12.0f * u * std::cos (ang));
    g.setColour (t.ink);
    g.drawLine ({ c, tip }, 1.5f * u);
    g.fillEllipse (juce::Rectangle<float> (4.0f * u, 4.0f * u).withCentre (c));
}

std::unique_ptr<juce::TextButton> makeButton (const juce::String& text, bool primary, float fontPx)
{
    auto b = std::make_unique<juce::TextButton> (text);
    b->getProperties().set ("primary", primary);
    b->getProperties().set ("fontPx", fontPx);
    b->setMouseCursor (juce::MouseCursor::PointingHandCursor);
    return b;
}

//==============================================================================
Knob::Knob (UiContext& c, int paramIndex, juce::String l)
    : juce::Slider (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox), ctx (c), index (paramIndex), label (std::move (l))
{
    const auto& s = ctx.specs[(size_t) index];
    attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (ctx.proc.getState(), s.id, *this);
    setDoubleClickReturnValue (true, s.defaultValue);
    setTooltip (juce::String (s.description));
    setMouseDragSensitivity (200);
    setVelocityBasedMode (false);
    setPopupMenuEnabled (false);
    setScrollWheelEnabled (true);
    setName (juce::String (s.id));
}

juce::Point<float> Knob::knobCentre() const { return { getWidth() * 0.5f, 20.0f }; }

bool Knob::onRing (juce::Point<float> p) const
{
    const float d = p.getDistanceFrom (knobCentre());
    return d > 16.5f && d < 24.0f && std::abs (ctx.view.modDepth.empty() ? 0.0f : ctx.view.modDepth[(size_t) index]) > 1.0e-4f;
}

void Knob::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    const auto& s = ctx.specs[(size_t) index];
    // While a session change animates this knob, draw the in-between value; otherwise the slider's.
    const float plain = ctx.animating (index) ? ctx.view.value (index) : (float) getValue();
    const float v = norm (s, plain);
    const bool pend = ctx.view.hasPending (index);
    const float p = pend ? norm (s, ctx.view.pending[(size_t) index]) : kNaN;
    const float m = index < (int) ctx.view.modDepth.size() ? ctx.view.modDepth[(size_t) index] : 0.0f;
    const bool outline = (ctx.view.modDragActive && s.modulatable) || dropHover;
    paintKnob (g, t, knobCentre(), 40.0f / 44.0f, v, p, m, outline);

    g.setFont (fonts::barlow (11.0f));
    g.setColour (t.muted);
    g.drawText (label, juce::Rectangle<float> (0.0f, 41.0f, (float) getWidth(), 14.0f), juce::Justification::centred, false);
    g.setFont (fonts::barlow (12.0f, pend ? fonts::Weight::Medium : fonts::Weight::Regular));
    g.setColour (pend ? t.red : t.ink);
    const bool learning = ctx.proc.getMidiLearnTarget() == index;
    g.drawText (learning ? juce::String ("Learn CC") : formatValue (s, pend ? ctx.view.pending[(size_t) index] : plain),
                juce::Rectangle<float> (0.0f, 55.0f, (float) getWidth(), 15.0f), juce::Justification::centred, false);
}

//==============================================================================
void addMidiLearnItems (juce::PopupMenu& menu, UiContext& ctx, int index)
{
    menu.addSeparator();
    const int cc = ctx.proc.getMidiCcFor (index);
    if (ctx.proc.getMidiLearnTarget() == index)
        menu.addItem (kMenuMidiLearnCancel, "Cancel MIDI learn");
    else
        menu.addItem (kMenuMidiLearn, cc >= 0 ? "MIDI learn (now CC " + juce::String (cc) + ")" : juce::String ("MIDI learn"));
    if (cc >= 0)
        menu.addItem (kMenuMidiForget, "Forget MIDI (CC " + juce::String (cc) + ")");
}

bool handleMidiLearnItem (UiContext& ctx, int index, int result)
{
    switch (result)
    {
        case kMenuMidiLearn:       ctx.proc.startMidiLearn (index); return true;
        case kMenuMidiLearnCancel: ctx.proc.cancelMidiLearn(); return true;
        case kMenuMidiForget:      ctx.proc.forgetMidi (index); return true;
        default: return false;
    }
}

void showMidiLearnMenu (juce::Component& target, UiContext& ctx, int index)
{
    juce::PopupMenu menu;
    menu.addSectionHeader (fullLabel (ctx.specs[(size_t) index]));
    menu.addItem (1, "Reset to default");
    addMidiLearnItems (menu, ctx, index);
    juce::Component::SafePointer<juce::Component> safe (&target);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&target), [safe, &ctx, index] (int r)
    {
        if (safe == nullptr || r == 0)
            return;
        if (r == 1)
            ctx.setValue (index, ctx.specs[(size_t) index].defaultValue);
        else
            handleMidiLearnItem (ctx, index, r);
        safe->repaint();
    });
}

void Knob::mouseMove (const juce::MouseEvent& e)
{
    setMouseCursor (onRing (e.position) ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
    juce::Slider::mouseMove (e);
}

void Knob::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    ctx.stopAnimation (index);
    juce::Slider::mouseWheelMove (e, w);
}

void Knob::mouseDown (const juce::MouseEvent& e)
{
    // The user wins: grabbing a knob mid-animation stops it where the value really is.
    ctx.stopAnimation (index);
    if (e.mods.isPopupMenu())
    {
        showMenu();
        return;
    }
    if (onRing (e.position))
    {
        ringSlot = ctx.routes.lastSlotFor (ctx.view.values, index);
        if (ringSlot >= 0)
        {
            ringStartAmount = ctx.view.actual (ctx.routes.slots()[(size_t) ringSlot].amount);
            return;
        }
    }
    ringSlot = -1;
    juce::Slider::mouseDown (e);
}

void Knob::mouseDrag (const juce::MouseEvent& e)
{
    if (ringSlot >= 0)
    {
        // Drag up or down for depth; past zero it goes negative.
        const float amount = juce::jlimit (-1.0f, 1.0f, ringStartAmount - (float) e.getDistanceFromDragStartY() / 150.0f);
        ctx.applyChanges (ctx.routes.setAmount (ringSlot, amount));
        repaint();
        return;
    }
    if (! e.mods.isPopupMenu())
        juce::Slider::mouseDrag (e);
}

void Knob::mouseUp (const juce::MouseEvent& e)
{
    if (ringSlot >= 0)
    {
        ringSlot = -1;
        return;
    }
    if (! e.mods.isPopupMenu())
        juce::Slider::mouseUp (e);
}

void Knob::showMenu()
{
    const auto& s = ctx.specs[(size_t) index];
    juce::PopupMenu menu;
    menu.addSectionHeader (fullLabel (s));
    menu.addItem (1, "Reset to default");
    std::vector<Route> mine;
    for (const auto& r : ctx.routes.active (ctx.view.values))
        if (r.destParam == index)
            mine.push_back (r);
    if (! mine.empty())
    {
        menu.addSeparator();
        for (size_t i = 0; i < mine.size(); ++i)
        {
            juce::PopupMenu sub;
            sub.addItem (100 + (int) i * 10, "Invert depth");
            sub.addItem (102 + (int) i * 10, "Bipolar", true, mine[i].bipolar);
            juce::PopupMenu curves;
            const float c = mine[i].curve;
            curves.addItem (103 + (int) i * 10, "Linear", true, std::abs (c) < 1.0e-3f);
            curves.addItem (104 + (int) i * 10, "Rises late (+50%)", true, std::abs (c - 0.5f) < 1.0e-3f);
            curves.addItem (105 + (int) i * 10, "Rises early (-50%)", true, std::abs (c + 0.5f) < 1.0e-3f);
            sub.addSubMenu ("Curve", curves);
            sub.addItem (101 + (int) i * 10, "Remove");
            const int pct = (int) std::lround (mine[i].amount * 100.0f);
            menu.addSubMenu (mine[i].source + "  " + (pct > 0 ? "+" : "") + juce::String (pct) + "%", sub);
        }
    }
    if (s.modulatable)
        menu.addItem (2, "Open mod matrix");
    addMidiLearnItems (menu, ctx, index);
    juce::Component::SafePointer<Knob> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [safe, mine] (int r)
    {
        if (safe == nullptr || r == 0)
            return;
        auto& self = *safe;
        if (r == 1)
            self.ctx.setValue (self.index, self.ctx.specs[(size_t) self.index].defaultValue);
        else if (handleMidiLearnItem (self.ctx, self.index, r))
            ;
        else if (r == 2 && self.ctx.openModMatrix)
            self.ctx.openModMatrix();
        else if (r >= 100)
        {
            const auto& route = mine[(size_t) ((r - 100) / 10)];
            const auto& routes = self.ctx.routes;
            switch ((r - 100) % 10)
            {
                case 0: self.ctx.applyChanges (routes.setAmount (route.slot, -route.amount)); break;
                case 2: self.ctx.applyChanges (routes.setBipolar (route.slot, ! route.bipolar)); break;
                case 3: self.ctx.applyChanges (routes.setCurve (route.slot, 0.0f)); break;
                case 4: self.ctx.applyChanges (routes.setCurve (route.slot, 0.5f)); break;
                case 5: self.ctx.applyChanges (routes.setCurve (route.slot, -0.5f)); break;
                default: self.ctx.applyChanges (routes.remove (route.slot)); break;
            }
        }
        self.repaint();
    });
}

bool Knob::isInterestedInDragSource (const SourceDetails& d)
{
    return d.description.toString().startsWith (kModDragPrefix) && ctx.routes.canModulate (index);
}

void Knob::itemDragEnter (const SourceDetails&)
{
    dropHover = true;
    repaint();
}

void Knob::itemDragExit (const SourceDetails&)
{
    dropHover = false;
    repaint();
}

void Knob::itemDropped (const SourceDetails& d)
{
    dropHover = false;
    const auto source = d.description.toString().fromFirstOccurrenceOf (kModDragPrefix, false, false);
    // A dropped route starts at +25% of the knob's range.
    ctx.applyChanges (ctx.routes.addRoute (ctx.view.values, source, index, 0.25f));
    repaint();
}

//==============================================================================
MenuLabel::MenuLabel (UiContext& c, int paramIndex, float fontPx, juce::Justification j)
    : ctx (c), index (paramIndex), px (fontPx), just (j),
      attachment (*ctx.param (paramIndex), [this] (float) { repaint(); }, nullptr)
{
    attachment.sendInitialUpdate();
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTooltip (juce::String (ctx.specs[(size_t) index].description));
}

float MenuLabel::idealWidth() const
{
    return textWidth (fonts::barlow (px), text()) + 2.0f;
}

juce::String MenuLabel::text() const
{
    const float v = ctx.view.shown (index);
    if (textFor)
        if (auto custom = textFor ((int) std::lround (v)); custom.isNotEmpty())
            return custom;
    return formatValue (ctx.specs[(size_t) index], v);
}

void MenuLabel::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    const bool pend = ctx.view.hasPending (index);
    const auto text = this->text();
    const auto font = fonts::barlow (px);
    const float w = juce::jmin ((float) getWidth(), textWidth (font, text) + 1.0f);
    auto r = getLocalBounds().toFloat();
    float x = r.getX();
    if (just.testFlags (juce::Justification::right))
        x = r.getRight() - w;
    else if (just.testFlags (juce::Justification::horizontallyCentred))
        x = r.getCentreX() - w * 0.5f;
    const auto col = pend ? t.red : t.ink;
    g.setColour (col);
    g.setFont (font);
    const float baselineBox = r.getCentreY() + px * 0.5f + 1.0f;
    g.drawText (text, juce::Rectangle<float> (x, r.getCentreY() - px * 0.7f, w + 2.0f, px * 1.4f), juce::Justification::centredLeft, true);
    g.fillRect (x, juce::jmin (baselineBox, r.getBottom() - 1.0f), w, 1.0f);
}

void MenuLabel::mouseUp (const juce::MouseEvent& e)
{
    if (! getLocalBounds().contains (e.getPosition()))
        return;
    if (e.mods.isPopupMenu())
    {
        showMidiLearnMenu (*this, ctx, index);
        return;
    }
    const auto& s = ctx.specs[(size_t) index];
    juce::PopupMenu menu;
    ctx.stopAnimation (index);
    const int cur = (int) std::lround (ctx.view.actual (index));
    for (size_t i = 0; i < s.choices.size(); ++i)
        menu.addItem ((int) i + 1, s.choices[i], true, (int) i == cur);
    if (extraItems)
        extraItems (menu);
    juce::Component::SafePointer<MenuLabel> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMinimumWidth (getWidth()), [safe] (int r)
    {
        if (safe == nullptr || r == 0)
            return;
        if (r >= 1000)
        {
            if (safe->onExtraItem)
                safe->onExtraItem (r);
            return;
        }
        safe->attachment.setValueAsCompleteGesture ((float) (r - 1));
    });
}

//==============================================================================
OnSquare::OnSquare (UiContext& c, int paramIndex, float sz)
    : ctx (c), index (paramIndex), size (sz), attachment (*ctx.param (paramIndex), [this] (float) { repaint(); }, nullptr)
{
    attachment.sendInitialUpdate();
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTooltip (juce::String (ctx.specs[(size_t) index].description));
}

bool OnSquare::isOn() const { return ctx.view.value (index) > 0.5f; }

void OnSquare::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    const bool on = isOn();
    const bool pend = ctx.view.hasPending (index);
    const bool willBeOn = pend && ctx.view.pending[(size_t) index] > 0.5f;
    auto r = juce::Rectangle<float> (size, size).withCentre (getLocalBounds().toFloat().getCentre());
    r = r.withPosition (std::round (r.getX()), std::round (r.getY()));
    if (willBeOn)
        g.setColour (t.red);
    else
        g.setColour (on && ! pend ? t.ink : juce::Colours::transparentBlack);
    g.fillRect (r);
    g.setColour (pend && ! willBeOn ? t.red : t.ink);
    g.drawRect (r, 1.0f);
}

void OnSquare::mouseUp (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
        showMidiLearnMenu (*this, ctx, index);
    else if (getLocalBounds().contains (e.getPosition()))
    {
        ctx.stopAnimation (index);
        attachment.setValueAsCompleteGesture (ctx.view.actual (index) > 0.5f ? 0.0f : 1.0f);
    }
}

//==============================================================================
MenuCell::MenuCell (UiContext& c, int paramIndex, juce::String l)
    : ctx (c), index (paramIndex), label (std::move (l)), menu (c, paramIndex, 13.0f, juce::Justification::centred)
{
    addAndMakeVisible (menu);
}

void MenuCell::resized() { menu.setBounds (0, 10, getWidth(), 22); }

void MenuCell::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    g.setFont (fonts::barlow (11.0f));
    g.setColour (t.muted);
    g.drawText (label, juce::Rectangle<float> (0.0f, 41.0f, (float) getWidth(), 14.0f), juce::Justification::centred, false);
}

//==============================================================================
ToggleCell::ToggleCell (UiContext& c, int paramIndex, juce::String l)
    : ctx (c), index (paramIndex), label (std::move (l)), attachment (*ctx.param (paramIndex), [this] (float) { repaint(); }, nullptr)
{
    attachment.sendInitialUpdate();
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTooltip (juce::String (ctx.specs[(size_t) index].description));
}

void ToggleCell::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    const bool pend = ctx.view.hasPending (index);
    const bool on = ctx.view.shown (index) > 0.5f;
    auto sq = juce::Rectangle<float> (12.0f, 12.0f).withCentre ({ std::round (getWidth() * 0.5f) + 0.5f, 20.5f });
    g.setColour (on ? (pend ? t.red : t.ink) : juce::Colours::transparentBlack);
    g.fillRect (sq);
    g.setColour (pend ? t.red : t.ink);
    g.drawRect (sq, 1.0f);
    g.setFont (fonts::barlow (11.0f));
    g.setColour (t.muted);
    g.drawText (label, juce::Rectangle<float> (0.0f, 41.0f, (float) getWidth(), 14.0f), juce::Justification::centred, false);
    g.setFont (fonts::barlow (12.0f));
    g.setColour (pend ? t.red : t.ink);
    g.drawText (on ? "On" : "Off", juce::Rectangle<float> (0.0f, 55.0f, (float) getWidth(), 15.0f), juce::Justification::centred, false);
}

void ToggleCell::mouseUp (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
        showMidiLearnMenu (*this, ctx, index);
    else if (getLocalBounds().contains (e.getPosition()))
    {
        ctx.stopAnimation (index);
        attachment.setValueAsCompleteGesture (ctx.view.actual (index) > 0.5f ? 0.0f : 1.0f);
    }
}

//==============================================================================
std::unique_ptr<juce::Component> SlotCell::make (UiContext& ctx, int param, const juce::String& label)
{
    switch (kindFor (ctx.specs[(size_t) param]))
    {
        case ControlKind::Menu:   return std::make_unique<MenuCell> (ctx, param, label);
        case ControlKind::Toggle: return std::make_unique<ToggleCell> (ctx, param, label);
        case ControlKind::Knob:   break;
    }
    return std::make_unique<Knob> (ctx, param, label);
}

SlotCell::SlotCell (UiContext& c, const Slot& slot) : ctx (c), s (slot)
{
    main = make (ctx, s.param, s.label);
    addAndMakeVisible (*main);
    if (s.altParam >= 0)
    {
        alt = make (ctx, s.altParam, s.label);
        addChildComponent (*alt);
    }
    if (s.enableParam >= 0)
    {
        enable = std::make_unique<OnSquare> (ctx, s.enableParam, 7.0f);
        addAndMakeVisible (*enable);
    }
    update();
}

void SlotCell::resized()
{
    const auto r = getLocalBounds().withSizeKeepingCentre (juce::jmin (getWidth(), Knob::cellWidth), getHeight());
    main->setBounds (r);
    if (alt)
        alt->setBounds (r);
    if (enable)
        enable->setBounds (r.getX(), 0, 12, 12);
}

void SlotCell::update()
{
    if (alt)
    {
        const bool useAlt = s.altWhenValue >= 0 ? (int) std::lround (ctx.view.shown (s.altWhen)) == s.altWhenValue
                                                : ctx.view.shown (s.altWhen) > 0.5f;
        main->setVisible (! useAlt);
        alt->setVisible (useAlt);
    }
    for (auto* c : { main.get(), alt.get(), static_cast<juce::Component*> (enable.get()) })
        if (c != nullptr && c->isVisible())
            c->repaint();
}

} // namespace autosynth::ui
