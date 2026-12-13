#include "ui/draw/DrawMath.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace autosynth::draw
{
namespace
{
constexpr float kBendScale = 6.0f;  // bend 1 = an exponential curve with time constant 1/6 of the segment

int indexFor (float x, int n)
{
    return std::clamp ((int) std::lround (x * (float) n), 0, n);
}
} // namespace

float Snap::x (float x01) const noexcept
{
    if (across <= 0)
        return x01;
    return std::round (x01 * (float) across) / (float) across;
}

float Snap::y (float y, const Range& r) const noexcept
{
    if (upDown <= 0)
        return r.clamp (y);
    const float span = r.max - r.min;
    const float u = std::round ((y - r.min) / span * (float) upDown) / (float) upDown;
    return r.clamp (r.min + u * span);
}

void writeLine (std::vector<float>& s, float x0, float y0, float x1, float y1, const Range& r)
{
    const int n = (int) s.size();
    if (n == 0)
        return;
    if (x1 < x0)
    {
        std::swap (x0, x1);
        std::swap (y0, y1);
    }
    const int i0 = indexFor (x0, n), i1 = indexFor (x1, n);
    for (int i = i0; i <= i1 && i < n; ++i)
    {
        const float x = (float) i / (float) n;
        const float t = x1 > x0 ? (x - x0) / (x1 - x0) : 1.0f;
        s[(size_t) i] = r.clamp (y0 + std::clamp (t, 0.0f, 1.0f) * (y1 - y0));
    }
}

void freehandSegment (std::vector<float>& s, float x0, float y0, float x1, float y1, const Snap& snap, const Range& r)
{
    const int n = (int) s.size();
    if (n == 0)
        return;
    if (snap.across <= 0)
    {
        writeLine (s, x0, snap.y (y0, r), x1, snap.y (y1, r), r);
        return;
    }
    // Step-sequencer style: each grid cell between the two points takes the stroke's height there.
    if (x1 < x0)
    {
        std::swap (x0, x1);
        std::swap (y0, y1);
    }
    const float cell = 1.0f / (float) snap.across;
    const int c0 = std::clamp ((int) std::floor (x0 / cell), 0, snap.across - 1);
    const int c1 = std::clamp ((int) std::floor (x1 / cell), 0, snap.across - 1);
    for (int c = c0; c <= c1; ++c)
    {
        const float cx = std::clamp (((float) c + 0.5f) * cell, x0, x1);
        const float t = x1 > x0 ? (cx - x0) / (x1 - x0) : 1.0f;
        const float y = snap.y (y0 + t * (y1 - y0), r);
        const int i0 = std::clamp ((int) std::lround ((float) c * cell * (float) n), 0, n);
        const int i1 = std::clamp ((int) std::lround ((float) (c + 1) * cell * (float) n), 0, n);
        for (int i = i0; i < i1; ++i)
            s[(size_t) i] = y;
    }
}

//==============================================================================
float bendShape (float t, float bend) noexcept
{
    t = std::clamp (t, 0.0f, 1.0f);
    const float c = -bend * kBendScale;  // positive bend: fast start (bows toward the end value early)
    if (std::abs (c) < 1.0e-4f)
        return t;
    return std::expm1 (c * t) / std::expm1 (c);
}

float Curve::valueAt (float x) const
{
    if (points.empty())
        return 0.0f;
    if (points.size() == 1 || x <= points.front().x)
        return points.front().y;
    if (x >= points.back().x)
        return points.back().y;
    const auto it = std::upper_bound (points.begin(), points.end(), x, [] (float v, const CurvePoint& p) { return v < p.x; });
    const int k = (int) (it - points.begin()) - 1;
    const auto& a = points[(size_t) k];
    const auto& b = points[(size_t) k + 1];
    const float t = b.x > a.x ? (x - a.x) / (b.x - a.x) : 1.0f;
    const float bend = (size_t) k < bends.size() ? bends[(size_t) k] : 0.0f;
    return a.y + (b.y - a.y) * bendShape (t, bend);
}

void Curve::render (std::vector<float>& samples) const
{
    const int n = (int) samples.size();
    for (int i = 0; i < n; ++i)
        samples[(size_t) i] = valueAt ((float) i / (float) n);
}

CurvePoint Curve::handle (int k) const
{
    const auto& a = points[(size_t) k];
    const auto& b = points[(size_t) k + 1];
    const float x = 0.5f * (a.x + b.x);
    return { x, a.y + (b.y - a.y) * bendShape (0.5f, bends[(size_t) k]) };
}

float Curve::bendForHandle (int k, float y) const
{
    const auto& a = points[(size_t) k];
    const auto& b = points[(size_t) k + 1];
    if (std::abs (b.y - a.y) < 1.0e-4f)
        return 0.0f;
    // shape(0.5) = 1 / (1 + e^{c/2}) = v  =>  c = 2 ln (1/v - 1);  bend = -c / kBendScale.
    const float v = std::clamp ((y - a.y) / (b.y - a.y), 0.01f, 0.99f);
    const float c = 2.0f * std::log (1.0f / v - 1.0f);
    return std::clamp (-c / kBendScale, -1.0f, 1.0f);
}

void Curve::movePoint (int i, float x, float y)
{
    if (i < 0 || i >= (int) points.size())
        return;
    auto& p = points[(size_t) i];
    p.y = y;
    if (i == 0 || i == (int) points.size() - 1)
        return;  // the ends stay at x = 0 and x = 1
    const float lo = points[(size_t) i - 1].x + 1.0e-3f, hi = points[(size_t) i + 1].x - 1.0e-3f;
    p.x = lo < hi ? std::clamp (x, lo, hi) : 0.5f * (lo + hi);
}

int Curve::insertPoint (float x, float y)
{
    if (points.size() < 2)
        return -1;
    x = std::clamp (x, points.front().x + 1.0e-3f, points.back().x - 1.0e-3f);
    const auto it = std::upper_bound (points.begin(), points.end(), x, [] (float v, const CurvePoint& p) { return v < p.x; });
    const int at = (int) (it - points.begin());
    const float bend = bends[(size_t) at - 1];
    points.insert (it, { x, y });
    bends.insert (bends.begin() + at, bend);
    return at;
}

bool Curve::removePoint (int i)
{
    if (i <= 0 || i >= (int) points.size() - 1)
        return false;
    points.erase (points.begin() + i);
    bends.erase (bends.begin() + i);  // the segment after the point goes; the one before keeps its bend
    return true;
}

int Curve::nearestPoint (float x, float y, float maxDx, float maxDy) const
{
    int best = -1;
    float bestD = 2.0f;
    for (int i = 0; i < (int) points.size(); ++i)
    {
        const float dx = std::abs (points[(size_t) i].x - x) / maxDx, dy = std::abs (points[(size_t) i].y - y) / maxDy;
        const float d = std::max (dx, dy);
        if (d <= 1.0f && d < bestD)
        {
            bestD = d;
            best = i;
        }
    }
    return best;
}

int Curve::nearestHandle (float x, float y, float maxDx, float maxDy) const
{
    int best = -1;
    float bestD = 2.0f;
    for (int k = 0; k < numSegments(); ++k)
    {
        const auto h = handle (k);
        const float d = std::max (std::abs (h.x - x) / maxDx, std::abs (h.y - y) / maxDy);
        if (d <= 1.0f && d < bestD)
        {
            bestD = d;
            best = k;
        }
    }
    return best;
}

Curve fitCurve (const std::vector<float>& samples, float tolerance, int maxPoints)
{
    Curve c;
    const int n = (int) samples.size();
    if (n == 0)
    {
        c.points = { { 0.0f, 0.0f }, { 1.0f, 0.0f } };
        c.bends = { 0.0f };
        return c;
    }
    // Work on at most 512 points of the shape, plus the wrap-around end (x = 1 equals x = 0).
    const int m = std::min (n, 512);
    std::vector<CurvePoint> poly;
    for (int i = 0; i < m; ++i)
    {
        const int idx = (int) ((long long) i * n / m);
        poly.push_back ({ (float) idx / (float) n, samples[(size_t) idx] });
    }
    poly.push_back ({ 1.0f, samples[0] });

    // Ramer-Douglas-Peucker: keep the point farthest from the chord while it is beyond tolerance.
    std::vector<bool> keep (poly.size(), false);
    keep.front() = keep.back() = true;
    std::function<void (int, int)> rdp = [&] (int a, int b)
    {
        if (b <= a + 1)
            return;
        float worst = 0.0f;
        int at = -1;
        for (int i = a + 1; i < b; ++i)
        {
            const float t = (poly[(size_t) i].x - poly[(size_t) a].x) / std::max (1.0e-9f, poly[(size_t) b].x - poly[(size_t) a].x);
            const float lineY = poly[(size_t) a].y + t * (poly[(size_t) b].y - poly[(size_t) a].y);
            const float d = std::abs (poly[(size_t) i].y - lineY);
            if (d > worst)
            {
                worst = d;
                at = i;
            }
        }
        if (at >= 0 && worst > tolerance)
        {
            keep[(size_t) at] = true;
            rdp (a, at);
            rdp (at, b);
        }
    };
    rdp (0, (int) poly.size() - 1);

    for (size_t i = 0; i < poly.size(); ++i)
        if (keep[i])
            c.points.push_back (poly[i]);
    // Too many corners (noise): thin out evenly, keeping both ends.
    if ((int) c.points.size() > maxPoints)
    {
        std::vector<CurvePoint> thin;
        for (int k = 0; k < maxPoints; ++k)
            thin.push_back (c.points[(size_t) std::lround ((double) k * (double) (c.points.size() - 1) / (maxPoints - 1))]);
        c.points = thin;
    }
    c.bends.assign (c.points.size() - 1, 0.0f);
    return c;
}

} // namespace autosynth::draw
