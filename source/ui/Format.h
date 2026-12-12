#pragma once

// Short value text for knobs and the proposal table ("8.2 kHz", "−3 dB", "820 ms", "32%", "C").

#include "params/ParamSpec.h"

namespace autosynth::ui
{

juce::String formatValue (const ParamSpec& spec, float plain);

// Short label for a parameter in its section ("Cutoff"), and a full one ("Filter 1 cutoff").
juce::String shortLabel (const ParamSpec& spec);
juce::String fullLabel (const ParamSpec& spec);
// The section as people say it: "OSC 1", "Amp" (envelope 1), "Env 2", "Filter 1".
juce::String sectionName (const ParamSpec& spec);

} // namespace autosynth::ui
