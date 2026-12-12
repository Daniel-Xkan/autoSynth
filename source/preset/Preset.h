#pragma once

// Presets are JSON objects keyed by parameter id:
// {
//   "format": "autosynth-preset", "version": 1, "name": "My Patch",
//   "parameters": { "osc1_level": 0.7, "filter1_type": "Low-pass 24", "osc1_enable": true, ... }
// }
// Values are plain units. Choice parameters are written as their choice text
// (an index is also accepted), bools as true/false. Unknown ids are ignored and
// missing ids take their default value.

#include "params/ParamSpec.h"

#include <juce_core/juce_core.h>

#include <vector>

namespace autosynth::preset
{

struct Preset
{
    juce::String name;
    std::vector<float> values;  // plain values, indexed like parameterList()
};

struct LoadReport
{
    bool ok = false;
    juce::String error;
    juce::StringArray unknownIds;  // present in the file, not in the parameter list (ignored)
    juce::StringArray missingIds;  // in the parameter list, not in the file (set to default)
    juce::StringArray invalidIds;  // present but unreadable (set to default)
};

// Default value for every parameter.
std::vector<float> defaultValues();

juce::var toVar (const Preset& preset);
juce::String toJson (const Preset& preset);

// Parses a preset. Always fills `out` with a complete value set (defaults where needed)
// unless the JSON itself is malformed.
LoadReport fromJson (const juce::String& json, Preset& out);
LoadReport fromVar (const juce::var& root, Preset& out);

} // namespace autosynth::preset
