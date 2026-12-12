#include "ui/draw/DrawCanvas.h"

namespace autosynth::ui
{
namespace
{
constexpr float kFill = 170.0f / 190.0f;  // the shape's full range uses this share of the height (as in the mockup)
constexpr float kPointHit = 8.0f;         // px
}

DrawCanvas::DrawCanvas (std::function<const Theme&()> theme) : themeFn (std::move (theme))
{
    curveModel.points = { { 0.0f, 0.0f }, { 1.0f, 0.0f } };
    curveModel.bends = { 0.0f };
    setRepaintsOnMouseActivity (false);
}

void DrawCanvas::setSamples (const std::vector<float>& s)
{
    if (s == data)
        return;
    data = s;
    if (currentTool == Tool::Curve && ! stroking)
    {
        curveModel = draw::fitCurve (data);
        activeHandle = curveModel.numSegments() / 2;
    }
    repaint();
}

void DrawCanvas::setTool (Tool t)
{
    if (t == currentTool)
        return;
    currentTool = t;
    if (t == Tool::Curve)
        curveModel = draw::fitCurve (data);
    hoverPoint = hoverHandle = -1;
    activeHandle = curveModel.numSegments() / 2;
    repaint();
}

void DrawCanvas::setCurve (draw::Curve c)
{
    curveModel = std::move (c);
    repaint();
}

juce::Point<float> DrawCanvas::toScreen (float x, float y) const
{
    const float w = (float) getWidth(), h = (float) getHeight();
    const float mid = 0.5f * (range.min + range.max), half = 0.5f * (range.max - range.min);
    return { x * w, 0.5f * h - (y - mid) / half * 0.5f * h * kFill };
}

juce::Point<float> DrawCanvas::toShape (juce::Point<float> p) const
{
    const float w = juce::jmax (1.0f, (float) getWidth()), h = juce::jmax (1.0f, (float) getHeight());
    const float mid = 0.5f * (range.min + range.max), half = 0.5f * (range.max - range.min);
    const float x = juce::jlimit (0.0f, 1.0f, p.x / w);
    const float y = mid + (0.5f * h - p.y) / (0.5f * h * kFill) * half;
    return { x, range.clamp (y) };
}

draw::Snap DrawCanvas::activeSnap (const juce::MouseEvent& e) const
{
    return e.mods.isShiftDown() ? draw::Snap {} : snapGrid;
}

juce::Point<float> DrawCanvas::snapped (const juce::MouseEvent& e) const
{
    const auto p = toShape (e.position);
    const auto s = activeSnap (e);
    return { s.x (p.x), s.y (p.y, range) };
}

void DrawCanvas::changed()
{
    repaint();
    if (onChange)
        onChange (data);
}

//==============================================================================
void DrawCanvas::mouseDown (const juce::MouseEvent& e)
{
    if (data.empty())
        return;
    stroking = true;
    beforeStroke = data;
    if (onStrokeStart)
        onStrokeStart();

    const auto p = snapped (e);
    switch (currentTool)
    {
        case Tool::Freehand:
            last = p;
            draw::freehandSegment (data, p.x, p.y, p.x, p.y, activeSnap (e), range);
            changed();
            break;
        case Tool::Line:
            lineStart = p;
            break;
        case Tool::Curve:
        {
            const auto raw = toShape (e.position);
            const float dx = kPointHit / juce::jmax (1.0f, (float) getWidth());
            const float dy = kPointHit / juce::jmax (1.0f, (float) getHeight() * kFill * 0.5f) * 0.5f * (range.max - range.min);
            dragPoint = curveModel.nearestPoint (raw.x, raw.y, dx, dy);
            dragHandle = dragPoint < 0 ? curveModel.nearestHandle (raw.x, raw.y, dx, dy) : -1;
            if (dragPoint >= 0 && (e.mods.isPopupMenu()))
            {
                if (curveModel.removePoint (dragPoint))
                {
                    curveModel.render (data);
                    changed();
                }
                dragPoint = -1;
            }
            else if (dragPoint < 0 && dragHandle < 0)
            {
                dragPoint = curveModel.insertPoint (p.x, p.y);
                curveModel.render (data);
                changed();
            }
            activeHandle = dragHandle;
            break;
        }
    }
}

void DrawCanvas::mouseDrag (const juce::MouseEvent& e)
{
    if (! stroking)
        return;
    const auto p = snapped (e);
    switch (currentTool)
    {
        case Tool::Freehand:
            draw::freehandSegment (data, last.x, last.y, p.x, p.y, activeSnap (e), range);
            last = p;
            changed();
            break;
        case Tool::Line:
            data = beforeStroke;
            draw::writeLine (data, lineStart.x, lineStart.y, p.x, p.y, range);
            changed();
            break;
        case Tool::Curve:
            if (dragPoint >= 0)
            {
                curveModel.movePoint (dragPoint, p.x, p.y);
                curveModel.render (data);
                changed();
            }
            else if (dragHandle >= 0)
            {
                const auto raw = toShape (e.position);
                curveModel.bends[(size_t) dragHandle] = curveModel.bendForHandle (dragHandle, raw.y);
                curveModel.render (data);
                changed();
            }
            break;
    }
}

void DrawCanvas::mouseUp (const juce::MouseEvent&)
{
    if (! stroking)
        return;
    stroking = false;
    dragPoint = dragHandle = -1;
    if (onStrokeEnd)
        onStrokeEnd();
    repaint();
}

void DrawCanvas::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (currentTool != Tool::Curve)
        return;
    const auto raw = toShape (e.position);
    const float dx = kPointHit / juce::jmax (1.0f, (float) getWidth());
    const float dy = kPointHit / juce::jmax (1.0f, (float) getHeight() * kFill * 0.5f) * 0.5f * (range.max - range.min);
    const int i = curveModel.nearestPoint (raw.x, raw.y, dx, dy);
    if (i >= 0 && curveModel.removePoint (i))
    {
        if (onStrokeStart)
            onStrokeStart();
        curveModel.render (data);
        changed();
        if (onStrokeEnd)
            onStrokeEnd();
    }
}

void DrawCanvas::mouseMove (const juce::MouseEvent& e)
{
    if (currentTool != Tool::Curve)
        return;
    const auto raw = toShape (e.position);
    const float dx = kPointHit / juce::jmax (1.0f, (float) getWidth());
    const float dy = kPointHit / juce::jmax (1.0f, (float) getHeight() * kFill * 0.5f) * 0.5f * (range.max - range.min);
    const int hp = curveModel.nearestPoint (raw.x, raw.y, dx, dy);
    const int hh = hp < 0 ? curveModel.nearestHandle (raw.x, raw.y, dx, dy) : -1;
    // The handle shown follows the segment under the mouse.
    for (int k = 0; k < curveModel.numSegments(); ++k)
        if (raw.x >= curveModel.points[(size_t) k].x && raw.x <= curveModel.points[(size_t) k + 1].x && k != activeHandle && hh < 0)
        {
            activeHandle = k;
            repaint();
        }
    if (hp != hoverPoint || hh != hoverHandle)
    {
        hoverPoint = hp;
        hoverHandle = hh;
        if (hh >= 0)
            activeHandle = hh;
        setMouseCursor (hp >= 0 || hh >= 0 ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::CrosshairCursor);
        repaint();
    }
}

//==============================================================================
juce::Path DrawCanvas::shapePath (const std::vector<float>& s) const
{
    juce::Path p;
    const int n = (int) s.size();
    if (n == 0)
        return p;
    // One vertex per pixel column (min and max of the samples under it, so steps stay sharp).
    const int cols = juce::jmax (2, getWidth());
    for (int c = 0; c <= cols; ++c)
    {
        const int i0 = juce::jmin (n - 1, (int) ((long long) c * n / cols));
        const int i1 = juce::jmin (n, juce::jmax (i0 + 1, (int) ((long long) (c + 1) * n / cols)));
        float lo = s[(size_t) i0], hi = lo;
        for (int i = i0; i < i1; ++i)
        {
            lo = juce::jmin (lo, s[(size_t) i]);
            hi = juce::jmax (hi, s[(size_t) i]);
        }
        const float x = (float) c / (float) cols;
        const float first = s[(size_t) i0];
        const auto a = toScreen (x, range.clamp (first));
        if (c == 0)
            p.startNewSubPath (a);
        else
            p.lineTo (a);
        if (hi - lo > 1.0e-3f)
        {
            p.lineTo (toScreen (x, range.clamp (first > 0.5f * (lo + hi) ? lo : hi)));
            p.lineTo (toScreen (x, range.clamp (s[(size_t) (i1 - 1)])));
        }
    }
    return p;
}

void DrawCanvas::paintGrid (juce::Graphics& g, const Theme& t)
{
    const float w = (float) getWidth(), h = (float) getHeight();
    const int across = snapGrid.across > 0 ? snapGrid.across : gridAcross;
    const int upDown = snapGrid.upDown > 0 ? snapGrid.upDown : gridUpDown;
    for (int i = 0; i <= across; ++i)
    {
        g.setColour (i % 4 == 0 ? t.rule : t.grid);
        g.fillRect (juce::jmin (w - 1.0f, (float) i / (float) across * w), 0.0f, 1.0f, h);
    }
    const float mid = 0.5f * (range.min + range.max);
    for (int j = 0; j <= upDown; ++j)
    {
        const float y = range.min + (range.max - range.min) * (float) j / (float) upDown;
        if (std::abs (y - mid) < 1.0e-6f)
            continue;
        g.setColour (t.grid);
        g.fillRect (0.0f, std::round (toScreen (0.0f, y).y), w, 1.0f);
    }
    g.setColour (t.rule);
    g.fillRect (0.0f, std::round (toScreen (0.0f, mid).y), w, 1.0f);
}

void DrawCanvas::paint (juce::Graphics& g)
{
    const auto& t = themeFn();
    paintGrid (g, t);

    if (! ghost.empty())
    {
        juce::Path dashed;
        const float dashes[] = { 4.0f, 3.0f };
        juce::PathStrokeType (1.2f).createDashedStroke (dashed, shapePath (ghost), dashes, 2);
        g.setColour (t.dim);
        g.fillPath (dashed);
    }

    g.setColour (t.ink);
    g.strokePath (shapePath (data), juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    if (currentTool != Tool::Curve)
        return;

    // The bend handle (blue) of the segment under the mouse (or the last one used), with a line
    // from the segment's start point. Every segment has one; it appears on hover.
    const int shown = dragHandle >= 0 ? dragHandle : activeHandle;
    if (shown >= 0 && shown < curveModel.numSegments())
    {
        const auto h = curveModel.handle (shown);
        const auto hp = toScreen (h.x, h.y);
        const auto a = curveModel.points[(size_t) shown];
        g.setColour (t.blue);
        g.drawLine (juce::Line<float> (toScreen (a.x, a.y), hp), 1.0f);
        g.fillEllipse (hp.x - 4.0f, hp.y - 4.0f, 8.0f, 8.0f);
    }
    // Points: 9 px squares, paper fill, ink outline.
    for (int i = 0; i < (int) curveModel.points.size(); ++i)
    {
        const auto& pt = curveModel.points[(size_t) i];
        auto p = toScreen (pt.x, pt.y);
        p.x = juce::jlimit (4.5f, (float) getWidth() - 4.5f, p.x);
        const juce::Rectangle<float> r (p.x - 4.5f, p.y - 4.5f, 9.0f, 9.0f);
        g.setColour (i == hoverPoint || i == dragPoint ? t.fill : t.paper);
        g.fillRect (r);
        g.setColour (t.ink);
        g.drawRect (r, 1.2f);
    }
}

} // namespace autosynth::ui
