#include "dsp/LfoShapes.h"

#include <algorithm>

namespace autosynth
{

bool LfoShapeData::operator== (const LfoShapeData& o) const noexcept
{
    if (name != o.name || curve.points.size() != o.curve.points.size() || curve.bends != o.curve.bends)
        return false;
    for (size_t i = 0; i < curve.points.size(); ++i)
        if (curve.points[i].x != o.curve.points[i].x || curve.points[i].y != o.curve.points[i].y)
            return false;
    return true;
}

namespace lfo
{
namespace
{
draw::Curve make (std::initializer_list<draw::CurvePoint> pts, std::initializer_list<float> bends)
{
    draw::Curve c;
    c.points = pts;
    c.bends = bends;
    c.bends.resize (c.points.size() - 1, 0.0f);
    return c;
}
} // namespace

const juce::StringArray& drawnNames()
{
    static const juce::StringArray n { "Duck", "Pluck", "Ramp Exp", "Steps 4", "Bounce" };
    return n;
}

draw::Curve drawnCurve (int index)
{
    switch (index)
    {
        // Sidechain duck: down at the beat, quick recovery that eases into full level.
        case 0: return make ({ { 0.0f, -1.0f }, { 0.4f, 1.0f }, { 1.0f, 1.0f } }, { -0.6f, 0.0f });
        // Pluck: jumps up, decays fast then slowly.
        case 1: return make ({ { 0.0f, 1.0f }, { 1.0f, -1.0f } }, { -0.75f });
        // Exponential ramp: slow start, fast finish.
        case 2: return make ({ { 0.0f, -1.0f }, { 1.0f, 1.0f } }, { 0.7f });
        // Four steps up.
        case 3:
            return make ({ { 0.0f, -1.0f }, { 0.2499f, -1.0f }, { 0.25f, -0.3333f }, { 0.4999f, -0.3333f }, { 0.5f, 0.3333f },
                           { 0.7499f, 0.3333f }, { 0.75f, 1.0f }, { 1.0f, 1.0f } },
                         {});
        // A dropped ball: falls (accelerating), bounces lower each time.
        default:
            return make ({ { 0.0f, 1.0f }, { 0.3f, -1.0f }, { 0.5f, 0.4f }, { 0.65f, -1.0f }, { 0.76f, -0.2f }, { 0.86f, -1.0f },
                           { 0.93f, -0.6f }, { 1.0f, -1.0f } },
                         { 0.6f, -0.6f, 0.6f, -0.6f, 0.6f, -0.6f, 0.6f });
    }
}

LfoShapeData defaultCustom()
{
    return { "Custom", make ({ { 0.0f, 0.0f }, { 0.25f, 1.0f }, { 0.75f, -1.0f }, { 1.0f, 0.0f } }, {}) };
}

LfoShapeData shapeForOption (int option)
{
    if (option >= dsp::kLfoFirstDrawn && option < dsp::kLfoFirstDrawn + dsp::kLfoNumDrawn)
        return { drawnNames()[option - dsp::kLfoFirstDrawn], drawnCurve (option - dsp::kLfoFirstDrawn) };
    switch (option)
    {
        case dsp::kLfoSine:
        {
            // Four quarter-sines, each bent to follow the sine closely.
            return { "Sine", make ({ { 0.0f, 0.0f }, { 0.25f, 1.0f }, { 0.5f, 0.0f }, { 0.75f, -1.0f }, { 1.0f, 0.0f } },
                                   { -0.33f, 0.33f, -0.33f, 0.33f }) };
        }
        case dsp::kLfoTriangle: return defaultCustom();
        case dsp::kLfoSawUp: return { "Saw Up", make ({ { 0.0f, -1.0f }, { 1.0f, 1.0f } }, {}) };
        case dsp::kLfoSawDown: return { "Saw Down", make ({ { 0.0f, 1.0f }, { 1.0f, -1.0f } }, {}) };
        case dsp::kLfoSquare:
            return { "Square", make ({ { 0.0f, 1.0f }, { 0.4999f, 1.0f }, { 0.5f, -1.0f }, { 1.0f, -1.0f } }, {}) };
        default: return defaultCustom();
    }
}

void renderTable (const draw::Curve& c, float* out)
{
    for (int i = 0; i <= dsp::kLfoTableSize; ++i)
        out[i] = std::clamp (c.valueAt ((float) i / (float) dsp::kLfoTableSize), -1.0f, 1.0f);
}

const std::atomic<float>* drawnTable (int option)
{
    static const auto tables = []
    {
        auto t = std::make_unique<std::array<dsp::LfoTable, dsp::kLfoNumDrawn>>();
        float v[dsp::kLfoTableSize + 1];
        for (int k = 0; k < dsp::kLfoNumDrawn; ++k)
        {
            renderTable (drawnCurve (k), v);
            for (int i = 0; i <= dsp::kLfoTableSize; ++i)
                (*t)[(size_t) k][(size_t) i].store (v[i]);
        }
        return t;
    }();
    const int k = std::clamp (option - dsp::kLfoFirstDrawn, 0, dsp::kLfoNumDrawn - 1);
    return (*tables)[(size_t) k].data();
}

draw::Curve sanitise (draw::Curve c)
{
    auto& p = c.points;
    p.erase (std::remove_if (p.begin(), p.end(), [] (const draw::CurvePoint& q) { return ! std::isfinite (q.x) || ! std::isfinite (q.y); }),
             p.end());
    if (p.size() > 64)
        p.resize (64);
    if (p.size() < 2)
        return defaultCustom().curve;
    std::stable_sort (p.begin(), p.end(), [] (const draw::CurvePoint& a, const draw::CurvePoint& b) { return a.x < b.x; });
    for (auto& q : p)
    {
        q.x = std::clamp (q.x, 0.0f, 1.0f);
        q.y = std::clamp (q.y, -1.0f, 1.0f);
    }
    p.front().x = 0.0f;
    p.back().x = 1.0f;
    c.bends.resize (p.size() - 1, 0.0f);
    for (auto& b : c.bends)
        b = std::isfinite (b) ? std::clamp (b, -1.0f, 1.0f) : 0.0f;
    return c;
}

juce::var toVar (const LfoShapeData& s)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("name", s.name);
    juce::Array<juce::var> pts, bends;
    auto round4 = [] (float v) { return (double) std::round (v * 10000.0f) / 10000.0; };
    for (const auto& p : s.curve.points)
        pts.add (juce::Array<juce::var> { round4 (p.x), round4 (p.y) });
    for (float b : s.curve.bends)
        bends.add (round4 (b));
    o->setProperty ("points", pts);
    o->setProperty ("bends", bends);
    return juce::var (o);
}

bool fromVar (const juce::var& v, LfoShapeData& out)
{
    const auto* pts = v.getProperty ("points", {}).getArray();
    if (pts == nullptr || pts->size() < 2)
        return false;
    LfoShapeData s;
    s.name = v.getProperty ("name", "Custom").toString();
    for (const auto& p : *pts)
    {
        if (! p.isArray() || p.size() < 2)
            return false;
        s.curve.points.push_back ({ (float) (double) p[0], (float) (double) p[1] });
    }
    if (const auto* b = v.getProperty ("bends", {}).getArray())
        for (const auto& x : *b)
            s.curve.bends.push_back ((float) (double) x);
    s.curve = sanitise (std::move (s.curve));
    out = std::move (s);
    return true;
}
} // namespace lfo

} // namespace autosynth

namespace autosynth::dsp
{
const std::atomic<float>* LfoState::tableFor (int shape) noexcept
{
    return shape >= kLfoFirstDrawn && shape < kLfoFirstDrawn + kLfoNumDrawn ? lfo::drawnTable (shape) : nullptr;
}
} // namespace autosynth::dsp
