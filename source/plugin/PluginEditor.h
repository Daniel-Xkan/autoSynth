#pragma once

#include "plugin/PluginProcessor.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <memory>

namespace autosynth
{
namespace ui
{
class EditorRoot;
}

// The plugin window: the designed editor (ui::EditorRoot, 1440 x 840, taller with the on-screen
// keyboard) scaled to the window. Resizable with the design's aspect ratio; showing or hiding the
// keyboard keeps the width and changes the height.
class AutoSynthEditor : public juce::AudioProcessorEditor
{
public:
    explicit AutoSynthEditor (AutoSynthProcessor&);
    ~AutoSynthEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    ui::EditorRoot& root() noexcept { return *content; }

private:
    void applyAspect();

    std::unique_ptr<ui::EditorRoot> content;
    std::unique_ptr<juce::TooltipWindow> tooltips;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoSynthEditor)
};

} // namespace autosynth
