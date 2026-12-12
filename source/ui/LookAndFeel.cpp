#include "ui/LookAndFeel.h"

#include <tuple>

#include "ui/Fonts.h"

namespace autosynth::ui
{

LookAndFeel::LookAndFeel()
{
    setTheme (Theme::light());
}

void LookAndFeel::setTheme (const Theme& t)
{
    current = &t;
    using namespace juce;
    setColour (ResizableWindow::backgroundColourId, t.paper);
    setColour (DocumentWindow::backgroundColourId, t.paper);
    setColour (TextButton::buttonColourId, Colours::transparentBlack);
    setColour (TextButton::buttonOnColourId, t.ink);
    setColour (TextButton::textColourOffId, t.ink);
    setColour (TextButton::textColourOnId, t.paper);
    setColour (Label::textColourId, t.ink);
    setColour (TextEditor::textColourId, t.ink);
    setColour (TextEditor::backgroundColourId, Colours::transparentBlack);
    setColour (TextEditor::outlineColourId, Colours::transparentBlack);
    setColour (TextEditor::focusedOutlineColourId, Colours::transparentBlack);
    setColour (TextEditor::highlightColourId, t.fill);
    setColour (TextEditor::highlightedTextColourId, t.ink);
    setColour (CaretComponent::caretColourId, t.ink);
    setColour (PopupMenu::backgroundColourId, t.paper);
    setColour (PopupMenu::textColourId, t.ink);
    setColour (PopupMenu::highlightedBackgroundColourId, t.ink);
    setColour (PopupMenu::highlightedTextColourId, t.paper);
    setColour (ScrollBar::thumbColourId, t.rule);
    setColour (TooltipWindow::backgroundColourId, t.paper);
    setColour (TooltipWindow::textColourId, t.text2);
    setColour (TooltipWindow::outlineColourId, t.ink);
    setColour (AlertWindow::backgroundColourId, t.paper);
    setColour (AlertWindow::textColourId, t.ink);
    setColour (AlertWindow::outlineColourId, t.ink);
    setColour (ListBox::backgroundColourId, t.paper);
    setColour (Slider::textBoxTextColourId, t.ink);
    setColour (ComboBox::textColourId, t.ink);
    setColour (ComboBox::backgroundColourId, Colours::transparentBlack);
    setColour (ComboBox::outlineColourId, t.rule);
    setColour (ToggleButton::textColourId, t.ink);
}

juce::Typeface::Ptr LookAndFeel::getTypefaceForFont (const juce::Font& f)
{
    const auto style = f.getTypefaceStyle();
    if (f.isBold() || style.containsIgnoreCase ("semi") || style.containsIgnoreCase ("bold"))
        return fonts::typeface (fonts::Weight::SemiBold);
    if (style.containsIgnoreCase ("medium"))
        return fonts::typeface (fonts::Weight::Medium);
    return fonts::typeface (fonts::Weight::Regular);
}

void LookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool highlighted, bool down)
{
    const auto& t = *current;
    auto r = b.getLocalBounds().toFloat();
    const bool primary = (bool) b.getProperties().getWithDefault ("primary", false);
    const bool red = (bool) b.getProperties().getWithDefault ("red", false);
    const bool selected = b.getToggleState() && b.getClickingTogglesState();
    const float alpha = b.isEnabled() ? 1.0f : 0.35f;
    if (primary || selected)
    {
        g.setColour (t.ink.withMultipliedAlpha (alpha * (down ? 0.85f : 1.0f)));
        g.fillRect (r);
        return;
    }
    if (down || (highlighted && b.isEnabled()))
    {
        g.setColour (t.fill);
        g.fillRect (r);
    }
    const bool inkBorder = (bool) b.getProperties().getWithDefault ("inkBorder", false);
    const bool noBorder = (bool) b.getProperties().getWithDefault ("noBorder", false);
    if (noBorder)
        return;
    g.setColour ((red ? t.red : (inkBorder ? t.ink : t.rule)).withMultipliedAlpha (alpha));
    g.drawRect (r, 1.0f);
}

juce::Font LookAndFeel::getTextButtonFont (juce::TextButton& b, int)
{
    const float px = (float) b.getProperties().getWithDefault ("fontPx", 13.0);
    const bool primary = (bool) b.getProperties().getWithDefault ("primary", false);
    return fonts::barlow (px, primary ? fonts::Weight::SemiBold : fonts::Weight::Regular);
}

void LookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool)
{
    const auto& t = *current;
    const bool primary = (bool) b.getProperties().getWithDefault ("primary", false);
    const bool red = (bool) b.getProperties().getWithDefault ("red", false);
    const bool selected = b.getToggleState() && b.getClickingTogglesState();
    const bool secondaryText = (bool) b.getProperties().getWithDefault ("text2", false);
    auto c = (primary || selected) ? t.paper : (red ? t.red : (secondaryText ? t.text2 : t.ink));
    if (! b.isEnabled())
        c = c.withMultipliedAlpha (0.35f);
    g.setColour (c);
    g.setFont (getTextButtonFont (b, b.getHeight()));
    auto area = b.getLocalBounds();
    if ((bool) b.getProperties().getWithDefault ("waveIcon", false))
    {
        area.reduce (10, 0);
        // The mockup's audio glyph (24-unit grid, 1.5 stroke) at 14 px, left of the text.
        auto icon = area.removeFromLeft (14).withSizeKeepingCentre (14, 14).toFloat();
        area.removeFromLeft (6);
        juce::Path p;
        p.startNewSubPath (3, 12); p.lineTo (5, 12);
        for (auto [x, y0, y1] : { std::tuple { 7.0f, 8.0f, 16.0f }, { 11.0f, 5.0f, 19.0f }, { 15.0f, 9.0f, 15.0f }, { 19.0f, 11.0f, 13.0f } })
        {
            p.startNewSubPath (x, y0);
            p.lineTo (x, y1);
        }
        const float k = icon.getWidth() / 24.0f;
        g.strokePath (p, juce::PathStrokeType (1.5f * k), juce::AffineTransform::scale (k).translated (icon.getX(), icon.getY()));
        g.drawText (b.getButtonText(), area, juce::Justification::centredLeft, true);
        return;
    }
    g.drawText (b.getButtonText(), area, juce::Justification::centred, true);
}

void LookAndFeel::fillTextEditorBackground (juce::Graphics&, int, int, juce::TextEditor&) {}
void LookAndFeel::drawTextEditorOutline (juce::Graphics& g, int w, int h, juce::TextEditor& e)
{
    if ((bool) e.getProperties().getWithDefault ("underline", false))
    {
        g.setColour (e.hasKeyboardFocus (true) ? current->ink : current->rule);
        g.fillRect (0, h - 1, w, 1);
    }
}

void LookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int w, int h)
{
    g.fillAll (current->paper);
    g.setColour (current->ink);
    g.drawRect (0, 0, w, h, 1);
}

juce::Font LookAndFeel::getPopupMenuFont() { return fonts::barlow (13.0f); }

void LookAndFeel::getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int, int& idealWidth, int& idealHeight)
{
    if (isSeparator)
    {
        idealWidth = 50;
        idealHeight = 9;
        return;
    }
    idealHeight = 26;
    idealWidth = (int) textWidth (getPopupMenuFont(), text) + 44;
}

void LookAndFeel::drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator, bool isActive,
                                     bool isHighlighted, bool isTicked, bool hasSubMenu, const juce::String& text,
                                     const juce::String&, const juce::Drawable*, const juce::Colour* textColour)
{
    const auto& t = *current;
    if (isSeparator)
    {
        g.setColour (t.rule);
        g.fillRect (area.getX() + 8, area.getCentreY(), area.getWidth() - 16, 1);
        return;
    }
    auto r = area;
    if (isHighlighted && isActive)
    {
        g.setColour (t.ink);
        g.fillRect (r);
    }
    auto c = isHighlighted && isActive ? t.paper : (textColour != nullptr ? *textColour : t.ink);
    if (! isActive)
        c = t.faint;
    g.setColour (c);
    g.setFont (getPopupMenuFont());
    auto textArea = r.reduced (12, 0).withTrimmedLeft (12);
    if (isTicked)
        g.fillRect (juce::Rectangle<float> (7.0f, 4.0f).withCentre ({ (float) r.getX() + 12.0f, (float) r.getCentreY() }));
    if (hasSubMenu)
    {
        juce::Path p;
        const float x = (float) r.getRight() - 14.0f, y = (float) r.getCentreY();
        p.startNewSubPath (x, y - 4.0f);
        p.lineTo (x + 4.0f, y);
        p.lineTo (x, y + 4.0f);
        g.strokePath (p, juce::PathStrokeType (1.0f));
    }
    g.drawFittedText (text, textArea, juce::Justification::centredLeft, 1);
}

juce::Rectangle<int> LookAndFeel::getTooltipBounds (const juce::String& tipText, juce::Point<int> screenPos, juce::Rectangle<int> parentArea)
{
    const auto font = fonts::barlow (13.0f);
    const int w = juce::jmin (320, (int) textWidth (font, tipText) + 20);
    juce::AttributedString s;
    s.append (tipText, font, current->text2);
    juce::TextLayout tl;
    tl.createLayout (s, (float) w - 20.0f);
    const int h = (int) tl.getHeight() + 14;
    return juce::Rectangle<int> (screenPos.x > parentArea.getCentreX() ? screenPos.x - (w + 12) : screenPos.x + 24,
                                 screenPos.y > parentArea.getCentreY() ? screenPos.y - (h + 6) : screenPos.y + 6, w, h)
        .constrainedWithin (parentArea);
}

void LookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& text, int width, int height)
{
    g.fillAll (current->paper);
    g.setColour (current->ink);
    g.drawRect (0, 0, width, height, 1);
    juce::AttributedString s;
    s.append (text, fonts::barlow (13.0f), current->text2);
    juce::TextLayout tl;
    tl.createLayout (s, (float) width - 20.0f);
    tl.draw (g, { 10.0f, 7.0f, (float) width - 20.0f, (float) height - 14.0f });
}

void LookAndFeel::drawScrollbar (juce::Graphics& g, juce::ScrollBar&, int x, int y, int width, int height, bool vertical,
                                 int thumbStart, int thumbSize, bool, bool)
{
    g.setColour (current->rule);
    if (vertical)
        g.fillRect (x + width - 3, y + thumbStart, 2, thumbSize);
    else
        g.fillRect (x + thumbStart, y + height - 3, thumbSize, 2);
}

void LookAndFeel::drawAlertBox (juce::Graphics& g, juce::AlertWindow& w, const juce::Rectangle<int>& textArea, juce::TextLayout& layout)
{
    g.fillAll (current->paper);
    g.setColour (current->ink);
    g.drawRect (w.getLocalBounds(), 1);
    layout.draw (g, textArea.toFloat());
}

juce::Font LookAndFeel::getAlertWindowTitleFont() { return fonts::barlow (17.0f, fonts::Weight::Medium); }
juce::Font LookAndFeel::getAlertWindowMessageFont() { return fonts::barlow (14.0f); }
juce::Font LookAndFeel::getAlertWindowFont() { return fonts::barlow (13.0f); }

void LookAndFeel::drawCornerResizer (juce::Graphics& g, int w, int h, bool, bool)
{
    g.setColour (current->rule);
    for (int i = 1; i <= 2; ++i)
        g.drawLine ((float) w - 4.0f * (float) i - 2.0f, (float) h - 2.0f, (float) w - 2.0f, (float) h - 4.0f * (float) i - 2.0f, 1.0f);
}

void LookAndFeel::drawCallOutBoxBackground (juce::CallOutBox& box, juce::Graphics& g, const juce::Path&, juce::Image&)
{
    const auto r = box.getLocalBounds().toFloat();
    g.setColour (current->paper);
    g.fillRect (r);
    g.setColour (current->ink);
    g.drawRect (r, 1.0f);
}

//==============================================================================
float textWidth (const juce::Font& font, const juce::String& text)
{
    return juce::GlyphArrangement::getStringWidth (font, text);
}

float trackedTextWidth (const juce::String& text, juce::Font font, float trackingEm)
{
    return textWidth (font, text) + trackingEm * font.getHeightInPoints() * (float) juce::jmax (0, text.length() - 1);
}

void drawTrackedText (juce::Graphics& g, const juce::String& text, juce::Font font, float trackingEm, juce::Rectangle<float> area,
                      juce::Justification j)
{
    const float w = trackedTextWidth (text, font, trackingEm);
    float x = area.getX();
    if (j.testFlags (juce::Justification::horizontallyCentred))
        x = area.getCentreX() - w * 0.5f;
    else if (j.testFlags (juce::Justification::right))
        x = area.getRight() - w;
    const float extra = trackingEm * font.getHeightInPoints();
    g.setFont (font);
    for (int i = 0; i < text.length(); ++i)
    {
        const auto ch = juce::String::charToString (text[i]);
        g.drawText (ch, juce::Rectangle<float> (x, area.getY(), 40.0f, area.getHeight()), juce::Justification::centredLeft, false);
        x += textWidth (font, ch) + extra;
    }
}

void drawSectionLabel (juce::Graphics& g, const Theme& t, const juce::String& text, juce::Rectangle<float> area, juce::Justification j)
{
    g.setColour (t.ink);
    drawTrackedText (g, text.toUpperCase(), fonts::barlow (12.0f, fonts::Weight::SemiBold), 0.08f, area, j);
}

} // namespace autosynth::ui
