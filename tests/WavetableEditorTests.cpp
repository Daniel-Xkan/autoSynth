// The wavetable editor: drawing and snap maths, partials (frame -> partials -> frame), shaping
// tools, in-between frames, audio slicing (fixed size and pitch-detected on a known tone),
// presets with an edited table (name, description, between-frames mode), live table swaps
// (click-free, no audio-thread allocation), Cancel and Done, and the AI reading the table's
// name and description.

#include "AllocTracking.h"

#include "ai/AiAgent.h"
#include "ai/MockProvider.h"
#include "ai/PatchTools.h"
#include "ai/WavetableDescriber.h"
#include "plugin/PluginEditor.h"
#include "ui/EditorRoot.h"
#include "ui/EditorSession.h"
#include "ui/wavetable/WavetableEditSession.h"
#include "ui/wavetable/WavetableEditor.h"

#include "dsp/UserWavetable.h"
#include "engine/SynthEngine.h"
#include "plugin/PluginProcessor.h"
#include "preset/Preset.h"
#include "ui/draw/DrawMath.h"
#include "wavetable/AudioSlicer.h"
#include "wavetable/FrameDsp.h"
#include "wavetable/WavetableDocument.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace autosynth;
using Catch::Approx;

namespace
{
constexpr double kTwoPi = 6.283185307179586;

float maxDiff (const std::vector<float>& a, const std::vector<float>& b)
{
    float d = 0.0f;
    for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
        d = std::max (d, std::abs (a[i] - b[i]));
    return d;
}

// A band-limited test frame from a few partials.
wt::Frame partialFrame (std::initializer_list<std::tuple<int, float, float>> parts)
{
    wt::Frame f ((size_t) wt::kFrameSize, 0.0f);
    for (auto [n, a, ph] : parts)
        for (int i = 0; i < wt::kFrameSize; ++i)
            f[(size_t) i] += a * (float) std::sin (kTwoPi * n * i / wt::kFrameSize + ph);
    return f;
}

WavetableData tableOf (const std::vector<wt::Frame>& frames, const juce::String& name = "Test")
{
    WavetableData d;
    d.name = name;
    d.numFrames = (int) frames.size();
    for (const auto& f : frames)
        d.samples.insert (d.samples.end(), f.begin(), f.end());
    return d;
}
} // namespace

//==============================================================================
TEST_CASE ("Draw maths: snapping across and up/down", "[wteditor][draw]")
{
    draw::Range r;  // -1..1
    draw::Snap off;
    CHECK (off.x (0.337f) == Approx (0.337f));
    CHECK (off.y (0.41f, r) == Approx (0.41f));
    CHECK (off.y (1.7f, r) == Approx (1.0f));  // clamped to the range

    draw::Snap s { 16, 8 };
    CHECK (s.x (0.337f) == Approx (5.0f / 16.0f));   // 0.3125
    CHECK (s.x (0.97f) == Approx (1.0f));
    CHECK (s.y (0.41f, r) == Approx (0.5f));          // levels every 0.25
    CHECK (s.y (-0.9f, r) == Approx (-1.0f));
    CHECK (s.y (0.1f, r) == Approx (0.0f));

    draw::Range unipolar { 0.0f, 1.0f };  // an LFO
    draw::Snap s4 { 0, 4 };
    CHECK (s4.y (0.6f, unipolar) == Approx (0.5f));
    CHECK (s4.y (0.65f, unipolar) == Approx (0.75f));
}

TEST_CASE ("Draw maths: line and freehand strokes", "[wteditor][draw]")
{
    draw::Range r;
    std::vector<float> s (64, 0.0f);
    draw::writeLine (s, 0.75f, 1.0f, 0.25f, -1.0f, r);  // drawn right to left
    CHECK (s[16] == Approx (-1.0f));
    CHECK (s[32] == Approx (0.0f));
    CHECK (s[48] == Approx (1.0f));
    CHECK (s[8] == 0.0f);  // outside the line: untouched
    CHECK (s[56] == 0.0f);

    // Freehand with snap across: every touched cell is flat at the snapped height.
    std::vector<float> f (64, 0.0f);
    draw::freehandSegment (f, 0.0f, 0.3f, 0.5f, 0.3f, { 4, 4 }, r);
    for (int i = 0; i < 32; ++i)
        CHECK (f[(size_t) i] == Approx (0.5f));
    for (int i = 32; i < 48; ++i)  // the stroke ends at the edge of cell 2: it is touched
        CHECK (f[(size_t) i] == Approx (0.5f));
    CHECK (f[60] == 0.0f);

    // Without snap: a line through the samples, y clamped to the range.
    std::vector<float> g (64, 0.0f);
    draw::freehandSegment (g, 0.0f, -2.0f, 1.0f, 2.0f, {}, r);
    CHECK (g[0] == Approx (-1.0f));
    CHECK (g[32] == Approx (0.0f));
}

TEST_CASE ("Draw maths: curve points, bends and handles", "[wteditor][draw]")
{
    draw::Curve c;
    c.points = { { 0.0f, 0.0f }, { 0.5f, 1.0f }, { 1.0f, 0.0f } };
    c.bends = { 0.0f, 0.0f };
    CHECK (c.valueAt (0.25f) == Approx (0.5f));
    CHECK (c.valueAt (0.75f) == Approx (0.5f));

    // The handle sits on the curve at the segment's middle; moving it sets a bend that puts the
    // middle exactly there.
    const auto h = c.handle (0);
    CHECK (h.x == Approx (0.25f));
    CHECK (h.y == Approx (0.5f));
    c.bends[0] = c.bendForHandle (0, 0.8f);
    CHECK (c.bends[0] > 0.0f);
    CHECK (c.handle (0).y == Approx (0.8f).margin (1e-4));
    CHECK (c.valueAt (0.0f) == Approx (0.0f));  // the ends do not move
    CHECK (c.valueAt (0.5f) == Approx (1.0f));
    c.bends[0] = c.bendForHandle (0, 0.2f);
    CHECK (c.bends[0] < 0.0f);
    CHECK (c.handle (0).y == Approx (0.2f).margin (1e-4));

    // Points stay sorted: a point moves only between its neighbours; the ends only up and down.
    c.movePoint (1, 1.5f, 0.3f);
    CHECK (c.points[1].x < 1.0f);
    CHECK (c.points[1].y == Approx (0.3f));
    c.movePoint (0, 0.4f, -0.5f);
    CHECK (c.points[0].x == 0.0f);
    CHECK (c.points[0].y == Approx (-0.5f));

    const int at = c.insertPoint (0.2f, 0.9f);
    CHECK (at == 1);
    CHECK (c.points.size() == 4);
    CHECK (c.bends.size() == 3);
    CHECK (c.removePoint (at));
    CHECK_FALSE (c.removePoint (0));  // never an end point
    CHECK (c.points.size() == 3);

    std::vector<float> s (8);
    c.render (s);
    CHECK (s[0] == Approx (-0.5f));
}

TEST_CASE ("Draw maths: fitting a curve to a drawn shape", "[wteditor][draw]")
{
    // A triangle is found as its corners.
    const auto tri = wt::makeShape (wt::Shape::Triangle);
    const auto c = draw::fitCurve (tri);
    REQUIRE (c.points.size() >= 3);
    REQUIRE (c.points.size() <= 6);
    std::vector<float> back (tri.size());
    c.render (back);
    CHECK (maxDiff (back, tri) < 0.03f);

    // Noise is thinned to the point limit.
    const auto noise = wt::makeShape (wt::Shape::Noise, 7);
    CHECK (draw::fitCurve (noise, 0.02f, 32).points.size() <= 32);
}

//==============================================================================
TEST_CASE ("Partials: a sine is partial 1 at level 1, phase 0", "[wteditor][harmonics]")
{
    const auto sine = wt::makeShape (wt::Shape::Sine);
    const auto p = wt::analyse (sine.data());
    CHECK (p.level[0] == Approx (1.0f).margin (1e-4));
    CHECK (p.phase[0] == Approx (0.0f).margin (1e-3));
    for (int k = 1; k < 64; ++k)
        CHECK (p.level[(size_t) k] < 1e-4f);

    // A cosine is a sine a quarter cycle ahead: phase +pi/2.
    const auto cosine = partialFrame ({ { 3, 0.5f, 1.5707963f } });
    const auto pc = wt::analyse (cosine.data());
    CHECK (pc.level[2] == Approx (0.5f).margin (1e-4));
    CHECK (pc.phase[2] == Approx (1.5707963f).margin (1e-3));
}

TEST_CASE ("Partials: frame -> partials -> frame round trip", "[wteditor][harmonics]")
{
    for (auto shape : { wt::Shape::Saw, wt::Shape::Square, wt::Shape::Triangle, wt::Shape::Noise })
    {
        const auto f = wt::makeShape (shape, 3);
        auto p = wt::analyse (f.data());
        wt::Frame back ((size_t) wt::kFrameSize);
        wt::synthesise (p, back.data(), wt::kNumPartials, true);
        CHECK (maxDiff (back, f) < 1e-4f);
    }

    // Editing partials: level and phase of one partial change only that partial.
    auto f = partialFrame ({ { 1, 0.8f, 0.0f }, { 5, 0.2f, 0.4f } });
    auto p = wt::analyse (f.data());
    CHECK (p.level[4] == Approx (0.2f).margin (1e-4));
    CHECK (p.phase[4] == Approx (0.4f).margin (1e-3));
    p.level[4] = 0.5f;
    p.phase[4] = -1.0f;
    const auto edited = wt::synthesise (p);
    CHECK (maxDiff (edited, partialFrame ({ { 1, 0.8f, 0.0f }, { 5, 0.5f, -1.0f } })) < 1e-4f);

    // Band limit: partials above the limit are left out.
    const auto saw = wt::makeShape (wt::Shape::Saw);
    const auto limited = wt::synthesise (wt::analyse (saw.data()), 32);
    const auto pl = wt::analyse (limited.data());
    CHECK (pl.level[31] > 0.01f);
    for (int k = 32; k < wt::kNumPartials; ++k)
        CHECK (pl.level[(size_t) k] < 1e-4f);
}

//==============================================================================
TEST_CASE ("Shaping tools", "[wteditor][shape]")
{
    auto f = partialFrame ({ { 1, 0.4f, 0.0f }, { 2, 0.2f, 0.3f } });
    for (auto& v : f)
        v += 0.25f;  // DC

    auto dc = f;
    wt::removeDc (dc);
    double mean = 0.0;
    for (float v : dc)
        mean += v;
    CHECK (std::abs (mean / wt::kFrameSize) < 1e-6);

    auto norm = f;
    wt::normalize (norm);
    CHECK (wt::peakOf (norm) == Approx (1.0f));
    wt::Frame silent ((size_t) wt::kFrameSize, 0.0f);
    wt::normalize (silent);
    CHECK (wt::peakOf (silent) == 0.0f);

    auto inv = f;
    wt::invert (inv);
    CHECK (inv[100] == Approx (-f[100]));

    auto rev = f;
    wt::reverse (rev);
    CHECK (rev[0] == Approx (f[wt::kFrameSize - 1]));
    CHECK (rev[10] == Approx (f[wt::kFrameSize - 11]));

    // Mirror: the second half is the first played backwards; a saw becomes a rise and fall.
    auto mir = wt::makeShape (wt::Shape::Saw);
    const auto saw = mir;
    wt::mirror (mir);
    CHECK (mir[wt::kFrameSize / 2 + 5] == Approx (mir[wt::kFrameSize / 2 - 6]));
    CHECK (mir[100] == saw[100]);  // the first half is kept
    CHECK (mir[wt::kFrameSize - 1] == Approx (saw[0]));

    // Smooth: high partials go, low ones stay.
    auto sm = wt::makeShape (wt::Shape::Square);
    const auto before = wt::analyse (sm.data());
    wt::smooth (sm, 64);
    const auto after = wt::analyse (sm.data());
    CHECK (after.level[0] == Approx (before.level[0]).epsilon (0.01));
    for (int k = 64; k < wt::kNumPartials; ++k)
        CHECK (after.level[(size_t) k] < 1e-4f);

    // Crossfade (loop seam): the end meets the start.
    auto seam = wt::makeShape (wt::Shape::Saw);
    for (int i = 0; i < wt::kFrameSize; ++i)
        seam[(size_t) i] = (float) i / wt::kFrameSize;  // a ramp: big step at the seam
    wt::fixLoopSeam (seam, 64);
    CHECK (std::abs (seam[wt::kFrameSize - 1] - seam[0]) < 0.02f);
    CHECK (seam[1000] == Approx (1000.0f / wt::kFrameSize));  // the middle is untouched
}

TEST_CASE ("Document: frames, selection, shaping on selected frames, undo", "[wteditor][doc]")
{
    wt::WavetableDocument doc;
    CHECK (doc.numFrames() == 1);
    doc.load (tableOf ({ wt::makeShape (wt::Shape::Sine), wt::makeShape (wt::Shape::Saw), wt::makeShape (wt::Shape::Square) }));
    CHECK (doc.numFrames() == 3);
    CHECK (doc.takeChangedFrames().all);

    doc.setCurrent (1);
    doc.duplicateFrame();
    CHECK (doc.numFrames() == 4);
    CHECK (doc.current() == 2);
    CHECK (doc.frame (2) == doc.frame (1));
    CHECK (doc.allFrames()[2] == doc.allFrames()[1]);  // shared until edited

    doc.addFrame();  // halfway between the current frame and the next one
    CHECK (doc.numFrames() == 5);
    CHECK (doc.frame (3)[700] == Approx (0.5f * (doc.frame (2)[700] + doc.frame (4)[700])));

    doc.takeChangedFrames();
    doc.selectRange (3, 1);
    CHECK (doc.selectionFirst() == 1);
    CHECK (doc.selectionLast() == 3);
    doc.apply (wt::WavetableDocument::Op::Invert);
    const auto ch = doc.takeChangedFrames();
    CHECK_FALSE (ch.all);
    CHECK (ch.frames == std::set<int> { 1, 2, 3 });
    CHECK (doc.frame (0)[100] > 0.0f);  // not selected: untouched

    CHECK (doc.undo());
    CHECK (doc.frame (1) == wt::makeShape (wt::Shape::Saw));
    CHECK (doc.redo());
    CHECK (doc.frame (1)[100] == Approx (-wt::makeShape (wt::Shape::Saw)[100]));

    doc.removeFrames();  // the selection
    CHECK (doc.numFrames() == 2);
    doc.clear();
    CHECK (doc.numFrames() == 1);
    CHECK (doc.undo());
    CHECK (doc.numFrames() == 2);

    // A drag is one undo step however many times the frame changes.
    doc.setCurrent (0);
    const auto start = doc.frame (0);
    doc.beginEdit();
    for (int i = 0; i < 5; ++i)
    {
        auto f = doc.frame (0);
        f[(size_t) i] = 0.9f;
        doc.setFrame (0, f);
    }
    doc.endEdit();
    CHECK (doc.undo());
    CHECK (doc.frame (0) == start);

    // Never more than 256 frames, never fewer than 1.
    wt::WavetableDocument big;
    big.replaceAll (std::vector<wt::Frame> (300, wt::makeShape (wt::Shape::Sine)));
    CHECK (big.numFrames() == 256);
    big.addFrame();
    big.duplicateFrame();
    CHECK (big.numFrames() == 256);
    big.selectRange (0, 255);
    big.removeFrames();
    CHECK (big.numFrames() >= 1);
}

TEST_CASE ("Interpolation: in-between frames (crossfade and spectral)", "[wteditor][interp]")
{
    const auto a = partialFrame ({ { 1, 1.0f, 0.0f } });
    const auto b = partialFrame ({ { 3, 0.6f, 0.0f } });
    std::vector<wt::Frame> frames (9, wt::Frame ((size_t) wt::kFrameSize, 0.0f));
    frames.front() = a;
    frames.back() = b;

    wt::WavetableDocument doc;
    doc.load (tableOf (frames));
    CHECK_FALSE (doc.interpolateSelection (false));  // needs a range
    doc.selectRange (0, 8);
    REQUIRE (doc.interpolateSelection (false));
    CHECK (doc.frame (0) == a);
    CHECK (doc.frame (8) == b);
    for (int i = 1; i < 8; ++i)
    {
        const float t = (float) i / 8.0f;
        CHECK (doc.frame (i)[333] == Approx (a[333] + t * (b[333] - a[333])).margin (1e-6));
    }

    // Spectral: each partial's level moves linearly.
    REQUIRE (doc.undo());
    doc.selectRange (0, 8);
    REQUIRE (doc.interpolateSelection (true));
    const auto p4 = wt::analyse (doc.frame (4).data());
    CHECK (p4.level[0] == Approx (0.5f).margin (1e-3));
    CHECK (p4.level[2] == Approx (0.3f).margin (1e-3));

    // Spectral blend keeps the level of a partial whose phase moves (a crossfade would cancel it).
    const auto s0 = partialFrame ({ { 2, 1.0f, 0.0f } });
    const auto s1 = partialFrame ({ { 2, 1.0f, 3.14159f } });
    CHECK (wt::analyse (wt::blendFrames (s0, s1, 0.5f, wt::Blend::Spectral).data()).level[1] == Approx (1.0f).margin (1e-3));
    CHECK (wt::analyse (wt::blendFrames (s0, s1, 0.5f, wt::Blend::Crossfade).data()).level[1] < 0.01f);
}

//==============================================================================
namespace
{
wt::AudioSource tone (double hz, double seconds, double sr, bool saw)
{
    wt::AudioSource src;
    src.name = "tone.wav";
    src.sampleRate = sr;
    src.mono.resize ((size_t) (seconds * sr));
    for (size_t i = 0; i < src.mono.size(); ++i)
    {
        const double ph = std::fmod ((double) i * hz / sr, 1.0);
        src.mono[i] = saw ? (float) (0.8 * (2.0 * ph - 1.0)) : (float) (0.7 * std::sin (kTwoPi * ph));
    }
    return src;
}

double correlation (const wt::Frame& a, const wt::Frame& b)
{
    double ab = 0, aa = 0, bb = 0;
    for (size_t i = 0; i < a.size(); ++i)
    {
        ab += (double) a[i] * b[i];
        aa += (double) a[i] * a[i];
        bb += (double) b[i] * b[i];
    }
    return ab / std::sqrt (aa * bb + 1e-30);
}
} // namespace

TEST_CASE ("Audio to wavetable: fixed-size slices", "[wteditor][audio]")
{
    auto src = tone (220.0, 1.0, 48000.0, false);
    // Mark each 2048-sample block so slices can be traced.
    wt::SliceSettings s;
    s.slicing = wt::Slicing::FixedSize;
    s.start = 4800;
    s.end = 4800 + 8 * 2048;
    s.numFrames = 8;
    s.normalizeEach = false;
    s.fixSeam = false;
    const auto starts = wt::sliceStarts (src, s);
    REQUIRE (starts.size() == 8);
    CHECK (starts[0] == Approx (4800.0));
    CHECK (starts[7] == Approx (4800.0 + 7 * 2048));  // evenly spaced, last slice ends at End

    const auto frames = wt::sliceToFrames (src, s);
    REQUIRE (frames.size() == 8);
    // Frames are the file's samples as they are (one gain for the whole table).
    const float g = frames[0][50] / src.mono[4850];
    CHECK (frames[3][17] == Approx (src.mono[(size_t) (4800 + 3 * 2048 + 17)] * g).margin (1e-5));

    s.numFrames = 64;  // more slices than fit side by side: they overlap, still evenly spaced
    CHECK (wt::sliceToFrames (src, s).size() == 64);
    s.normalizeEach = true;
    for (const auto& f : wt::sliceToFrames (src, s))
        CHECK (wt::peakOf (f) == Approx (1.0f));
}

TEST_CASE ("Audio to wavetable: pitch-detected slices of a known tone", "[wteditor][audio]")
{
    const double hz = 130.81;  // C3
    auto src = tone (hz, 1.5, 48000.0, true);
    const double period = wt::detectPeriod (src, 0, src.length());
    REQUIRE (period > 0.0);
    CHECK (48000.0 / period == Approx (hz).epsilon (0.005));
    CHECK (wt::noteName (48000.0 / period) == "C3");

    wt::SliceSettings s;
    s.slicing = wt::Slicing::PitchDetected;
    s.periodSamples = period;
    s.start = 0;
    s.end = src.length();
    s.numFrames = 16;
    const auto frames = wt::sliceToFrames (src, s);
    REQUIRE (frames.size() == 16);
    // One cycle per frame: the frame is a saw (partial 1 strongest, levels about 1/n),
    // and every frame looks the same.
    const auto p = wt::analyse (frames[5].data());
    CHECK (p.level[1] / p.level[0] == Approx (0.5).margin (0.05));
    CHECK (p.level[2] / p.level[0] == Approx (1.0 / 3.0).margin (0.05));
    for (size_t i = 1; i < frames.size(); ++i)
        CHECK (correlation (frames[0], frames[i]) > 0.98);

    // A sine is found too, and its frames are a single sine cycle.
    auto sine = tone (440.0, 0.5, 44100.0, false);
    const double ps = wt::detectPeriod (sine, 0, sine.length());
    CHECK (44100.0 / ps == Approx (440.0).epsilon (0.005));
    s.periodSamples = ps;
    s.end = sine.length();
    const auto sf = wt::sliceToFrames (sine, s);
    const auto pp = wt::analyse (sf[3].data());
    CHECK (pp.level[0] > 0.95f);
    CHECK (pp.level[1] < 0.02f);

    // Noise has no pitch: fall back to fixed-size slices.
    wt::AudioSource noise;
    noise.sampleRate = 48000.0;
    noise.mono = wt::makeShape (wt::Shape::Noise, 9);
    for (int k = 0; k < 20; ++k)
    {
        const auto more = wt::makeShape (wt::Shape::Noise, (uint32_t) (10 + k));
        noise.mono.insert (noise.mono.end(), more.begin(), more.end());
    }
    CHECK (wt::detectPeriod (noise, 0, noise.length()) == 0.0);
    wt::SliceSettings ns;
    ns.periodSamples = 0.0;
    CHECK (wt::sliceLength (ns) == Approx (2048.0));
}

TEST_CASE ("Audio to wavetable: any audio file loads", "[wteditor][audio]")
{
    auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("autosynth-wt-audio");
    dir.createDirectory();
    auto file = dir.getChildFile ("stereo.aiff");
    file.deleteFile();
    {
        juce::AudioBuffer<float> buf (2, 22050);
        for (int i = 0; i < buf.getNumSamples(); ++i)
        {
            buf.setSample (0, i, 0.5f * (float) std::sin (kTwoPi * 200.0 * i / 44100.0));
            buf.setSample (1, i, 0.5f * (float) std::sin (kTwoPi * 200.0 * i / 44100.0));
        }
        juce::AiffAudioFormat aiff;
        std::unique_ptr<juce::AudioFormatWriter> w (aiff.createWriterFor (new juce::FileOutputStream (file), 44100.0, 2, 24, {}, 0));
        REQUIRE (w != nullptr);
        w->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
    }
    wt::AudioSource src;
    juce::String error;
    REQUIRE (wt::loadAudioFile (file, src, error));
    CHECK (src.channels == 2);
    CHECK (src.length() == 22050);
    CHECK (src.describe() == "0.50 s, 44.1 kHz, stereo");
    CHECK_FALSE (wt::loadAudioFile (dir.getChildFile ("missing.wav"), src, error));
    dir.deleteRecursively();
}

//==============================================================================
TEST_CASE ("Presets keep an edited table with its name, description and between-frames mode", "[wteditor][preset]")
{
    auto data = tableOf ({ wt::makeShape (wt::Shape::Saw), wt::makeShape (wt::Shape::Square) }, "Saw Stack, edited");
    data.description = "Bright stacked saw that thins to a hollow square as position rises.";
    data.betweenFrames = 1;  // step

    preset::Preset p { "Edited", preset::defaultValues() };
    p.wavetables[1] = data;
    preset::Preset back;
    REQUIRE (preset::fromJson (preset::toJson (p), back).ok);
    CHECK (back.wavetables[1] == data);
    CHECK (back.wavetables[1].description == data.description);
    CHECK (back.wavetables[1].betweenFrames == 1);

    // Older presets (no description, no between_frames) still load with the defaults.
    const juce::String old = R"({"format":"autosynth-preset","version":1,"name":"Old","parameters":{},
        "user_wavetables":{"osc1":{"name":"Growl","frame_size":2048,"num_frames":1,"encoding":"float32le-base64","data":")"
                             + wavetable_import::encodeSamples (wt::makeShape (wt::Shape::Sine)) + R"("}}})";
    preset::Preset o;
    REQUIRE (preset::fromJson (old, o).ok);
    CHECK (o.wavetables[0].isValid());
    CHECK (o.wavetables[0].name == "Growl");
    CHECK (o.wavetables[0].description.isEmpty());
    CHECK (o.wavetables[0].betweenFrames == 0);

    // Through the processor's state (what a host saves).
    AutoSynthProcessor proc;
    proc.prepareToPlay (48000.0, 256);
    REQUIRE (proc.setUserWavetable (1, data));
    juce::MemoryBlock state;
    proc.getStateInformation (state);
    AutoSynthProcessor other;
    other.prepareToPlay (48000.0, 256);
    other.setStateInformation (state.getData(), (int) state.getSize());
    REQUIRE (other.getUserWavetable (1) != nullptr);
    CHECK (*other.getUserWavetable (1) == data);

    // Renaming or re-describing does not rebuild the table.
    const auto* before = other.getUserWavetable (1);
    other.setUserWavetableInfo (1, "Renamed", "Now hollow");
    CHECK (other.getUserWavetable (1) == before);
    CHECK (other.getUserWavetable (1)->name == "Renamed");
}

//==============================================================================
TEST_CASE ("User tables: step and spectral between frames; incremental rebuild matches a full build", "[wteditor][engine]")
{
    const auto a = wt::makeShape (wt::Shape::Sine);
    auto b = partialFrame ({ { 2, 1.0f, 0.0f } });
    auto data = tableOf ({ a, b });

    data.betweenFrames = 1;  // step: position 0.4 plays frame 0 only, 0.6 frame 1 only
    auto stepTable = UserWavetable::create (data);
    REQUIRE (stepTable != nullptr);
    const auto v = stepTable->view();
    CHECK (v.step);
    CHECK (v.read (0, 0.4f, 0.25f) == Approx (1.0f).margin (1e-3));  // sine peak
    CHECK (v.read (0, 0.6f, 0.125f) == Approx (1.0f).margin (1e-3)); // 2nd partial peak

    data.betweenFrames = 2;  // spectral: generated frames in between
    auto spectral = UserWavetable::create (data);
    REQUIRE (spectral != nullptr);
    CHECK (spectral->view().numFrames > 2);
    CHECK (spectral->source().numFrames == 2);

    // Incremental: only changed frames are rebuilt, the result is identical to a full build.
    std::vector<wt::Frame> frames;
    for (int i = 0; i < 8; ++i)
        frames.push_back (wt::makeShape (i % 2 ? wt::Shape::Saw : wt::Shape::Triangle));
    auto base = UserWavetable::create (tableOf (frames));
    frames[3] = wt::makeShape (wt::Shape::Square);
    auto inc = UserWavetable::createIncremental (tableOf (frames), base.get(), { 3 });
    auto full = UserWavetable::create (tableOf (frames));
    REQUIRE (inc != nullptr);
    for (int level = 0; level < UserWavetable::kNumLevels; level += 3)
        for (int f = 0; f < 8; ++f)
            for (int i = 0; i < wt::kFrameSize; i += 97)
                CHECK (inc->view().frame (level, f)[i] == full->view().frame (level, f)[i]);
}

TEST_CASE ("Live table swaps crossfade (no click) and do not allocate on the audio thread", "[wteditor][engine]")
{
    // A note on OSC 1 playing the user table; swap saw -> inverted saw mid-note. Without a fade
    // the output would jump by about twice the level at the swap.
    auto render = [] (bool swap, float& maxStep, float& peak)
    {
        SynthEngine engine;
        engine.setParameter (findParamIndex ("osc1_wavetable"), (float) (choices::wavetables().size() - 1));
        engine.setParameter (findParamIndex ("osc1_unison_voices"), 1.0f);
        engine.setParameter (findParamIndex ("filter1_enable"), 0.0f);
        engine.setParameter (findParamIndex ("env1_attack"), 0.001f);
        engine.setParameter (findParamIndex ("env1_sustain"), 1.0f);
        engine.setUserWavetable (0, UserWavetable::create (tableOf ({ wt::makeShape (wt::Shape::Sine) })));
        engine.prepare (48000.0, 256);
        juce::AudioBuffer<float> buf (2, 256);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100), 0);
        auto inverted = wt::makeShape (wt::Shape::Sine);
        wt::invert (inverted);
        auto next = UserWavetable::create (tableOf ({ inverted }));
        float prev = 0.0f;
        maxStep = peak = 0.0f;
        for (int block = 0; block < 40; ++block)
        {
            if (swap && block == 20)
                engine.setUserWavetable (0, std::move (next));  // message thread side (allocation allowed)
            alloc_tracking::allocationCount = 0;
            alloc_tracking::trackAllocations = true;
            engine.process (buf, midi);
            alloc_tracking::trackAllocations = false;
            CHECK (alloc_tracking::allocationCount.load() == 0);
            midi.clear();
            for (int i = 0; i < buf.getNumSamples(); ++i)
            {
                const float s = buf.getSample (0, i);
                if (block > 4)
                    maxStep = std::max (maxStep, std::abs (s - prev));
                peak = std::max (peak, std::abs (s));
                prev = s;
            }
        }
    };
    float stepPlain = 0, peakPlain = 0, stepSwap = 0, peakSwap = 0;
    render (false, stepPlain, peakPlain);
    render (true, stepSwap, peakSwap);
    REQUIRE (peakPlain > 0.05f);
    // Swapping a sine for its inverse would jump by up to 2 x the peak; with the fade the largest
    // sample-to-sample change stays a small fraction of that.
    CHECK (stepSwap < 0.03f * 2.0f * peakPlain);
}

//==============================================================================
namespace
{
int userChoice() { return (int) choices::wavetables().size() - 1; }

#if JUCE_MAC
}
 #include <CoreFoundation/CoreFoundation.h>
namespace
{
#endif
void pumpMessages (int ms)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) ms;
    while (juce::Time::getMillisecondCounter() < end)
    {
#if JUCE_MAC
        CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.01, true);
#else
        juce::Thread::sleep (10);
#endif
    }
}
} // namespace

TEST_CASE ("Edit session: live edits switch to User; Cancel restores the previous table, Done keeps", "[wteditor][session]")
{
    juce::ScopedJuceInitialiser_GUI gui;

    SECTION ("starting from a built-in table: Cancel puts the built-in table back")
    {
        AutoSynthProcessor proc;
        proc.prepareToPlay (48000.0, 256);
        proc.setParameterValue ("osc2_wavetable", 5.0f);  // FM Bells
        {
            ui::WavetableEditSession s (proc, 1);
            auto& doc = s.document();
            CHECK (doc.numFrames() == WavetableBank::kNumFrames);
            CHECK (doc.name == "FM Bells, edited");
            CHECK (proc.getUserWavetable (1) == nullptr);  // nothing changes before the first edit

            doc.replaceCurrent (wt::makeShape (wt::Shape::Square));
            s.pushNow();
            REQUIRE (proc.getUserWavetable (1) != nullptr);  // heard live
            CHECK ((int) proc.getParameterValue ("osc2_wavetable") == userChoice());
            CHECK (proc.getUserWavetable (1)->name == "FM Bells, edited");
            s.cancel();
        }
        CHECK (proc.getUserWavetable (1) == nullptr);
        CHECK ((int) proc.getParameterValue ("osc2_wavetable") == 5);
    }

    SECTION ("starting from a user table: Cancel restores it exactly; Done keeps the edits")
    {
        AutoSynthProcessor proc;
        proc.prepareToPlay (48000.0, 256);
        auto original = tableOf ({ wt::makeShape (wt::Shape::Saw), wt::makeShape (wt::Shape::Triangle) }, "Mine");
        original.description = "A saw that softens.";
        REQUIRE (proc.setUserWavetable (0, original));
        proc.setParameterValue ("osc1_wavetable", (float) userChoice());

        {
            ui::WavetableEditSession s (proc, 0);
            CHECK (s.document().numFrames() == 2);
            s.document().apply (wt::WavetableDocument::Op::Invert);
            s.document().name = "Mine, inverted";
            s.document().description = "Upside down.";
            s.pushNow();
            CHECK (proc.getUserWavetable (0)->name == "Mine, inverted");
            CHECK_FALSE (proc.getUserWavetable (0)->samples == original.samples);
            s.cancel();
        }
        REQUIRE (proc.getUserWavetable (0) != nullptr);
        CHECK (*proc.getUserWavetable (0) == original);

        {
            ui::WavetableEditSession s (proc, 0);
            s.document().addFrame();
            s.document().description = "Three frames now.";
            s.changed();
            // Done (here: the session ends without Cancel) keeps the edits.
        }
        REQUIRE (proc.getUserWavetable (0) != nullptr);
        CHECK (proc.getUserWavetable (0)->numFrames == 3);
        CHECK (proc.getUserWavetable (0)->description == "Three frames now.");

        // The edited table goes into the preset with its name and description.
        preset::Preset back;
        REQUIRE (preset::fromJson (proc.getPresetJson(), back).ok);
        CHECK (back.wavetables[0].description == "Three frames now.");
        CHECK (back.wavetables[0].numFrames == 3);
    }
}

TEST_CASE ("Export .wav writes frames that import back unchanged", "[wteditor][session]")
{
    auto data = tableOf ({ wt::makeShape (wt::Shape::Sine), wt::makeShape (wt::Shape::Saw), wt::makeShape (wt::Shape::Square) }, "Exported");
    auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("autosynth-wt-export.wav");
    REQUIRE (ui::WavetableEditSession::exportWav (data, file));
    juce::MemoryBlock bytes;
    REQUIRE (file.loadFileAsData (bytes));
    CHECK (wavetable_import::readClmFrameSize (bytes.getData(), bytes.getSize()) == 2048);
    auto r = wavetable_import::fromFile (file);
    REQUIRE (r.ok);
    CHECK (r.data.numFrames == 3);
    // Import normalises to a peak of 1 and removes DC; these frames already are (the saw's DC is
    // half a step, 1/2048).
    CHECK (maxDiff (r.data.samples, data.samples) < 1e-3f);
    file.deleteFile();
}

TEST_CASE ("AI tools read each table's name and description, and can pick a table", "[wteditor][ai]")
{
    using namespace ai;
    PatchToolbox tb (preset::defaultValues());
    // No user tables: get_patch does not mention them (no tokens spent).
    CHECK_FALSE (tb.getPatch ({}).result.contains ("user_wavetables"));

    UserTables tables {};
    tables[0] = { "Saw Stack, edited", "Bright stacked saw that thins to a hollow square as position rises.", 64 };
    tables[2] = { "Glass Morph", "Sine that turns into a narrow pulse.", 8 };
    tb.setUserTables (tables);
    const auto patch = tb.getPatch ({}).result;
    juce::var parsed;
    REQUIRE (juce::JSON::parse (patch, parsed).wasOk());
    const auto* list = parsed["user_wavetables"].getArray();
    REQUIRE (list != nullptr);
    REQUIRE (list->size() == 2);
    CHECK ((int) (*list)[0]["oscillator"] == 1);
    CHECK ((*list)[0]["name"].toString() == "Saw Stack, edited");
    CHECK ((*list)[0]["description"].toString().startsWith ("Bright stacked saw"));
    CHECK ((int) (*list)[1]["oscillator"] == 3);
    CHECK (patch.length() < 600);  // small: names and descriptions only, no samples

    // Picking a table by its name selects "User" on that oscillator.
    juce::var input;
    REQUIRE (juce::JSON::parse (R"({"oscillator":3,"wavetable":"glass morph"})", input).wasOk());
    auto r = tb.loadWavetable (input);
    REQUIRE_FALSE (r.isError);
    CHECK ((int) tb.patch()[(size_t) findParamIndex ("osc3_wavetable")] == userChoice());
    CHECK (r.result.contains ("Glass Morph"));
    // Another oscillator's table cannot be played here.
    REQUIRE (juce::JSON::parse (R"({"oscillator":2,"wavetable":"Glass Morph"})", input).wasOk());
    CHECK (tb.loadWavetable (input).isError);

    // The tool description tells the model where the names and descriptions are.
    for (const auto& d : PatchToolbox::definitions (nullptr))
        if (d.name == "load_wavetable")
            CHECK (d.description.contains ("user_wavetables"));

    // End to end: a session passes the live tables to the model's tools.
    juce::ScopedJuceInitialiser_GUI gui;
    AutoSynthProcessor proc;
    auto data = tableOf ({ wt::makeShape (wt::Shape::Saw) }, "Rasp");
    data.description = "Raw buzzy saw.";
    REQUIRE (proc.setUserWavetable (1, data));
    juce::String error;
    std::shared_ptr<ScriptedProvider> scripted (ScriptedProvider::fromJson (R"({ "responses": [
      { "content": [ { "type": "tool_use", "id": "t1", "name": "get_patch", "input": {} } ], "stop_reason": "tool_use" },
      { "content": [ { "type": "text", "text": "Done." } ], "stop_reason": "end_turn" } ] })", error).release());
    REQUIRE (scripted != nullptr);
    auto& session = proc.getEditorSession();
    session.setProviderForTesting (scripted, "Claude");
    REQUIRE (session.send ("use the buzzy table"));
    const auto end = juce::Time::getMillisecondCounter() + 10000;
    while (session.busy() && juce::Time::getMillisecondCounter() < end)
        pumpMessages (20);
    const auto requests = scripted->receivedRequests();
    REQUIRE (requests.size() == 2);
    const auto toolResult = requests[1].messages.back().content.front().text;
    CHECK (toolResult.contains ("Rasp"));
    CHECK (toolResult.contains ("Raw buzzy saw."));
}

TEST_CASE ("Describe with Claude: one small request, one sentence back", "[wteditor][ai]")
{
    auto data = tableOf ({ wt::makeShape (wt::Shape::Saw), wt::makeShape (wt::Shape::Square) }, "Saw to Square");
    const auto summary = ai::summariseWavetable (data);
    CHECK (summary.startsWith ("2 frames, crossfade between frames."));
    CHECK (summary.contains ("odd 100%"));  // the square is all odd partials
    CHECK (summary.length() < 300);

    juce::String error;
    auto provider = ai::ScriptedProvider::fromJson (R"({ "responses": [
      { "content": [ { "type": "text", "text": "Buzzy saw that turns hollow and square-like as the position rises.\n" } ], "stop_reason": "end_turn" } ] })", error);
    REQUIRE (provider != nullptr);
    ai::CancellationToken cancel;
    const auto r = ai::describeWavetable (*provider, data, cancel);
    REQUIRE (r.ok);
    CHECK (r.text == "Buzzy saw that turns hollow and square-like as the position rises.");
    const auto sent = provider->receivedRequests();
    REQUIRE (sent.size() == 1);
    CHECK (sent[0].tools.empty());
    CHECK (sent[0].maxTokens <= 200);
    CHECK (sent[0].messages.front().allText().contains ("Saw to Square"));
}

TEST_CASE ("The wavetable editor opens over the synth, in both themes and every mode", "[wteditor][ui]")
{
    juce::ScopedJuceInitialiser_GUI gui;
    AutoSynthProcessor proc;
    proc.prepareToPlay (48000.0, 256);
    auto& session = proc.getEditorSession();
    const bool userDark = session.isDark();
    for (bool dark : { false, true })
    {
        session.setDark (dark, false);
        std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
        auto& root = dynamic_cast<AutoSynthEditor&> (*ed).root();
        root.openWavetableEditor (2);
        REQUIRE (root.overlay() == ui::EditorRoot::Overlay::Wavetable);
        auto* we = root.wavetableEditor();
        REQUIRE (we != nullptr);
        CHECK (we->getBounds() == juce::Rectangle<int> (0, 0, 1440, 840));
        for (auto m : { ui::WavetableEditor::Mode::Draw, ui::WavetableEditor::Mode::Harmonics, ui::WavetableEditor::Mode::Audio })
        {
            we->setMode (m);
            CHECK (root.createComponentSnapshot (root.getLocalBounds(), true, 0.5f).isValid());
        }
        // Drawing on the canvas edits the current frame and is heard (the oscillator plays "User").
        we->setMode (ui::WavetableEditor::Mode::Draw);
        auto& canvas = we->canvas();
        canvas.setTool (ui::DrawCanvas::Tool::Line);
        canvas.onStrokeStart();
        std::vector<float> flat ((size_t) wt::kFrameSize, 0.25f);
        canvas.onChange (flat);
        canvas.onStrokeEnd();
        we->editSession().pushNow();
        REQUIRE (proc.getUserWavetable (2) != nullptr);
        CHECK ((int) proc.getParameterValue ("osc3_wavetable") == userChoice());
        // Cancel: the table and the choice go back; the overlay closes.
        we->cancel();
        pumpMessages (50);
        CHECK (root.overlay() == ui::EditorRoot::Overlay::None);
        CHECK (proc.getUserWavetable (2) == nullptr);
        CHECK ((int) proc.getParameterValue ("osc3_wavetable") != userChoice());
    }
    session.setDark (userDark, false);
}
