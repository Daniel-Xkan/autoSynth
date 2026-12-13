#pragma once

// Where each parameter lives in the editor, generated from the parameter list.
//
// The designed sections (oscillators, sub/noise, filters, envelopes, LFOs, effects, header)
// are templates over parameter ids such as "osc{n}_position". Sections are discovered from
// the list (OSC 1..n while "osc{n}_*" ids exist; effect sections take every parameter with
// their prefix), a template slot whose id is missing is skipped, and every parameter that has
// no slot goes to the generated "More" page, grouped as in the list. So parameters added by
// other tracks always get a control. ParamLayoutTests checks that every parameter is covered.

#include "params/ParamSpec.h"

#include <set>
#include <vector>

namespace autosynth::ui
{

enum class ControlKind
{
    Knob,    // float / int
    Menu,    // choice
    Toggle   // bool
};

ControlKind kindFor (const ParamSpec& spec);

struct Slot
{
    int param = -1;           // index into the list
    juce::String label;       // short label shown under the control
    ControlKind kind = ControlKind::Knob;
    // Optional alternative control shown instead of `param` while `altWhen` is on
    // (e.g. LFO rate -> sync division while sync is on).
    int altParam = -1;
    int altWhen = -1;
    int altWhenValue = -1;    // >= 0: use the alternative while altWhen (a choice) equals this option

    // Optional on/off square drawn next to the label (e.g. Sub level -> sub_enable).
    int enableParam = -1;

    // Optional: shown only while the choice `showWhen` equals `showWhenValue` (e.g. the multiband
    // compressor's band settings only in Multiband mode).
    int showWhen = -1;
    int showWhenValue = 0;
};

struct Section
{
    juce::String title;       // "OSC 1", "FILTER 1", "ENV 1", "Reverb"
    juce::String prefix;      // id prefix, e.g. "osc1_"
    int enableParam = -1;     // the on square
    int menuParam = -1;       // the underlined menu in the section header (wavetable, filter type, LFO shape)
    int orderParam = -1;      // effects: the fxorder_* position in the chain
    std::vector<Slot> slots;
    // Oscillators: slots [modFirst, end) are the FM / RM / sync row, shown instead of the unison
    // row (the five slots before it) when the panel's "Mod" tab is picked. -1 = none.
    int modFirst = -1;
};

struct MainLayout
{
    std::vector<Section> oscillators;
    Section subNoise;
    std::vector<Section> filters;
    std::vector<Section> envelopes;
    std::vector<Section> lfos;
    std::vector<Section> effects;  // choices::effects() order; the FX strip shows them in chain order
    int masterVolume = -1, polyphony = -1, glideTime = -1;  // header
    std::vector<int> voiceSettings;  // header pop-over: voice mode, polyphony, priority, glide settings
    std::vector<int> modMatrix;  // every mod{n}_* parameter (the mod matrix page)

    // Every parameter index that has a control on the main page, header or mod matrix.
    std::set<int> placed() const;
};

MainLayout buildMainLayout (const std::vector<ParamSpec>& specs = parameterList());

struct FallbackGroup
{
    juce::String title;
    std::vector<Slot> slots;
};

// Parameters without a designed slot, grouped by their list group, in list order.
std::vector<FallbackGroup> fallbackGroups (const MainLayout& layout, const std::vector<ParamSpec>& specs = parameterList());

} // namespace autosynth::ui
