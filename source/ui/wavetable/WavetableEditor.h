#pragma once

// The wavetable editor (docs/design/wavetable-editor/WAVETABLE_EDITOR.md): full window over the
// synth, opened from an oscillator. Header (back, table name, Draw | Harmonics | From audio,
// undo / redo, Dark/Light, Export .wav, Cancel, Done), the mode's toolbar and surface, the SHAPE
// row and the FRAMES strip on the left; the table overview (3D stack, morph position, between
// frames, hold to play, description read by Claude) on the right. Every edit is heard live;
// Cancel restores the table as it was, Done keeps it.

#include "ai/AiTypes.h"
#include "ui/Controls.h"
#include "ui/draw/DrawCanvas.h"
#include "ui/wavetable/WavetableEditSession.h"
#include "ui/wavetable/WavetablePanels.h"

#include <atomic>
#include <memory>
#include <thread>

namespace autosynth::ui
{

class WavetableEditor final : public juce::Component, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    WavetableEditor (UiContext& ctx, int oscillator);
    ~WavetableEditor() override;

    enum class Mode
    {
        Draw,
        Harmonics,
        Audio
    };
    void setMode (Mode m);
    Mode mode() const noexcept { return currentMode; }

    WavetableEditSession& editSession() noexcept { return *session; }
    wt::WavetableDocument& document() noexcept { return session->document(); }
    DrawCanvas& canvas() noexcept { return *drawCanvas; }
    AudioView& audioView() noexcept { return *audio; }
    HarmonicsView& harmonics() noexcept { return *harm; }

    void cancel();  // restore and close
    void done();    // keep and close
    void update();  // re-read the document and the position knob

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

    static constexpr int kHeader = 52, kToolbar = 48, kAside = 340;

private:
    class HoldButton;
    void timerCallback() override;
    void edited();  // after any document change
    void selectFrame (int i, bool shift);
    void setPosition (float p, bool moveFrame);
    float position() const;
    void layoutToolbar (juce::Rectangle<int> bar);
    void chooseAudioFile();
    void exportWav();
    void describe();
    void showSnapMenu (bool across);
    juce::String appliesToText() const;
    juce::String hintText() const;

    UiContext& ctx;
    int osc;
    std::unique_ptr<WavetableEditSession> session;
    Mode currentMode = Mode::Draw;
    ThemeFn themeFn;

    // Header
    juce::Rectangle<int> backArea, nameCell;
    juce::TextEditor nameEditor;
    std::unique_ptr<Segmented> modes;
    std::unique_ptr<juce::TextButton> undoButton, redoButton, themeButton, exportButton, cancelButton, doneButton;

    // Draw toolbar
    std::unique_ptr<Segmented> tools;
    juce::Rectangle<int> snapLabel, acrossArea, upDownArea, prevArea, startLabel, shapesArea;
    bool showPrevious = true;
    std::unique_ptr<DrawCanvas> drawCanvas;
    juce::Rectangle<int> canvasFooter;

    // Harmonics toolbar + view
    std::unique_ptr<juce::TextButton> oddButton, clearAboveButton, resetPhaseButton;
    juce::Rectangle<int> harmTitle;
    std::unique_ptr<HarmonicsView> harm;

    // Audio toolbar + view
    std::unique_ptr<juce::TextButton> chooseButton;
    juce::Rectangle<int> fileInfo;
    std::unique_ptr<AudioView> audio;
    std::unique_ptr<juce::FileChooser> chooser;

    // SHAPE and FRAMES rows
    juce::OwnedArray<juce::TextButton> shapeButtons, frameButtons;
    juce::Rectangle<int> shapeRow, appliesArea, framesRow, framesText;
    std::unique_ptr<FrameStrip> strip;
    juce::Viewport stripView;

    // Right column
    juce::Rectangle<int> asideArea, tableHeader, morphArea, morphTrack, betweenArea, holdArea, descArea, descBox;
    std::unique_ptr<StackView> stack;
    std::unique_ptr<Segmented> between;
    std::unique_ptr<HoldButton> holdButton;
    juce::TextEditor description;
    std::unique_ptr<juce::TextButton> describeButton;
    bool draggingMorph = false;

    int seenRevision = -1, seenFrame = -1;
    float seenPosition = -1.0f;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    bool describing = false;
    std::thread describer;
    ai::CancellationToken describeCancel;
};

} // namespace autosynth::ui
