#pragma once

// The pieces of the wavetable editor (docs/design/wavetable-editor): segmented control, the
// harmonics editor, the audio import view, the frame strip and the stacked 3D view. Each draws
// with the theme tokens and edits the shared WavetableDocument; the editor wires them together.

#include "ui/Theme.h"
#include "wavetable/AudioSlicer.h"
#include "wavetable/WavetableDocument.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace autosynth::ui
{

using ThemeFn = std::function<const Theme&()>;

// Ink-bordered segmented row (Draw | Harmonics | From audio; Freehand | Line | Curve; Step |
// Crossfade | Spectral). The selected segment is ink with paper text.
class Segmented final : public juce::Component
{
public:
    Segmented (ThemeFn t, juce::StringArray labels, float fontPx = 13.0f, bool equalWidths = false);
    void setSelected (int i) { if (i != sel) { sel = i; repaint(); } }
    int selected() const noexcept { return sel; }
    std::function<void (int)> onChange;
    int idealWidth() const;
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void setPadding (int px) { pad = px; }

private:
    juce::Rectangle<int> segment (int i) const;
    ThemeFn theme;
    juce::StringArray labels;
    float px;
    bool equal;
    int sel = 0, pad = 16;
};

//==============================================================================
// Levels (0..1, linear) and phases (-180..180 degrees) of partials 1 to 64 of the current
// frame. Drag across bars to paint levels; drag in the phase row, or Alt-drag, to set phases.
class HarmonicsView final : public juce::Component
{
public:
    HarmonicsView (ThemeFn t, wt::WavetableDocument& doc);
    static constexpr int kShown = 64;

    // Re-reads the current frame (call when it changed from outside this view).
    void refresh();
    // Buttons: Odd only, Clear above 32, Reset phases.
    void oddOnly();
    void clearAbove (int partial);
    void resetPhases();

    std::function<void()> onEdited;  // after every change to the frame

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    juce::String readout() const;  // "partial 5: 0.20 (−14 dB)"

private:
    int barAt (float x) const;
    void paintAt (juce::Point<float> p, bool phase);
    void commit (bool newStep);

    ThemeFn theme;
    wt::WavetableDocument& doc;
    wt::Partials partials;
    int analysedRevision = -1, analysedFrame = -1;
    int hover = -1, selectedBar = 4;
    juce::Rectangle<float> levelArea, phaseArea;
    juce::Point<float> lastDrag;
    bool dragging = false, dragPhase = false;
};

//==============================================================================
// "From audio": the file's waveform with draggable Start and End, frame boundaries in blue, and
// the slicing / frames / clean-up settings. Replace builds the frames.
class AudioView final : public juce::Component
{
public:
    explicit AudioView (ThemeFn t);

    bool loadFile (const juce::File& f, juce::String& error);
    void setSource (wt::AudioSource src);  // tests and snapshots
    bool hasSource() const noexcept { return source.length() > 0; }
    const wt::AudioSource& audio() const noexcept { return source; }
    wt::SliceSettings& settings() noexcept { return slice; }
    double detectedHz() const noexcept { return detected > 0.0 ? source.sampleRate / detected : 0.0; }
    void redetect();
    std::vector<wt::Frame> buildFrames() const;

    std::function<void()> onReplace;   // "Replace table with N frames"
    std::function<void()> onChooseFile;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;

private:
    float xForSample (double s) const;
    double sampleForX (float x) const;
    void rebuildOverview();

    ThemeFn theme;
    wt::AudioSource source;
    wt::SliceSettings slice;
    double detected = 0.0;  // period in samples, 0 = none
    std::vector<std::pair<float, float>> overview;  // min/max per column
    juce::Rectangle<float> wave, labels, grid;
    juce::Rectangle<float> pitchRadio, fixedRadio, framesMenu, normRow, seamRow;
    std::unique_ptr<juce::TextButton> replace;
    int dragging = 0;  // 1 start, 2 end
};

//==============================================================================
// One thumbnail per frame (scrolls when there are many). Click to edit a frame, Shift-click to
// select a range. Current: ink border on fill; selected: blue borders.
class FrameStrip final : public juce::Component
{
public:
    FrameStrip (ThemeFn t, wt::WavetableDocument& doc);
    static constexpr int kMinThumb = 28, kGap = 2, kThumbHeight = 40;
    int contentWidth (int available) const;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    std::function<void (int frame, bool shift)> onClick;
    int thumbWidth() const;
    int available = 0;

private:
    ThemeFn theme;
    wt::WavetableDocument& doc;
};

//==============================================================================
// Every frame stacked back to front (dim), the current frame heavy ink. Dragging moves the
// morph position.
class StackView final : public juce::Component
{
public:
    StackView (ThemeFn t, wt::WavetableDocument& doc);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    std::function<void (float position)> onPosition;
    std::function<void()> onDragEnd;
    float position = 0.0f;

private:
    ThemeFn theme;
    wt::WavetableDocument& doc;
    float dragStartPos = 0.0f;
};

// Path of a frame (n points) into a box: x0..x0 + w, centre y0, amplitude a (peak-normalised).
juce::Path framePath (const wt::Frame& f, int points, float x0, float w, float y0, float a);

} // namespace autosynth::ui
