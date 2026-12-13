#pragma once

// Geometry for the drawing tools (freehand, line, curve) on a sampled shape: snapping, writing
// strokes into samples, the curve model (points + a bend per segment) and fitting a curve to an
// existing shape. Pure functions, no UI: the wavetable editor's draw canvas uses them, and so
// can a drawable LFO. x runs 0..1 across the shape; y is in the canvas range (min..max).

#include <vector>

namespace autosynth::draw
{

struct Range
{
    float min = -1.0f, max = 1.0f;  // bipolar wave; an LFO could use 0..1
    float clamp (float y) const noexcept { return y < min ? min : (y > max ? max : y); }
};

// Snap grid: number of divisions across (x) and up/down (y); 0 = off.
struct Snap
{
    int across = 0, upDown = 0;
    float x (float x01) const noexcept;
    float y (float y, const Range& r) const noexcept;
};

// Writes a straight line from (x0, y0) to (x1, y1) into the samples it covers (any order).
// Sample i sits at x = i / n.
void writeLine (std::vector<float>& samples, float x0, float y0, float x1, float y1, const Range& r);

// One step of a freehand stroke from the previous mouse point to the new one. With snap across,
// every grid cell the stroke touches is set flat to the (snapped) height, like a step sequencer.
void freehandSegment (std::vector<float>& samples, float x0, float y0, float x1, float y1, const Snap& snap, const Range& r);

//==============================================================================
struct CurvePoint
{
    float x = 0.0f, y = 0.0f;
};

// Points sorted by x from 0 to 1; segment k joins point k and k + 1 and has a bend in -1..1
// (0 = straight; positive bows the segment toward its start value, negative toward its end).
struct Curve
{
    std::vector<CurvePoint> points;
    std::vector<float> bends;  // points.size() - 1

    int numSegments() const noexcept { return (int) points.size() - 1; }
    float valueAt (float x) const;
    void render (std::vector<float>& samples) const;
    // Handle of a segment: its middle in x, on the curve.
    CurvePoint handle (int segment) const;
    // Bend that puts the segment's middle at height `y` (straight when the ends are level).
    float bendForHandle (int segment, float y) const;

    // Edits keep the points sorted: a point moves only between its neighbours, the end points
    // only up and down.
    void movePoint (int index, float x, float y);
    int insertPoint (float x, float y);  // returns its index (splits a segment, keeping its bend)
    bool removePoint (int index);        // never the two end points
    int nearestPoint (float x, float y, float maxDx, float maxDy) const;  // -1 if none in reach
    int nearestHandle (float x, float y, float maxDx, float maxDy) const;
};

// Segment shape for t in 0..1 and a bend (exponential, so the handle maps to a bend exactly).
float bendShape (float t, float bend) noexcept;

// A curve through the samples' important corners (Ramer-Douglas-Peucker on the shape), with
// straight segments: what the curve tool starts from on a shape drawn some other way.
Curve fitCurve (const std::vector<float>& samples, float tolerance = 0.02f, int maxPoints = 32);

} // namespace autosynth::draw
