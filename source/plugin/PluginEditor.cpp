#include "plugin/PluginEditor.h"

#include "ui/EditorRoot.h"

namespace autosynth
{

AutoSynthEditor::AutoSynthEditor (AutoSynthProcessor& p) : AudioProcessorEditor (p)
{
    using Root = ui::EditorRoot;
    content = std::make_unique<Root> (p, p.getEditorSession());
    addAndMakeVisible (*content);
    tooltips = std::make_unique<juce::TooltipWindow> (this, 600);
    tooltips->setLookAndFeel (&content->getLookAndFeel());

    setResizable (true, true);
    const double aspect = (double) Root::designWidth / Root::designHeight;
    getConstrainer()->setFixedAspectRatio (aspect);
    setResizeLimits (Root::designWidth * 6 / 10, Root::designHeight * 6 / 10, Root::designWidth * 2, Root::designHeight * 2);
    setSize (Root::designWidth, Root::designHeight);
}

AutoSynthEditor::~AutoSynthEditor()
{
    tooltips->setLookAndFeel (nullptr);
    tooltips.reset();
    content.reset();
}

void AutoSynthEditor::paint (juce::Graphics& g)
{
    g.fillAll (content->context().theme().paper);
}

void AutoSynthEditor::resized()
{
    using Root = ui::EditorRoot;
    const float scale = juce::jmin ((float) getWidth() / Root::designWidth, (float) getHeight() / Root::designHeight);
    content->setBounds (0, 0, Root::designWidth, Root::designHeight);
    content->setTransform (juce::AffineTransform::scale (scale));
}

} // namespace autosynth
