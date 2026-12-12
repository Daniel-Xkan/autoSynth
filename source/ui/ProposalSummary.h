#pragma once

// What the proposal box shows: the biggest changes as "parameter  old -> new", then the
// rest folded into groups ("Oscillators, 5 more").

#include "ai/Proposal.h"

namespace autosynth::ui
{

struct ChangeRow
{
    int param = -1;
    juce::String label;  // "Filter 1 cutoff"
    juce::String before, after;
    float weight = 0.0f;  // size of the change, 0..1 of the knob range (switches and menus count 1)
};

struct ChangeGroup
{
    juce::String name;             // "Oscillators", "Sub and noise", "Filter and envelopes", "Modulation", "FX", "Voice and master"
    std::vector<ChangeRow> rows;   // changes in this group not already in the top rows
};

struct ProposalSummary
{
    int total = 0;
    std::vector<ChangeRow> top;
    std::vector<ChangeGroup> groups;  // design order, empty groups left out
};

juce::String changeCategory (const ParamSpec& spec);
// With `live` (the current values), changes to one mod-matrix slot are folded into a single
// row such as "LFO 1 to Filter 1 cutoff: off -> +18%".
ProposalSummary summarise (const ai::Proposal& proposal, size_t topCount = 5,
                           const std::vector<ParamSpec>& specs = parameterList(), const std::vector<float>* live = nullptr);

} // namespace autosynth::ui
