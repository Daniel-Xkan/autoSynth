#pragma once

// The synth side of the main window (left of the chat panel): oscillators and sub/noise,
// filters and the modulation source strip, and the effects band. Built from MainLayout, so
// sections and slots follow the parameter list.

#include "ui/Controls.h"

namespace autosynth::ui
{

// A designed section: on-square, title, optional header menu, a graph and a grid of slot cells.
class SectionPanel : public juce::Component
{
public:
    SectionPanel (UiContext& ctx, const Section& section);
    void paintOverChildren (juce::Graphics&) override {}
    void paint (juce::Graphics&) override;
    void update();
    // Lays out the header row and returns the area below it.
    juce::Rectangle<int> layoutHeader (juce::Rectangle<int> area);
    void layoutGrid (juce::Rectangle<int> area, int columns, int rowGap);

    const Section& section() const noexcept { return sec; }
    bool active() const;  // on, or a proposal turns it on

protected:
    UiContext& ctx;
    Section sec;
    std::unique_ptr<OnSquare> enable;
    std::unique_ptr<MenuLabel> menu;
    juce::OwnedArray<SlotCell> cells;
    juce::Rectangle<int> titleArea;
};

class MainPage final : public juce::Component, public juce::DragAndDropContainer
{
public:
    explicit MainPage (UiContext& ctx);
    ~MainPage() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void update();  // called by the editor's timer when values or proposal state change

    // Selected mod source (0..envelopes-1 = ENV, then LFOs) and effect tab.
    void selectSource (int i);
    void selectEffect (int i);
    // Oscillator panel's second row: unison (false) or FM / RM / sync (true). 0-based oscillator.
    void showOscModRow (int oscillator, bool on);
    int selectedEffect() const noexcept { return fxSel; }

    void dragOperationStarted (const juce::DragAndDropTarget::SourceDetails&) override;
    void dragOperationEnded (const juce::DragAndDropTarget::SourceDetails&) override;

    class OscPanel;
    class SubPanel;
    class FilterPanel;
    class ModPanel;
    class FxPanel;

private:
    UiContext& ctx;
    MainLayout layout;
    juce::OwnedArray<OscPanel> oscs;
    std::unique_ptr<SubPanel> sub;
    juce::OwnedArray<FilterPanel> filters;
    std::unique_ptr<ModPanel> mod;
    std::unique_ptr<FxPanel> fx;
    int fxSel = 0;
    int band1 = 0, band2 = 0;  // y of the hairlines
};

} // namespace autosynth::ui
