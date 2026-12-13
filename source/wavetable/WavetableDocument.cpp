#include "wavetable/WavetableDocument.h"

#include <algorithm>
#include <cmath>

namespace autosynth::wt
{

const char* toString (BetweenFrames b)
{
    switch (b)
    {
        case BetweenFrames::Step:     return "step";
        case BetweenFrames::Spectral: return "spectral";
        case BetweenFrames::Crossfade: break;
    }
    return "crossfade";
}

BetweenFrames betweenFramesFromString (const juce::String& s)
{
    if (s.equalsIgnoreCase ("step"))
        return BetweenFrames::Step;
    if (s.equalsIgnoreCase ("spectral"))
        return BetweenFrames::Spectral;
    return BetweenFrames::Crossfade;
}

const char* WavetableDocument::opName (Op op)
{
    switch (op)
    {
        case Op::Normalize: return "Normalize";
        case Op::RemoveDc:  return "Remove DC";
        case Op::Mirror:    return "Mirror";
        case Op::Invert:    return "Invert";
        case Op::Reverse:   return "Reverse";
        case Op::Smooth:    return "Smooth";
        case Op::Crossfade: return "Crossfade";
    }
    return "";
}

WavetableDocument::WavetableDocument()
{
    frames.push_back (std::make_shared<const Frame> (makeShape (Shape::Sine)));
}

void WavetableDocument::load (const WavetableData& data)
{
    frames.clear();
    if (data.isValid())
        for (int f = 0; f < std::min (data.numFrames, kMaxFrames); ++f)
        {
            const float* s = data.samples.data() + (size_t) f * kFrameSize;
            frames.push_back (std::make_shared<const Frame> (s, s + kFrameSize));
        }
    if (frames.empty())
        frames.push_back (std::make_shared<const Frame> (makeShape (Shape::Sine)));
    name = data.name;
    description = data.description;
    between = (BetweenFrames) std::clamp (data.betweenFrames, 0, 2);
    cur = 0;
    selFirst = selLast = -1;
    undoStack.clear();
    redoStack.clear();
    editOpen = false;
    touchedAll();
}

WavetableData WavetableDocument::toData() const
{
    WavetableData d;
    d.name = name;
    d.description = description;
    d.betweenFrames = (int) between;
    d.numFrames = numFrames();
    d.samples.reserve ((size_t) d.numFrames * kFrameSize);
    for (const auto& f : frames)
        d.samples.insert (d.samples.end(), f->begin(), f->end());
    return d;
}

//==============================================================================
void WavetableDocument::setCurrent (int i)
{
    cur = std::clamp (i, 0, numFrames() - 1);
    ++rev;
}

void WavetableDocument::selectRange (int a, int b)
{
    a = std::clamp (a, 0, numFrames() - 1);
    b = std::clamp (b, 0, numFrames() - 1);
    selFirst = std::min (a, b);
    selLast = std::max (a, b);
    ++rev;
}

void WavetableDocument::clearSelection()
{
    selFirst = selLast = -1;
    ++rev;
}

std::vector<int> WavetableDocument::targetFrames() const
{
    std::vector<int> v;
    for (int i = selectionFirst(); i <= selectionLast(); ++i)
        v.push_back (i);
    return v;
}

//==============================================================================
WavetableDocument::Snapshot WavetableDocument::snapshot() const
{
    return { frames, cur, selFirst, selLast, between };
}

void WavetableDocument::restore (const Snapshot& s)
{
    const bool sameShape = s.frames.size() == frames.size();
    if (sameShape)
    {
        for (size_t i = 0; i < frames.size(); ++i)
            if (frames[i] != s.frames[i])
                touched ((int) i);
    }
    else
        touchedAll();
    if (s.between != between)
        touchedAll();
    frames = s.frames;
    cur = std::clamp (s.current, 0, numFrames() - 1);
    selFirst = s.selFirst < numFrames() ? s.selFirst : -1;
    selLast = selFirst >= 0 ? std::min (s.selLast, numFrames() - 1) : -1;
    between = s.between;
    ++rev;
}

void WavetableDocument::pushUndo()
{
    undoStack.push_back (snapshot());
    if (undoStack.size() > kMaxUndo)
        undoStack.erase (undoStack.begin());
    redoStack.clear();
}

void WavetableDocument::beginEdit()
{
    if (editOpen)
        return;
    pushUndo();
    editOpen = true;
}

void WavetableDocument::endEdit()
{
    editOpen = false;
}

void WavetableDocument::touched (int i)
{
    pending.frames.insert (i);
    ++rev;
}

void WavetableDocument::touchedAll()
{
    pending.all = true;
    ++rev;
}

WavetableDocument::Changes WavetableDocument::takeChangedFrames()
{
    auto c = std::move (pending);
    pending = {};
    return c;
}

bool WavetableDocument::undo()
{
    if (undoStack.empty())
        return false;
    editOpen = false;
    redoStack.push_back (snapshot());
    auto s = std::move (undoStack.back());
    undoStack.pop_back();
    restore (s);
    return true;
}

bool WavetableDocument::redo()
{
    if (redoStack.empty())
        return false;
    editOpen = false;
    undoStack.push_back (snapshot());
    auto s = std::move (redoStack.back());
    redoStack.pop_back();
    restore (s);
    return true;
}

//==============================================================================
void WavetableDocument::setFrame (int i, Frame f)
{
    if (i < 0 || i >= numFrames() || f.size() != (size_t) kFrameSize)
        return;
    const bool own = ! editOpen;
    if (own)
        beginEdit();
    for (auto& v : f)
        if (! std::isfinite (v))
            v = 0.0f;
    frames[(size_t) i] = std::make_shared<const Frame> (std::move (f));
    touched (i);
    if (own)
        endEdit();
}

void WavetableDocument::replaceCurrent (Frame f)
{
    setFrame (cur, std::move (f));
}

void WavetableDocument::apply (Op op)
{
    const auto targets = targetFrames();
    beginEdit();
    if (op == Op::Normalize && targets.size() > 1)
    {
        // Several frames keep their relative levels.
        std::vector<Frame> copies;
        for (int i : targets)
            copies.push_back (frame (i));
        std::vector<Frame*> ptrs;
        for (auto& c : copies)
            ptrs.push_back (&c);
        normalizeTogether (ptrs);
        for (size_t k = 0; k < targets.size(); ++k)
            setFrame (targets[k], std::move (copies[k]));
    }
    else
    {
        for (int i : targets)
        {
            Frame f = frame (i);
            switch (op)
            {
                case Op::Normalize: normalize (f); break;
                case Op::RemoveDc:  removeDc (f); break;
                case Op::Mirror:    mirror (f); break;
                case Op::Invert:    invert (f); break;
                case Op::Reverse:   reverse (f); break;
                case Op::Smooth:    smooth (f); break;
                case Op::Crossfade: fixLoopSeam (f, 128); break;
            }
            setFrame (i, std::move (f));
        }
    }
    endEdit();
}

void WavetableDocument::addFrame()
{
    if (numFrames() >= kMaxFrames)
        return;
    pushUndo();
    const int next = cur + 1;
    Frame f = next < numFrames() ? blendFrames (frame (cur), frame (next), 0.5f, Blend::Crossfade) : frame (cur);
    frames.insert (frames.begin() + next, std::make_shared<const Frame> (std::move (f)));
    cur = next;
    selFirst = selLast = -1;
    touchedAll();
}

void WavetableDocument::duplicateFrame()
{
    if (numFrames() >= kMaxFrames)
        return;
    pushUndo();
    frames.insert (frames.begin() + cur + 1, frames[(size_t) cur]);
    ++cur;
    selFirst = selLast = -1;
    touchedAll();
}

void WavetableDocument::removeFrames()
{
    int a = selectionFirst(), b = selectionLast();
    if (b - a + 1 >= numFrames())
    {
        if (numFrames() <= 1)
            return;
        b = std::max (a, b - 1);  // keep at least one frame
        if (b - a + 1 >= numFrames())
            a = b = numFrames() - 1;
    }
    pushUndo();
    frames.erase (frames.begin() + a, frames.begin() + b + 1);
    cur = std::clamp (a, 0, numFrames() - 1);
    selFirst = selLast = -1;
    touchedAll();
}

bool WavetableDocument::interpolateSelection (bool spectral)
{
    if (! hasSelection() || selLast - selFirst < 2)
        return false;
    beginEdit();
    const Frame a = frame (selFirst), b = frame (selLast);
    const int span = selLast - selFirst;
    if (spectral)
    {
        const auto pa = analyse (a.data()), pb = analyse (b.data());
        for (int i = selFirst + 1; i < selLast; ++i)
            setFrame (i, blendPartials (pa, pb, (float) (i - selFirst) / (float) span));
    }
    else
        for (int i = selFirst + 1; i < selLast; ++i)
            setFrame (i, blendFrames (a, b, (float) (i - selFirst) / (float) span, Blend::Crossfade));
    endEdit();
    return true;
}

void WavetableDocument::clear()
{
    pushUndo();
    frames.assign (1, std::make_shared<const Frame> (makeShape (Shape::Sine)));
    cur = 0;
    selFirst = selLast = -1;
    touchedAll();
}

void WavetableDocument::replaceAll (std::vector<Frame> newFrames)
{
    if (newFrames.empty())
        return;
    pushUndo();
    frames.clear();
    for (auto& f : newFrames)
    {
        if (frames.size() >= (size_t) kMaxFrames)
            break;
        f.resize ((size_t) kFrameSize, 0.0f);
        frames.push_back (std::make_shared<const Frame> (std::move (f)));
    }
    cur = 0;
    selFirst = selLast = -1;
    touchedAll();
}

void WavetableDocument::setBetween (BetweenFrames b)
{
    if (b == between)
        return;
    pushUndo();
    between = b;
    touchedAll();
}

} // namespace autosynth::wt
