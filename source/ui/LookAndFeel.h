#pragma once

// The plain architectural-drawing look: paper ground, ink hairlines, Barlow only, square
// corners (2 px at most), colour only for meaning. Colours come from the Theme tokens and are
// re-applied when the header switches between light and dark.

#include "ui/Theme.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace autosynth::ui
{

class LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();

    void setTheme (const Theme& t);
    const Theme& theme() const noexcept { return *current; }

    juce::Typeface::Ptr getTypefaceForFont (const juce::Font&) override;

    // Buttons: hairline border, no fill; "primary" buttons (property "primary" = true) are ink
    // with paper text. A button with property "red" = true uses the red token (Show proposal).
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;

    void fillTextEditorBackground (juce::Graphics&, int w, int h, juce::TextEditor&) override;
    void drawTextEditorOutline (juce::Graphics&, int w, int h, juce::TextEditor&) override;

    void drawPopupMenuBackground (juce::Graphics&, int w, int h) override;
    void drawPopupMenuItem (juce::Graphics&, const juce::Rectangle<int>& area, bool isSeparator, bool isActive, bool isHighlighted,
                            bool isTicked, bool hasSubMenu, const juce::String& text, const juce::String& shortcutKeyText,
                            const juce::Drawable* icon, const juce::Colour* textColour) override;
    juce::Font getPopupMenuFont() override;
    void getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int standardMenuItemHeight, int& idealWidth,
                                    int& idealHeight) override;
    int getPopupMenuBorderSize() override { return 1; }

    juce::Rectangle<int> getTooltipBounds (const juce::String& tipText, juce::Point<int> screenPos, juce::Rectangle<int> parentArea) override;
    void drawTooltip (juce::Graphics&, const juce::String& text, int width, int height) override;

    void drawScrollbar (juce::Graphics&, juce::ScrollBar&, int x, int y, int width, int height, bool isScrollbarVertical,
                        int thumbStartPosition, int thumbSize, bool isMouseOver, bool isMouseDown) override;
    int getDefaultScrollbarWidth() override { return 8; }

    void drawAlertBox (juce::Graphics&, juce::AlertWindow&, const juce::Rectangle<int>& textArea, juce::TextLayout&) override;
    juce::Font getAlertWindowTitleFont() override;
    juce::Font getAlertWindowMessageFont() override;
    juce::Font getAlertWindowFont() override;

    void drawCornerResizer (juce::Graphics&, int w, int h, bool isMouseOver, bool isMouseDragging) override;

    // Pop-overs (header voice settings): the content paints its own paper and ink hairline;
    // square, no arrow or shadow.
    void drawCallOutBoxBackground (juce::CallOutBox&, juce::Graphics&, const juce::Path&, juce::Image&) override {}
    int getCallOutBoxBorderSize (const juce::CallOutBox&) override { return 0; }
    float getCallOutBoxCornerSize (const juce::CallOutBox&) override { return 0.0f; }

private:
    const Theme* current = &Theme::light();
};

// Painting helpers shared by the pages.
void drawSectionLabel (juce::Graphics&, const Theme&, const juce::String& text, juce::Rectangle<float> area,
                       juce::Justification j = juce::Justification::centredLeft);
// Text with letter spacing in em (Barlow section labels use 0.08 em).
void drawTrackedText (juce::Graphics&, const juce::String& text, juce::Font font, float trackingEm, juce::Rectangle<float> area,
                      juce::Justification j);
float trackedTextWidth (const juce::String& text, juce::Font font, float trackingEm);
float textWidth (const juce::Font& font, const juce::String& text);

} // namespace autosynth::ui
