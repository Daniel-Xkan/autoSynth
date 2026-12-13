#pragma once

// Drawn LFO shapes: points with a bend per segment (the curve model of the drawing tools,
// draw::Curve), bipolar -1..1 over one cycle. The built-in drawn shapes (Duck, Pluck, Ramp Exp,
// Steps 4, Bounce) are LFO shape options; "Custom" plays the shape drawn in each LFO's editor,
// which is saved in the preset:
//   "lfo_shapes": { "lfo1": { "name": "Wobble", "points": [[0, 0], [0.25, 1], ...], "bends": [0.3, ...] } }

#include "dsp/DspUtils.h"
#include "ui/draw/DrawMath.h"

#include <juce_core/juce_core.h>

namespace autosynth
{

struct LfoShapeData
{
    juce::String name;
    draw::Curve curve;  // empty = none drawn (Custom plays the default shape)

    bool isValid() const noexcept { return curve.points.size() >= 2; }
    bool operator== (const LfoShapeData& o) const noexcept;
    bool operator!= (const LfoShapeData& o) const noexcept { return ! operator== (o); }
};

namespace lfo
{
// Names of the built-in drawn shapes (in shape-option order from dsp::kLfoFirstDrawn).
const juce::StringArray& drawnNames();
// The curve of a built-in drawn shape (0 .. kLfoNumDrawn - 1).
draw::Curve drawnCurve (int index);
// What Custom plays before anything is drawn: a triangle.
LfoShapeData defaultCustom();
// A shape option as a curve the editor can start from: drawn shapes as they are, the plain
// shapes (sine, triangle, saws, square) fitted with points. Random shapes give the default.
LfoShapeData shapeForOption (int shapeOption);

// Fills kLfoTableSize + 1 values (x = i / kLfoTableSize).
void renderTable (const draw::Curve& c, float* out);
// Built-in drawn shape tables (filled on first use: call once off the audio thread).
const std::atomic<float>* drawnTable (int shapeOption);

// Keeps a curve usable: 2..64 points, sorted, x from 0 to 1, y and bends clamped.
draw::Curve sanitise (draw::Curve c);
juce::var toVar (const LfoShapeData& s);
bool fromVar (const juce::var& v, LfoShapeData& out);
} // namespace lfo

} // namespace autosynth
