#pragma once

// A canvas for drawing a sampled shape with the mouse: Freehand, Line and Curve tools with a
// snap grid (across / up-down; hold Shift to ignore snap), an optional dashed "previous" shape
// and the grid of the design (major lines in rule colour every 4 divisions, minor lines in grid
// colour, the centre line in rule colour; the shape as a 2 px ink line; curve points as square
// handles, segment bend handles in blue).
//
// Reusable: it knows nothing about wavetables. It edits a vector of samples (any length, any
// range) and reports strokes through callbacks, so a drawable LFO can use it as it is.

#include "ui/Theme.h"
#include "ui/draw/DrawMath.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace autosynth::ui
{

class DrawCanvas : public juce::Component
{
public:
    enum class Tool
    {
        Freehand,
        Line,
        Curve
    };

    explicit DrawCanvas (std::function<const Theme&()> theme);

    // The shape being shown and edited (copied in; the canvas edits its own copy).
    void setSamples (const std::vector<float>& s);
    const std::vector<float>& samples() const noexcept { return data; }
    // A shape drawn dashed in the dim colour behind (e.g. the previous frame). Empty = none.
    void setGhost (std::vector<float> g) { ghost = std::move (g); repaint(); }

    void setTool (Tool t);
    Tool tool() const noexcept { return currentTool; }
    void setSnap (draw::Snap s) { snapGrid = s; repaint(); }
    draw::Snap snap() const noexcept { return snapGrid; }
    void setRange (draw::Range r) { range = r; repaint(); }
    // Grid shown when snap is off (divisions across / up-down).
    void setDefaultGrid (int across, int upDown) { gridAcross = across; gridUpDown = upDown; repaint(); }

    // The curve tool's points. Fitted to the shape when the curve tool is picked (or the shape is
    // replaced from outside while it is active).
    const draw::Curve& curve() const noexcept { return curveModel; }
    void setCurve (draw::Curve c);

    // Stroke callbacks: begin (mouse down), every change while dragging, end (mouse up).
    std::function<void()> onStrokeStart;
    std::function<void (const std::vector<float>&)> onChange;
    std::function<void()> onStrokeEnd;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;

    // Canvas <-> shape coordinates (x 0..1, y in range).
    juce::Point<float> toScreen (float x, float y) const;
    juce::Point<float> toShape (juce::Point<float> p) const;

private:
    draw::Snap activeSnap (const juce::MouseEvent& e) const;
    juce::Point<float> snapped (const juce::MouseEvent& e) const;
    void changed();
    void paintGrid (juce::Graphics&, const Theme&);
    juce::Path shapePath (const std::vector<float>& s) const;

    std::function<const Theme&()> themeFn;
    std::vector<float> data, ghost, beforeStroke;
    Tool currentTool = Tool::Curve;
    draw::Snap snapGrid;
    draw::Range range;
    int gridAcross = 16, gridUpDown = 8;
    draw::Curve curveModel;

    juce::Point<float> last, lineStart;
    int dragPoint = -1, dragHandle = -1, hoverPoint = -1, hoverHandle = -1, activeHandle = -1;
    bool stroking = false;
};

} // namespace autosynth::ui
