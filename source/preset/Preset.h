#pragma once

// Presets are JSON objects keyed by parameter id:
// {
//   "format": "autosynth-preset", "version": 1, "name": "My Patch",
//   "parameters": { "osc1_level": 0.7, "filter1_type": "Low-pass 24", "osc1_enable": true, ... }
// }
// Values are plain units. Choice parameters are written as their choice text
// (an index is also accepted), bools as true/false. Unknown ids are ignored and
// missing ids take their default value.
//
// Imported user wavetables are embedded so a preset reloads without the original file:
//   "user_wavetables": { "osc1": { "name": "Growl", "description": "Bright saw that turns hollow",
//                                  "between_frames": "step", "frame_size": 2048, "num_frames": 64,
//                                  "encoding": "float32le-base64", "data": "<base64>" } }
// "description" (plain English, read by the AI) and "between_frames" ("crossfade" when absent,
// "step" or "spectral") come from the wavetable editor; older presets without them still load.
// Only oscillators with an imported table are listed; loading a preset without a table for
// an oscillator clears that oscillator's table.

#include "dsp/UserWavetable.h"
#include "params/ParamSpec.h"

#include <juce_core/juce_core.h>

#include <array>
#include <vector>

namespace autosynth::preset
{

struct Preset
{
    juce::String name;
    std::vector<float> values;  // plain values, indexed like parameterList()
    std::array<WavetableData, kNumOscillators> wavetables {};  // imported tables (invalid = none)
};

struct LoadReport
{
    bool ok = false;
    juce::String error;
    juce::StringArray unknownIds;  // present in the file, not in the parameter list (ignored)
    juce::StringArray missingIds;  // in the parameter list, not in the file (set to default)
    juce::StringArray invalidIds;  // present but unreadable (set to default)
    juce::StringArray invalidWavetables;  // user wavetable entries that could not be decoded (ignored)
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
