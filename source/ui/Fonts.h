#pragma once

// Barlow (OFL, resources/fonts) embedded as binary data: the only typeface in the UI.
// Sizes are CSS pixels (em size), matching the mockups. Numbers use tabular figures.

#include <juce_graphics/juce_graphics.h>

namespace autosynth::ui::fonts
{

enum class Weight
{
    Regular,  // 400
    Medium,   // 500
    SemiBold  // 600
};

juce::Typeface::Ptr typeface (Weight w);
juce::Font barlow (float px, Weight w = Weight::Regular);
// Section label: 12 px, 600, tracking 0.08 em (callers upper-case the text).
juce::Font sectionLabel();

} // namespace autosynth::ui::fonts
