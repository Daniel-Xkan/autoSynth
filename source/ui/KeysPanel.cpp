#include "ui/KeysPanel.h"

#include "plugin/PluginProcessor.h"
#include "ui/Fonts.h"
#include "ui/LookAndFeel.h"

namespace autosynth::ui
{

namespace
{
constexpr float kKeyVelocity = 0.8f;
constexpr int kChannel = 1;

bool isBlack (int note)
{
    return juce::MidiMessage::isMidiNoteBlack (note);
}
} // namespace

//==============================================================================
// juce::MidiKeyboardComponent drawn from the theme tokens.
class KeysPanel::Keyboard final : public juce::MidiKeyboardComponent
{
public:
    Keyboard (KeysPanel& p, juce::MidiKeyboardState& s) : juce::MidiKeyboardComponent (s, horizontalKeyboard), panel (p)
    {
        setAvailableRange (lowestNote, highestNote);
        setScrollButtonsVisible (false);
        setOctaveForMiddleC (4);
        setMidiChannel (kChannel);
        setVelocity (kKeyVelocity, true);
        setBlackNoteLengthProportion (0.62f);
        setBlackNoteWidthProportion (0.62f);
        clearKeyMappings();               // EditorRoot routes computer keys to KeysPanel instead
        setWantsKeyboardFocus (false);    // a click leaves focus with the editor, so keys keep working
        setMouseClickGrabsKeyboardFocus (false);
    }

    void applyTheme (const Theme& t)
    {
        theme = &t;
        setColour (whiteNoteColourId, t.paper);
        setColour (blackNoteColourId, t.faint);
        setColour (keySeparatorLineColourId, t.rule);
        setColour (mouseOverKeyOverlayColourId, t.fill);
        setColour (keyDownOverlayColourId, t.ink);
        setColour (textLabelColourId, t.muted);
        setColour (shadowColourId, juce::Colours::transparentBlack);
        repaint();
    }

    void drawWhiteNote (int note, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver, juce::Colour,
                        juce::Colour) override
    {
        const auto& t = *theme;
        g.setColour (isDown ? t.ink : (isOver ? t.fill : t.paper));
        g.fillRect (area);

        // Keys the computer keyboard reaches: a short hairline along the bottom edge.
        const int base = panel.baseNote();
        if (note >= base && note < base + (int) std::strlen (keyLayout) && ! isDown)
        {
            g.setColour (t.muted);
            g.fillRect (area.getX() + 4.0f, area.getBottom() - 3.0f, area.getWidth() - 7.0f, 1.0f);
        }

        if (note % 12 == 0)
        {
            g.setColour (isDown ? t.paper : t.muted);
            g.setFont (fonts::barlow (11.0f));
            g.drawText (juce::MidiMessage::getMidiNoteName (note, true, true, 4), area.withTrimmedBottom (7.0f),
                        juce::Justification::centredBottom, false);
        }

        g.setColour (t.rule);
        g.fillRect (area.withWidth (1.0f));
        if (note == getRangeEnd())
            g.fillRect (area.withTrimmedLeft (area.getWidth() - 1.0f));
    }

    void drawBlackNote (int, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver, juce::Colour) override
    {
        const auto& t = *theme;
        g.setColour (isDown ? t.ink : (isOver ? t.muted : t.faint));
        g.fillRect (area);
    }

private:
    KeysPanel& panel;
    const Theme* theme = &Theme::light();
};

//==============================================================================
KeysPanel::KeysPanel (UiContext& c) : ctx (c)
{
    held.fill (-1);
    keys = std::make_unique<Keyboard> (*this, ctx.proc.getKeyboardState());
    addAndMakeVisible (*keys);
    applyTheme();
}

KeysPanel::~KeysPanel()
{
    releaseAll();
}

juce::MidiKeyboardComponent& KeysPanel::keyboard() noexcept
{
    return *keys;
}

void KeysPanel::applyTheme()
{
    keys->applyTheme (ctx.theme());
    repaint();
}

void KeysPanel::resized()
{
    auto r = getLocalBounds();
    r.removeFromTop (1);  // the ink rule
    labelArea = r.removeFromLeft (labelWidth);
    r.removeFromLeft (1);  // the label cell's hairline
    keys->setBounds (r);
    int whites = 0;
    for (int n = lowestNote; n <= highestNote; ++n)
        whites += isBlack (n) ? 0 : 1;
    keys->setKeyWidth ((float) r.getWidth() / (float) whites);
}

void KeysPanel::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    g.fillAll (t.paper);
    g.setColour (t.ink);
    g.fillRect (0, 0, getWidth(), 1);
    g.setColour (t.rule);
    g.fillRect (labelArea.getRight(), 1, 1, getHeight() - 1);

    auto a = labelArea.reduced (20, 0).toFloat();
    drawSectionLabel (g, t, "Keys", a.removeFromTop (34.0f).withTrimmedTop (12.0f), juce::Justification::topLeft);
    g.setFont (fonts::barlow (12.0f));
    g.setColour (t.muted);
    auto row = a.removeFromTop (18.0f);
    const juce::String label = "Octave ";
    g.drawText (label, row, juce::Justification::centredLeft, false);
    g.setColour (t.ink);
    g.drawText (juce::MidiMessage::getMidiNoteName (baseNote(), true, true, 4),
                row.withTrimmedLeft (textWidth (fonts::barlow (12.0f), label)), juce::Justification::centredLeft, false);
    g.setColour (t.faint);
    g.drawText ("Z  X shift", a.removeFromTop (16.0f), juce::Justification::centredLeft, false);
}

void KeysPanel::setOctave (int o)
{
    baseOctave = juce::jlimit (minOctave, maxOctave, o);
    keys->repaint();
    repaint (labelArea);
}

bool KeysPanel::handleKeyDown (const juce::KeyPress& k)
{
    const auto mods = k.getModifiers();
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown())
        return false;
    auto c = juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) k.getKeyCode());
    if (c == 'z' || c == 'x')
    {
        setOctave (baseOctave + (c == 'z' ? -1 : 1));
        return true;
    }
    const auto* hit = std::strchr (keyLayout, (int) c);
    if (c == 0 || c > 127 || hit == nullptr)
        return false;
    const auto i = (size_t) (hit - keyLayout);
    if (held[i] < 0)  // not auto-repeat
    {
        held[i] = baseNote() + (int) i;
        ctx.proc.getKeyboardState().noteOn (kChannel, held[i], kKeyVelocity);
    }
    return true;
}

bool KeysPanel::releaseUpKeys()
{
    bool any = false;
    for (size_t i = 0; i < held.size(); ++i)
        if (held[i] >= 0 && ! juce::KeyPress::isKeyCurrentlyDown ((int) keyLayout[i]))
        {
            ctx.proc.getKeyboardState().noteOff (kChannel, held[i], 0.0f);
            held[i] = -1;
            any = true;
        }
    return any;
}

void KeysPanel::releaseAll()
{
    for (auto& n : held)
        if (n >= 0)
        {
            ctx.proc.getKeyboardState().noteOff (kChannel, n, 0.0f);
            n = -1;
        }
}

bool KeysPanel::anyComputerKeyHeld() const noexcept
{
    for (int n : held)
        if (n >= 0)
            return true;
    return false;
}

} // namespace autosynth::ui
