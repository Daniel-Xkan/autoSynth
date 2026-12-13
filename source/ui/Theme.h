#pragma once

#include <optional>

// Colour tokens from docs/design/DESIGN.md (plain architectural drawing: ink on paper).
// Colour carries meaning only: red = an AI proposal not yet applied, blue = modulation.
// Every control takes its colours from these tokens; a test checks them against DESIGN.md.

#include <juce_graphics/juce_graphics.h>

#include <utility>
#include <vector>

namespace autosynth::ui
{

struct Theme
{
    bool dark = false;
    juce::Colour paper, ink, text2, muted, faint, dim, rule, grid, fill, red, blue;

    static const Theme& light();
    static const Theme& darkTheme();
    static const Theme& get (bool dark) { return dark ? darkTheme() : light(); }

    // Token name (as in DESIGN.md) -> colour, in the table's order.
    std::vector<std::pair<juce::String, juce::Colour>> tokens() const;
};

// The user's theme choice, remembered between sessions
// (~/Library/Application Support/autoSynth/ui-settings.json).
struct UiPrefs
{
    bool dark = false;
    juce::String author;  // last author name typed when saving a preset
    // Controls jump instead of animating. Unset: follow the system's Reduce motion setting.
    std::optional<bool> reduceMotion;

    static juce::File defaultFile();
    static UiPrefs load (const juce::File& file = defaultFile());
    bool save (const juce::File& file = defaultFile()) const;
};

} // namespace autosynth::ui
