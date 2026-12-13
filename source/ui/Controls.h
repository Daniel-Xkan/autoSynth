#pragma once

// Controls generated from the parameter list: knob (with the red proposal arc and the blue
// modulation arc), section menu, on-square, and the menu / toggle cells used when a slot is not
// a continuous value. Every control is attached to its plugin parameter, so host automation,
// undo gestures and the AI all see the same values.

#include "params/ParamSpec.h"
#include "ui/ControlAnimator.h"
#include "ui/EditorSession.h"
#include "ui/ModRoutes.h"
#include "ui/ParamLayout.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <functional>
#include <limits>

namespace autosynth::ui
{

// What every control needs to draw its state, refreshed by the editor's timer.
struct PatchView
{
    std::vector<float> values;    // live plain values, indexed like parameterList()
    std::vector<float> display;   // what controls show: `values`, or the in-between value while animating
    std::vector<float> pending;   // proposed value while a proposal waits for Apply (or an applied
                                  // control is still travelling to it), NaN otherwise
    std::vector<float> modDepth;  // summed modulation amount reaching each parameter (-1..1)
    bool modDragActive = false;   // a source chip is being dragged: modulatable knobs show a dotted outline

    bool hasPending (int i) const { return i >= 0 && i < (int) pending.size() && ! std::isnan (pending[(size_t) i]); }
    // The value to draw (animated after Apply / Undo / Redo / A/B).
    float value (int i) const
    {
        if (i >= 0 && i < (int) display.size())
            return display[(size_t) i];
        return actual (i);
    }
    // The parameter's real value: for decisions (toggling, menus' ticks), never for drawing.
    float actual (int i) const { return i >= 0 && i < (int) values.size() ? values[(size_t) i] : 0.0f; }
    // The value the control should show as "on" etc: the proposal's while one is pending.
    float shown (int i) const { return hasPending (i) ? pending[(size_t) i] : value (i); }
};

class UiContext
{
public:
    UiContext (AutoSynthProcessor& p, EditorSession& s);
    ~UiContext();

    AutoSynthProcessor& proc;
    EditorSession& session;
    const std::vector<ParamSpec>& specs = parameterList();
    ModRoutes routes;
    PatchView view;

    const Theme& theme() const { return session.theme(); }
    juce::RangedAudioParameter* param (int index) const;
    const ParamSpec* spec (int index) const { return index >= 0 && index < (int) specs.size() ? &specs[(size_t) index] : nullptr; }

    // Writes a value as one host gesture (message thread).
    void setValue (int index, float plain);
    void applyChanges (const Changes& changes);

    // Re-reads values, the pending proposal and modulation depths, and advances control
    // animations. Returns true if anything changed.
    bool refresh();

    // Control motion when the session moves many values at once (see ControlAnimator). The
    // session calls back synchronously, so no frame shows the new values before the motion starts.
    ControlAnimator animator;
    std::function<double()> clock;  // milliseconds; tests step it
    bool animating() const noexcept { return animator.any(); }
    bool animating (int index) const { return animator.animating (index); }
    // A user gesture on a control: its animation stops at once and shows the real value.
    void stopAnimation (int index);

    // Navigation, wired by the editor root.
    std::function<void()> openModMatrix, openPresets, openMore, openSettings, closeOverlay;
    std::function<void()> onThemeChanged;
    std::function<void()> toggleKeys;
    std::function<void (int oscillator)> openWavetableEditor;  // full window over the synth (0-based oscillator)  // shows or hides the on-screen keyboard
    std::function<void (const juce::String& text, bool sendNow)> askClaude;  // fills (or sends) the chat input

private:
    void startAnimations (const std::vector<float>& before, const std::vector<float>& pendingBefore);
    bool jumped = false;
};

//==============================================================================
// 40 px knob in a cell: knob, label (11 px muted), value (12 px). Hover shows the parameter's
// description from the list (the same text the AI reads).
class Knob final : public juce::Slider, public juce::DragAndDropTarget
{
public:
    Knob (UiContext& ctx, int paramIndex, juce::String label);

    int paramIndex() const noexcept { return index; }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragEnter (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;

    static constexpr int cellWidth = 64, cellHeight = 70;

private:
    juce::Point<float> knobCentre() const;
    bool onRing (juce::Point<float> p) const;
    void showMenu();

    UiContext& ctx;
    int index;
    juce::String label;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    bool dropHover = false;
    int ringSlot = -1;          // route being edited by dragging the blue arc
    float ringStartAmount = 0.0f;
};

// Underlined menu text (wavetable, filter type, effect type). Red while a proposal changes it.
class MenuLabel final : public juce::Component, public juce::SettableTooltipClient
{
public:
    MenuLabel (UiContext& ctx, int paramIndex, float fontPx = 13.0f, juce::Justification j = juce::Justification::centredRight);
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    float idealWidth() const;
    juce::String text() const;
    int paramIndex() const noexcept { return index; }
    std::function<void (juce::PopupMenu&)> extraItems;  // e.g. "Import wavetable..."
    std::function<void (int)> onExtraItem;
    // Text for a choice instead of the parameter's own (empty = default), e.g. a user wavetable's name.
    std::function<juce::String (int choice)> textFor;

private:
    UiContext& ctx;
    int index;
    float px;
    juce::Justification just;
    juce::ParameterAttachment attachment;
};

// The square on/off mark. Red fill when a proposal turns the module on, red border when it turns it off.
class OnSquare final : public juce::Component, public juce::SettableTooltipClient
{
public:
    OnSquare (UiContext& ctx, int paramIndex, float size = 9.0f);
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool isOn() const;
    int paramIndex() const noexcept { return index; }

private:
    UiContext& ctx;
    int index;
    float size;
    juce::ParameterAttachment attachment;
};

// Cells with the knob's footprint for choice and bool slots (LFO shape, delay ping-pong ...).
class MenuCell final : public juce::Component
{
public:
    MenuCell (UiContext& ctx, int paramIndex, juce::String label);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    UiContext& ctx;
    int index;
    juce::String label;
    MenuLabel menu;
};

class ToggleCell final : public juce::Component, public juce::SettableTooltipClient
{
public:
    ToggleCell (UiContext& ctx, int paramIndex, juce::String label);
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    UiContext& ctx;
    int index;
    juce::String label;
    juce::ParameterAttachment attachment;
};

// A slot's control (knob, menu cell or toggle cell). For slots with an alternative (LFO rate ->
// sync division while sync is on) both are created and the visible one follows the switch.
class SlotCell final : public juce::Component
{
public:
    SlotCell (UiContext& ctx, const Slot& slot);
    void resized() override;
    void update();  // called on refresh
    const Slot& slot() const noexcept { return s; }

private:
    static std::unique_ptr<juce::Component> make (UiContext& ctx, int param, const juce::String& label);
    UiContext& ctx;
    Slot s;
    std::unique_ptr<juce::Component> main, alt;
    std::unique_ptr<OnSquare> enable;
};

// Draws the knob graphic (also used by the mod matrix legend and tests).
void paintKnob (juce::Graphics&, const Theme&, juce::Point<float> centre, float scale, float value01, float pending01,
                float modDepth, bool dragOutline);

// MIDI learn on a control's right-click menu: "MIDI learn" (the next CC from the host or a MIDI
// device is mapped to the parameter), "Cancel MIDI learn", "Forget MIDI (CC n)".
enum { kMenuMidiLearn = 900, kMenuMidiLearnCancel = 901, kMenuMidiForget = 902 };
void addMidiLearnItems (juce::PopupMenu&, UiContext&, int paramIndex);
bool handleMidiLearnItem (UiContext&, int paramIndex, int menuResult);  // true if it was a MIDI item
// Right-click menu for toggles and menus: reset, MIDI learn / forget.
void showMidiLearnMenu (juce::Component& target, UiContext&, int paramIndex);

// A text button styled as in the mockups.
std::unique_ptr<juce::TextButton> makeButton (const juce::String& text, bool primary = false, float fontPx = 13.0f);

} // namespace autosynth::ui
