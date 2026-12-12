#pragma once

// Preset browser (full-window overlay): search over names and descriptions, filters with counts
// (Type, Character, Source), a ruled table (selected row inverted), and the selected preset's
// details: level over time of a rendered test note, description, measured traits, Load and
// "Load and ask Claude to change it".

#include "ui/Controls.h"

#include <map>

namespace autosynth::ui
{

// Measured from an offline render of one test note (background thread).
struct PresetPreview
{
    std::vector<float> envelope;  // 0..1 level per step over the render
    float brightness = 0.0f;      // spectral centroid / Nyquist, 0..1
    float attackSeconds = 0.0f;   // time to 90% of the peak level
    float width = 0.0f;           // side / mid level, 0..1
    double seconds = 0.0;

    static PresetPreview measure (const juce::AudioBuffer<float>& audio, double sampleRate);
    static PresetPreview render (const std::vector<float>& values);
};

class PresetBrowser final : public juce::Component, private juce::Thread
{
public:
    explicit PresetBrowser (UiContext& ctx);
    ~PresetBrowser() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;

    void refreshList();  // after a rescan or a filter change
    void selectByName (const juce::String& name);

    class List;

private:
    void run() override;
    void requestPreview();
    void loadSelected (bool askClaude);
    const PresetInfo* selectedInfo() const;

    struct FilterItem
    {
        PresetStore::Facet facet;
        juce::String value;
        int count = 0;
        juce::Rectangle<int> area;
    };

    UiContext& ctx;
    juce::TextEditor search;
    std::unique_ptr<List> list;
    juce::Viewport viewport;
    std::unique_ptr<juce::TextButton> load, loadAsk, close;
    PresetStore::Filter filter;
    std::vector<FilterItem> items;
    std::vector<int> shown;
    int selected = -1;  // index into the store

    juce::Rectangle<int> topBar, titleCell, closeCell, searchHint, nav, centre, detail, graphArea, explainArea, headArea;

    juce::CriticalSection previewLock;  // UI <-> preview thread only; never the audio thread
    std::map<juce::String, PresetPreview> previews;
    std::vector<float> wantValues;
    juce::String wantName;
};

} // namespace autosynth::ui
