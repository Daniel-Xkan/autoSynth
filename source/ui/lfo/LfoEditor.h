#pragma once

// The drawable LFO shape editor: full window over the synth, opened from an LFO's graph. It
// follows the wavetable editor's design (docs/design/wavetable-editor): header (back, shape name,
// undo / redo, Dark/Light, Cancel, Done), the draw toolbar (Freehand | Line | Curve, snap), the
// draw canvas (the reusable DrawCanvas, bipolar -1..1 over one cycle), the START FROM and SHAPE
// rows; on the right the LFO's own settings and "Hold to play C3".
//
// The shape is a curve (points with a bend per segment). Freehand and Line strokes are fitted
// with points when they change the shape. Every edit is heard live (the LFO switches to Custom
// at the first edit); Cancel restores the shape and the shape option from when it opened, Done
// keeps them.

#include "dsp/LfoShapes.h"
#include "ui/Controls.h"
#include "ui/draw/DrawCanvas.h"
#include "ui/wavetable/WavetablePanels.h"

namespace autosynth::ui
{

class LfoEditor final : public juce::Component, private juce::Timer
{
public:
    LfoEditor (UiContext& ctx, int lfoIndex);
    ~LfoEditor() override;

    int lfo() const noexcept { return lfoIndex; }
    DrawCanvas& canvas() noexcept { return *drawCanvas; }
    const LfoShapeData& shape() const noexcept { return current; }

    // Replaces the shape (one undo step), as a START FROM button does.
    void startFrom (int shapeOption);
    // Applies a shape as one edit (tests and the canvas use it).
    void setShape (const LfoShapeData& s, bool undoable = true);
    bool undo();
    bool redo();
    void cancel();  // restore and close
    void done();    // keep and close
    void update();

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;

    static constexpr int kHeader = 52, kToolbar = 48, kAside = 340;

private:
    class HoldButton;
    void timerCallback() override;
    void push();             // current shape onto the undo stack
    void apply();            // current shape to the processor (and the LFO to Custom)
    void showCanvasShape();  // current shape onto the canvas
    void showSnapMenu (bool across);
    juce::String hintText() const;

    UiContext& ctx;
    int lfoIndex;
    ThemeFn themeFn;
    LfoShapeData current, original;
    float originalOption = 0.0f;
    int shapeParam = -1;
    std::vector<LfoShapeData> undoStack, redoStack;

    juce::Rectangle<int> backArea, nameCell;
    juce::TextEditor nameEditor;
    std::unique_ptr<juce::TextButton> undoButton, redoButton, themeButton, cancelButton, doneButton;

    std::unique_ptr<Segmented> tools;
    juce::Rectangle<int> snapLabel, acrossArea, upDownArea;
    std::unique_ptr<DrawCanvas> drawCanvas;
    juce::Rectangle<int> canvasFooter;

    juce::OwnedArray<juce::TextButton> startButtons, shapeButtons;
    std::vector<int> startOptions;
    juce::Rectangle<int> startRow, shapeRow;

    juce::Rectangle<int> asideArea, asideHeader, settingsArea, holdArea, noteArea;
    juce::OwnedArray<SlotCell> cells;
    std::unique_ptr<HoldButton> holdButton;
};

} // namespace autosynth::ui
