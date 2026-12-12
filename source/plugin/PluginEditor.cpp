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
    applyAspect();
    setSize (Root::designWidth, content->getHeight());
    content->onHeightChanged = [this]
    {
        const float scale = (float) getWidth() / Root::designWidth;
        applyAspect();
        setSize (getWidth(), juce::roundToInt (scale * (float) content->getHeight()));
    };
}

void AutoSynthEditor::applyAspect()
{
    using Root = ui::EditorRoot;
    const int h = content->getHeight();
    getConstrainer()->setFixedAspectRatio ((double) Root::designWidth / h);
    setResizeLimits (Root::designWidth * 6 / 10, h * 6 / 10, Root::designWidth * 2, h * 2);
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
    const int h = Root::heightFor (content->keysShown());
    const float scale = juce::jmin ((float) getWidth() / Root::designWidth, (float) getHeight() / (float) h);
    content->setBounds (0, 0, Root::designWidth, h);
    content->setTransform (juce::AffineTransform::scale (scale));
}

} // namespace autosynth
