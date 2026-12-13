#pragma once

// The mod matrix as routes, read from and written to plain parameter values
// (mod{n}_source / _destination / _amount / _scale_source / _curve / _bipolar; slots discovered
// from the list; the last three are optional).
// Pure logic on value vectors, so it is testable without the editor.

#include "params/ParamSpec.h"

#include <utility>
#include <vector>

namespace autosynth::ui
{

struct ModSlot
{
    int number = 0;  // 1-based, as in the ids
    int source = -1, destination = -1, amount = -1;  // parameter indices
    int scale = -1, curve = -1, bipolar = -1;         // optional (-1 if the list has none)
};

struct Route
{
    int slot = 0;           // position in modSlots()
    juce::String source;    // choice label, e.g. "LFO 1"
    int destParam = -1;     // parameter index of the destination
    float amount = 0.0f;    // -1..1 of the knob range
    juce::String scaledBy = "None";  // "Scaled by" source label
    float curve = 0.0f;     // -1..1
    bool bipolar = false;
};

using Changes = std::vector<std::pair<int, float>>;  // parameter index -> plain value

class ModRoutes
{
public:
    explicit ModRoutes (const std::vector<ParamSpec>& specs = parameterList());

    // Routes whose destination is set (source "None" still counts: it is a slot in use).
    std::vector<Route> active (const std::vector<float>& values) const;
    // Sum of route amounts that reach `param` (for the blue arc).
    float depthFor (const std::vector<float>& values, int param) const;
    // Last route that reaches `param` (the one the arc edits), or -1.
    int lastSlotFor (const std::vector<float>& values, int param) const;

    int freeSlot (const std::vector<float>& values) const;
    // Adds `source` -> `param` at `amount`, or sets the amount of an existing identical route.
    // Empty when the matrix is full or the source/destination is not offered.
    Changes addRoute (const std::vector<float>& values, const juce::String& source, int param, float amount) const;
    Changes setAmount (int slot, float amount) const;
    Changes setSource (int slot, const juce::String& source) const;
    Changes setDestination (int slot, int param) const;
    Changes setScaledBy (int slot, const juce::String& source) const;  // "None" clears it
    Changes setCurve (int slot, float curve) const;
    Changes setBipolar (int slot, bool bipolar) const;
    Changes remove (int slot) const;

    // Option index of a source label (case-insensitive: "ENV 1" matches "Env 1"), -1 if unknown.
    int sourceIndex (const juce::String& label) const;
    juce::StringArray sources() const;  // excluding "None"
    // Destination option index for a parameter, -1 if it cannot be modulated.
    int destinationIndex (int param) const;
    int paramForDestination (int option) const;
    bool canModulate (int param) const { return destinationIndex (param) >= 0; }

    const std::vector<ModSlot>& slots() const noexcept { return slotList; }

private:
    const std::vector<ParamSpec>& specs;
    std::vector<ModSlot> slotList;
};

} // namespace autosynth::ui
