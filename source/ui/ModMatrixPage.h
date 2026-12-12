#pragma once

// The mod matrix view: a ruled table of routes (Source in blue, Destination, Amount as a bipolar
// hairline bar with a centre tick, Scaled by, Curve, On, Added by). Same routes as the blue arcs
// on the knobs; edits in either place write the mod{n}_* parameters.
//
// Also: the generated "More controls" page for parameters without a designed slot.

#include "ui/Controls.h"

namespace autosynth::ui
{

class ModMatrixPage final : public juce::Component
{
public:
    explicit ModMatrixPage (UiContext& ctx);
    ~ModMatrixPage() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void update();

    class Table;

private:
    UiContext& ctx;
    std::unique_ptr<Table> table;
    juce::Viewport viewport;
    std::unique_ptr<juce::TextButton> add, close;
    juce::Rectangle<int> titleArea, headArea;
};

class MorePage final : public juce::Component
{
public:
    explicit MorePage (UiContext& ctx);
    ~MorePage() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void update();

private:
    struct Content;
    UiContext& ctx;
    std::unique_ptr<Content> content;
    juce::Viewport viewport;
    std::unique_ptr<juce::TextButton> close;
};

} // namespace autosynth::ui
