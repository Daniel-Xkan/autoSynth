#include "ui/wavetable/WavetablePanels.h"

#include "ui/Controls.h"
#include "ui/Fonts.h"
#include "ui/LookAndFeel.h"

#include <cmath>

namespace autosynth::ui
{
namespace
{
constexpr float kPi = 3.14159265358979323846f;

juce::String minusSign (juce::String s)
{
    return s.replace ("-", juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92")));
}

void drawCheck (juce::Graphics& g, const Theme& t, juce::Rectangle<float> box, bool on, bool round)
{
    g.setColour (t.ink);
    if (round)
    {
        if (on)
            g.fillEllipse (box);
        g.drawEllipse (box.reduced (0.5f), 1.0f);
    }
    else
    {
        if (on)
            g.fillRect (box);
        g.drawRect (box, 1.0f);
    }
}
} // namespace

juce::Path framePath (const wt::Frame& f, int points, float x0, float w, float y0, float a)
{
    juce::Path p;
    const int n = (int) f.size();
    for (int i = 0; i <= points; ++i)
    {
        const float x = (float) i / (float) points;
        const float v = juce::jlimit (-1.2f, 1.2f, f[(size_t) juce::jmin (n - 1, (int) (x * (float) n))]);
        const juce::Point<float> pt (x0 + x * w, y0 - v * a);
        if (i == 0)
            p.startNewSubPath (pt);
        else
            p.lineTo (pt);
    }
    return p;
}

//==============================================================================
Segmented::Segmented (ThemeFn t, juce::StringArray l, float fontPx, bool eq) : theme (std::move (t)), labels (std::move (l)), px (fontPx), equal (eq)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

int Segmented::idealWidth() const
{
    int w = 0;
    for (const auto& s : labels)
        w += (int) std::ceil (textWidth (fonts::barlow (px), s)) + 2 * pad + 1;
    return w + 1;
}

juce::Rectangle<int> Segmented::segment (int i) const
{
    const auto r = getLocalBounds().reduced (1);
    if (equal)
    {
        const float w = (float) r.getWidth() / (float) labels.size();
        return { r.getX() + (int) std::round (w * (float) i), r.getY(), (int) std::round (w * (float) (i + 1)) - (int) std::round (w * (float) i), r.getHeight() };
    }
    int x = r.getX();
    for (int k = 0; k < labels.size(); ++k)
    {
        const int w = (int) std::ceil (textWidth (fonts::barlow (px), labels[k])) + 2 * pad + (k + 1 < labels.size() ? 1 : 0);
        if (k == i)
            return { x, r.getY(), k + 1 < labels.size() ? w : r.getRight() - x, r.getHeight() };
        x += w;
    }
    return {};
}

void Segmented::paint (juce::Graphics& g)
{
    const auto& t = theme();
    for (int i = 0; i < labels.size(); ++i)
    {
        const auto r = segment (i);
        if (i == sel)
        {
            g.setColour (t.ink);
            g.fillRect (r);
        }
        if (i + 1 < labels.size())
        {
            g.setColour (t.ink);
            g.fillRect (r.getRight() - 1, r.getY(), 1, r.getHeight());
        }
        g.setColour (i == sel ? t.paper : t.ink);
        g.setFont (fonts::barlow (px));
        g.drawText (labels[i], r.withTrimmedRight (i + 1 < labels.size() ? 1 : 0), juce::Justification::centred, false);
    }
    g.setColour (t.ink);
    g.drawRect (getLocalBounds(), 1);
}

void Segmented::mouseUp (const juce::MouseEvent& e)
{
    for (int i = 0; i < labels.size(); ++i)
        if (segment (i).contains (e.getPosition()))
        {
            const bool change = i != sel;
            sel = i;
            repaint();
            if (change && onChange)
                onChange (i);
        }
}

//==============================================================================
HarmonicsView::HarmonicsView (ThemeFn t, wt::WavetableDocument& d) : theme (std::move (t)), doc (d)
{
    setMouseCursor (juce::MouseCursor::CrosshairCursor);
}

void HarmonicsView::refresh()
{
    if (dragging)
        return;
    if (analysedRevision == doc.revision() && analysedFrame == doc.current())
        return;
    partials = wt::analyse (doc.frame (doc.current()).data());
    analysedRevision = doc.revision();
    analysedFrame = doc.current();
    repaint();
}

void HarmonicsView::resized()
{
    // Design (900 wide): level row 230 tall, then labels, then the phase row 90 tall.
    auto r = getLocalBounds().toFloat();
    r.removeFromTop (14.0f + 6.0f);  // "Level ... partial n" row
    levelArea = r.removeFromTop (230.0f);
    r.removeFromTop (6.0f + 6.0f + 14.0f + 6.0f);
    phaseArea = r.removeFromTop (90.0f);
}

int HarmonicsView::barAt (float x) const
{
    if (levelArea.getWidth() <= 0.0f)
        return -1;
    return juce::jlimit (0, kShown - 1, (int) ((x - levelArea.getX()) / levelArea.getWidth() * (float) kShown));
}

juce::String HarmonicsView::readout() const
{
    const int b = hover >= 0 ? hover : selectedBar;
    const float lv = partials.level[(size_t) b];
    const juce::String db = lv > 1.0e-6f ? juce::String (juce::roundToInt (20.0f * std::log10 (lv))) + " dB" : juce::String ("silent");
    return minusSign ("partial " + juce::String (b + 1) + ": " + juce::String (lv, 2) + " (" + db + ")");
}

void HarmonicsView::paint (juce::Graphics& g)
{
    const auto& t = theme();
    const float w = (float) getWidth();
    const float sx = w / 900.0f;
    g.setFont (fonts::barlow (11.0f));
    g.setColour (t.muted);
    g.drawText ("Level", 0, 0, 200, 14, juce::Justification::centredLeft);
    g.drawText (readout(), (int) w - 300, 0, 300, 14, juce::Justification::centredRight);

    g.setColour (t.rule);
    g.fillRect (levelArea.getX(), levelArea.getBottom() - 1.0f, levelArea.getWidth(), 1.0f);
    const float barW = 10.0f * sx;
    for (int i = 0; i < kShown; ++i)
    {
        const float x = levelArea.getX() + ((float) i * 900.0f / (float) kShown + 2.0f) * sx;
        const float lv = juce::jlimit (0.0f, 1.0f, partials.level[(size_t) i]);
        const float h = juce::jmax (1.0f, lv * 220.0f);
        g.setColour (i == hover || (hover < 0 && i == selectedBar) ? t.blue : t.ink);
        g.fillRect (x, levelArea.getBottom() - h, barW, h);
    }

    const float py = phaseArea.getY() - 6.0f - 14.0f;
    g.setFont (fonts::barlow (11.0f));
    g.setColour (t.muted);
    g.drawText ("Phase", 0, (int) py, 200, 14, juce::Justification::centredLeft);
    g.drawText (minusSign ("-180") + juce::String (juce::CharPointer_UTF8 ("\xc2\xb0 to +180\xc2\xb0")), (int) w - 300, (int) py, 300, 14,
                juce::Justification::centredRight);
    const float mid = phaseArea.getY() + 45.0f;
    g.setColour (t.rule);
    g.fillRect (phaseArea.getX(), mid, phaseArea.getWidth(), 1.0f);
    for (int i = 0; i < kShown; ++i)
    {
        const float x = phaseArea.getX() + ((float) i * 900.0f / (float) kShown + 2.0f) * sx;
        const float ph = partials.level[(size_t) i] > 1.0e-5f ? partials.phase[(size_t) i] / kPi : 0.0f;
        const float h = juce::jmax (1.0f, std::abs (ph) * 42.0f);
        g.setColour (i == hover ? t.blue : t.muted);
        g.fillRect (x, ph >= 0.0f ? mid - h : mid, barW, h);
    }

    // Partial numbers.
    g.setColour (t.muted);
    g.setFont (fonts::barlow (11.0f));
    const float ny = phaseArea.getBottom() + 6.0f;
    const int marks[] = { 1, 8, 16, 24, 32, 40, 48, 56, 64 };
    for (int k = 0; k < 9; ++k)
    {
        const auto text = juce::String (marks[k]);
        const float tw = textWidth (fonts::barlow (11.0f), text);
        const float x = k == 0 ? 0.0f : (k == 8 ? w - tw : (w - tw) * (float) k / 8.0f);
        g.drawText (text, juce::Rectangle<float> (x, ny, tw + 2.0f, 14.0f), juce::Justification::centredLeft);
    }
}

void HarmonicsView::mouseMove (const juce::MouseEvent& e)
{
    const int b = levelArea.getUnion (phaseArea).contains (e.position.x, juce::jlimit (levelArea.getY(), phaseArea.getBottom() - 1.0f, e.position.y))
                      && (e.position.y < levelArea.getBottom() || e.position.y >= phaseArea.getY())
                    ? barAt (e.position.x) : -1;
    if (b != hover)
    {
        hover = b;
        repaint();
    }
}

void HarmonicsView::mouseExit (const juce::MouseEvent&)
{
    hover = -1;
    repaint();
}

void HarmonicsView::paintAt (juce::Point<float> p, bool phase)
{
    const int b = barAt (p.x);
    if (b < 0)
        return;
    if (phase)
    {
        // Phase row: centre = 0, up = +180; Alt-drag in the level row uses the level row's height.
        const auto area = p.y >= phaseArea.getY() ? phaseArea : levelArea;
        const float mid = area.getCentreY();
        const float v = juce::jlimit (-1.0f, 1.0f, (mid - p.y) / (area.getHeight() * 0.5f * 0.95f));
        partials.phase[(size_t) b] = v * kPi;
        if (partials.level[(size_t) b] < 1.0e-5f)
            partials.level[(size_t) b] = 0.0f;  // phase of a silent partial is kept but inaudible
    }
    else
        partials.level[(size_t) b] = juce::jlimit (0.0f, 1.0f, (levelArea.getBottom() - p.y) / 220.0f);
    selectedBar = b;
    hover = b;
}

void HarmonicsView::commit (bool newStep)
{
    auto f = doc.frame (doc.current());
    wt::synthesise (partials, f.data(), wt::kNumPartials, true);
    if (newStep)
        doc.beginEdit();
    doc.setFrame (doc.current(), std::move (f));
    analysedRevision = doc.revision();
    analysedFrame = doc.current();
    repaint();
    if (onEdited)
        onEdited();
}

void HarmonicsView::mouseDown (const juce::MouseEvent& e)
{
    refresh();
    dragging = true;
    dragPhase = e.mods.isAltDown() || e.position.y >= phaseArea.getY() - 6.0f;
    lastDrag = e.position;
    paintAt (e.position, dragPhase);
    commit (true);
}

void HarmonicsView::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging)
        return;
    // Every bar between the previous and this mouse position (fast drags skip none).
    const int b0 = barAt (lastDrag.x), b1 = barAt (e.position.x);
    const int steps = std::abs (b1 - b0);
    for (int s = 1; s <= steps; ++s)
    {
        const float t = (float) s / (float) steps;
        paintAt (lastDrag + (e.position - lastDrag) * t, dragPhase);
    }
    paintAt (e.position, dragPhase);
    lastDrag = e.position;
    commit (false);
}

void HarmonicsView::mouseUp (const juce::MouseEvent&)
{
    if (! dragging)
        return;
    dragging = false;
    doc.endEdit();
}

void HarmonicsView::oddOnly()
{
    refresh();
    for (int k = 2; k <= wt::kNumPartials; k += 2)
        partials.level[(size_t) k - 1] = 0.0f;
    commit (true);
    doc.endEdit();
}

void HarmonicsView::clearAbove (int partial)
{
    refresh();
    for (int k = partial + 1; k <= wt::kNumPartials; ++k)
        partials.level[(size_t) k - 1] = 0.0f;
    commit (true);
    doc.endEdit();
}

void HarmonicsView::resetPhases()
{
    refresh();
    std::fill (partials.phase.begin(), partials.phase.end(), 0.0f);
    commit (true);
    doc.endEdit();
}

//==============================================================================
AudioView::AudioView (ThemeFn t) : theme (std::move (t))
{
    replace = makeButton ("Replace table with 64 frames", true, 13.0f);
    replace->onClick = [this] { if (onReplace) onReplace(); };
    addAndMakeVisible (*replace);
}

bool AudioView::loadFile (const juce::File& f, juce::String& error)
{
    wt::AudioSource src;
    if (! wt::loadAudioFile (f, src, error))
        return false;
    setSource (std::move (src));
    return true;
}

void AudioView::setSource (wt::AudioSource src)
{
    source = std::move (src);
    slice.start = (int) (0.1 * source.length());
    slice.end = (int) (0.9 * source.length());
    if (slice.end - slice.start < 4096)
    {
        slice.start = 0;
        slice.end = source.length();
    }
    redetect();
    rebuildOverview();
    repaint();
}

void AudioView::redetect()
{
    detected = wt::detectPeriod (source, slice.start, slice.end);
    slice.periodSamples = detected;
    replace->setButtonText ("Replace table with " + juce::String (slice.numFrames) + " frames");
    replace->setEnabled (hasSource());
}

std::vector<wt::Frame> AudioView::buildFrames() const
{
    return wt::sliceToFrames (source, slice);
}

void AudioView::rebuildOverview()
{
    overview.clear();
    const int cols = juce::jmax (1, (int) wave.getWidth());
    const int n = source.length();
    if (n == 0)
        return;
    float peak = 1.0e-6f;
    for (float v : source.mono)
        peak = juce::jmax (peak, std::abs (v));
    for (int c = 0; c < cols; ++c)
    {
        const int i0 = (int) ((long long) c * n / cols), i1 = juce::jmax (i0 + 1, (int) ((long long) (c + 1) * n / cols));
        float lo = 1.0f, hi = -1.0f;
        for (int i = i0; i < i1 && i < n; ++i)
        {
            lo = juce::jmin (lo, source.mono[(size_t) i] / peak);
            hi = juce::jmax (hi, source.mono[(size_t) i] / peak);
        }
        overview.emplace_back (lo, hi);
    }
}

void AudioView::resized()
{
    auto r = getLocalBounds().toFloat();
    wave = r.removeFromTop (190.0f);
    r.removeFromTop (14.0f);
    labels = r.removeFromTop (14.0f);
    r.removeFromTop (14.0f);
    grid = r.removeFromTop (96.0f);
    r.removeFromTop (14.0f);
    auto buttonRow = r.removeFromTop (32.0f).toNearestInt();
    const int bw = (int) textWidth (fonts::barlow (13.0f, fonts::Weight::SemiBold), "Replace table with 256 frames") + 34;
    replace->setBounds (buttonRow.removeFromRight (bw));

    const float colW = grid.getWidth() / 3.0f;
    pitchRadio = { grid.getX(), grid.getY() + 14.0f + 15.0f + 8.0f, colW - 16.0f, 18.0f };
    fixedRadio = pitchRadio.translated (0.0f, 26.0f);
    framesMenu = { grid.getX() + colW + 16.0f, pitchRadio.getY(), colW - 32.0f, 18.0f };
    normRow = { grid.getX() + 2.0f * colW + 16.0f, pitchRadio.getY(), colW - 16.0f, 18.0f };
    seamRow = normRow.translated (0.0f, 26.0f);
    rebuildOverview();
}

float AudioView::xForSample (double s) const
{
    const int n = juce::jmax (1, source.length());
    return wave.getX() + (float) (s / n) * wave.getWidth();
}

double AudioView::sampleForX (float x) const
{
    return juce::jlimit (0.0, (double) source.length(), (double) ((x - wave.getX()) / wave.getWidth()) * source.length());
}

void AudioView::paint (juce::Graphics& g)
{
    const auto& t = theme();
    if (! hasSource())
    {
        g.setColour (t.rule);
        g.drawRect (wave, 1.0f);
        g.setColour (t.muted);
        g.setFont (fonts::barlow (14.0f));
        g.drawText ("Choose a file or drop any audio file here: a recording, a loop, a voice.", wave, juce::Justification::centred);
    }
    else
    {
        const float xs = xForSample (slice.start), xe = xForSample (slice.end);
        g.setColour (t.fill);
        g.fillRect (wave.withRight (xs));
        g.fillRect (wave.withLeft (xe));
        g.setColour (t.ink);
        const float mid = wave.getCentreY(), amp = 80.0f * wave.getHeight() / 190.0f;
        juce::Path p;
        for (size_t c = 0; c < overview.size(); ++c)
        {
            const float x = wave.getX() + (float) c + 0.5f;
            p.startNewSubPath (x, mid - overview[c].second * amp);
            p.lineTo (x, mid - overview[c].first * amp + 0.5f);
        }
        g.strokePath (p, juce::PathStrokeType (1.0f));

        // Frame boundaries (blue), at most 64 lines.
        const auto starts = wt::sliceStarts (source, slice);
        const int stepEvery = juce::jmax (1, (int) starts.size() / 64);
        g.setColour (t.blue);
        for (size_t k = 1; k < starts.size(); k += (size_t) stepEvery)
            g.fillRect (std::round (xForSample (starts[k])), wave.getY(), 1.0f, wave.getHeight());
        g.setColour (t.ink);
        g.fillRect (xs - 1.0f, wave.getY(), 2.0f, wave.getHeight());
        g.fillRect (xe - 1.0f, wave.getY(), 2.0f, wave.getHeight());
    }

    g.setFont (fonts::barlow (11.0f));
    g.setColour (t.muted);
    const double sr = source.sampleRate > 0 ? source.sampleRate : 48000.0;
    g.drawText ("Start " + juce::String (slice.start / sr, 2) + " s (drag)", labels, juce::Justification::centredLeft);
    g.drawText ("Blue lines: frame boundaries", labels, juce::Justification::centred);
    g.drawText ("End " + juce::String (slice.end / sr, 2) + " s (drag)", labels, juce::Justification::centredRight);

    // Settings: three columns under a rule.
    g.setColour (t.rule);
    g.fillRect (grid.getX(), grid.getY(), grid.getWidth(), 1.0f);
    const float colW = grid.getWidth() / 3.0f;
    g.fillRect (grid.getX() + colW, grid.getY(), 1.0f, grid.getHeight());
    g.fillRect (grid.getX() + 2.0f * colW, grid.getY(), 1.0f, grid.getHeight());
    auto label = [&] (const juce::String& s, float x)
    {
        drawSectionLabel (g, t, s, { x, grid.getY() + 14.0f, colW - 32.0f, 15.0f });
    };
    label ("SLICING", grid.getX());
    label ("FRAMES", grid.getX() + colW + 16.0f);
    label ("CLEAN UP", grid.getX() + 2.0f * colW + 16.0f);

    const bool pitched = slice.slicing == wt::Slicing::PitchDetected;
    const double hz = detectedHz();
    auto row = [&] (juce::Rectangle<float> r, bool on, bool round, const juce::String& text, bool dimText)
    {
        drawCheck (g, t, juce::Rectangle<float> (r.getX(), r.getCentreY() - 5.0f, 10.0f, 10.0f), on, round);
        g.setColour (dimText ? t.muted : t.ink);
        g.setFont (fonts::barlow (14.0f));
        g.drawText (text, r.withTrimmedLeft (18.0f), juce::Justification::centredLeft, true);
    };
    row (pitchRadio, pitched, true,
         "Pitch-detected: " + (hz > 0.0 ? juce::String (hz, 1) + " Hz (" + wt::noteName (hz) + ")" : juce::String ("no clear pitch")), ! pitched);
    row (fixedRadio, ! pitched, true, "Fixed size: 2048 samples", pitched);

    g.setFont (fonts::barlow (14.0f));
    const auto count = juce::String (slice.numFrames) + " frames";
    const float cw = textWidth (fonts::barlow (14.0f), count);
    g.setColour (t.ink);
    g.drawText (count, framesMenu.withWidth (cw + 2.0f), juce::Justification::centredLeft);
    g.fillRect (framesMenu.getX(), framesMenu.getBottom() - 1.0f, cw, 1.0f);
    g.drawText (", evenly spaced", framesMenu.withTrimmedLeft (cw), juce::Justification::centredLeft);
    g.setColour (t.muted);
    g.setFont (fonts::barlow (13.0f));
    g.drawText ("Each slice is resampled to 2048 samples.", framesMenu.translated (0.0f, 26.0f), juce::Justification::centredLeft, true);

    row (normRow, slice.normalizeEach, false, "Normalize each frame", false);
    row (seamRow, slice.fixSeam, false, "Remove DC, fix loop seam", false);
}

void AudioView::mouseMove (const juce::MouseEvent& e)
{
    const bool nearHandle = hasSource() && wave.contains (e.position)
                            && (std::abs (e.position.x - xForSample (slice.start)) < 6.0f || std::abs (e.position.x - xForSample (slice.end)) < 6.0f);
    setMouseCursor (nearHandle ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
}

void AudioView::mouseDown (const juce::MouseEvent& e)
{
    dragging = 0;
    if (wave.contains (e.position))
    {
        if (! hasSource())
        {
            if (onChooseFile)
                onChooseFile();
            return;
        }
        const float ds = std::abs (e.position.x - xForSample (slice.start)), de = std::abs (e.position.x - xForSample (slice.end));
        dragging = ds <= de ? 1 : 2;
        mouseDrag (e);
        return;
    }
    if (pitchRadio.contains (e.position))
        slice.slicing = wt::Slicing::PitchDetected;
    else if (fixedRadio.contains (e.position))
        slice.slicing = wt::Slicing::FixedSize;
    else if (normRow.contains (e.position))
        slice.normalizeEach = ! slice.normalizeEach;
    else if (seamRow.contains (e.position))
        slice.fixSeam = ! slice.fixSeam;
    else if (framesMenu.contains (e.position))
    {
        juce::PopupMenu m;
        for (int n : { 8, 16, 32, 64, 128, 256 })
            m.addItem (n, juce::String (n) + " frames", true, n == slice.numFrames);
        juce::Component::SafePointer<AudioView> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withTargetScreenArea (
                             localAreaToGlobal (framesMenu.toNearestInt())),
                         [safe] (int r)
                         {
                             if (safe == nullptr || r <= 0)
                                 return;
                             safe->slice.numFrames = r;
                             safe->redetect();
                             safe->repaint();
                         });
        return;
    }
    else
        return;
    redetect();
    repaint();
}

void AudioView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging == 0)
        return;
    const int s = (int) sampleForX (e.position.x);
    const int minSpan = 2048;
    if (dragging == 1)
        slice.start = juce::jlimit (0, juce::jmax (0, slice.end - minSpan), s);
    else
        slice.end = juce::jlimit (juce::jmin (source.length(), slice.start + minSpan), source.length(), s);
    repaint();
}

void AudioView::mouseUp (const juce::MouseEvent&)
{
    if (dragging != 0)
    {
        dragging = 0;
        redetect();  // the region changed: find its pitch again
        repaint();
    }
}

//==============================================================================
FrameStrip::FrameStrip (ThemeFn t, wt::WavetableDocument& d) : theme (std::move (t)), doc (d)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

int FrameStrip::thumbWidth() const
{
    const int n = doc.numFrames();
    const int fit = n > 0 ? (available - (n - 1) * kGap) / n : available;
    return juce::jlimit (kMinThumb, 60, fit);
}

int FrameStrip::contentWidth (int avail) const
{
    const int n = doc.numFrames();
    const int w = thumbWidth();
    return juce::jmax (avail, n * w + (n - 1) * kGap);
}

void FrameStrip::paint (juce::Graphics& g)
{
    const auto& t = theme();
    const int w = thumbWidth();
    const auto clip = g.getClipBounds();
    for (int i = 0; i < doc.numFrames(); ++i)
    {
        const juce::Rectangle<int> r (i * (w + kGap), 0, w, kThumbHeight);
        if (! r.intersects (clip))
            continue;
        const bool cur = i == doc.current(), sel = doc.isSelected (i);
        if (cur)
        {
            g.setColour (t.fill);
            g.fillRect (r);
        }
        const float sx = (float) w / 30.0f;
        g.setColour (t.ink);
        g.strokePath (framePath (doc.frame (i), 20, (float) r.getX() + 2.0f * sx, 26.0f * sx, 14.0f, 11.0f),
                      juce::PathStrokeType (cur ? 1.6f : 1.0f));
        g.setColour (cur ? t.ink : (sel ? t.blue : t.rule));
        g.drawRect (r, 1);
        g.setColour (cur ? t.ink : t.muted);
        g.setFont (fonts::barlow (9.0f));
        g.drawText (juce::String (i + 1), r.withTrimmedTop (28), juce::Justification::centredTop, false);
    }
}

void FrameStrip::mouseDown (const juce::MouseEvent& e)
{
    const int w = thumbWidth();
    const int i = e.x / (w + kGap);
    if (i >= 0 && i < doc.numFrames() && onClick)
        onClick (i, e.mods.isShiftDown());
}

//==============================================================================
StackView::StackView (ThemeFn t, wt::WavetableDocument& d) : theme (std::move (t)), doc (d)
{
    setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
}

void StackView::paint (juce::Graphics& g)
{
    const auto& t = theme();
    const int n = doc.numFrames();
    const int lines = juce::jmin (n, 16);
    // Mockup geometry (340 x 230): frame f of 16 at x 20 + 9 f, baseline 170 - 8 f, width 190, amplitude 34.
    const float depth = 15.0f;
    auto place = [&] (float d01) { return std::pair<float, float> { 20.0f + d01 * depth * 9.0f, 170.0f - d01 * depth * 8.0f }; };
    const float curD = n > 1 ? (float) doc.current() / (float) (n - 1) : 0.0f;
    for (int k = lines - 1; k >= 0; --k)
    {
        const float d01 = lines > 1 ? (float) k / (float) (lines - 1) : 0.0f;
        const int f = (int) std::lround (d01 * (float) (n - 1));
        if (f == doc.current())
            continue;
        const auto [x, y] = place (d01);
        g.setColour (t.dim);
        g.strokePath (framePath (doc.frame (f), 40, x, 190.0f, y, 34.0f), juce::PathStrokeType (0.8f));
    }
    // The current frame, heavy, at its own depth (drawn over the frames in front of it).
    const auto [cx, cy] = place (curD);
    g.setColour (t.ink);
    g.strokePath (framePath (doc.frame (doc.current()), 120, cx, 190.0f, cy, 34.0f), juce::PathStrokeType (2.0f));
}

void StackView::mouseDown (const juce::MouseEvent&)
{
    dragStartPos = position;
}

void StackView::mouseDrag (const juce::MouseEvent& e)
{
    // Up and to the right moves back through the stack (higher position).
    const float d = ((float) e.getDistanceFromDragStartX() * 0.5f - (float) e.getDistanceFromDragStartY()) / 160.0f;
    position = juce::jlimit (0.0f, 1.0f, dragStartPos + d);
    if (onPosition)
        onPosition (position);
}

void StackView::mouseUp (const juce::MouseEvent&)
{
    if (onDragEnd)
        onDragEnd();
}

} // namespace autosynth::ui
