#pragma once

// "Describe with Claude" in the wavetable editor: measures a table (brightness, odd/even balance
// and how it changes across the frames) and asks the model for one plain-English sentence, the
// description the AI later reads to pick tables. One small request, no tools, no conversation.

#include "ai/LlmProvider.h"
#include "dsp/UserWavetable.h"

namespace autosynth::ai
{

// Compact measurements of a table: a few frames across it, each with its brightness (spectral
// centroid in partials), odd/even balance and number of audible partials. About 60 tokens.
juce::String summariseWavetable (const WavetableData& table);

struct DescribeResult
{
    bool ok = false;
    juce::String text;   // one sentence
    juce::String error;
};

// Blocking (network): call from a worker thread.
DescribeResult describeWavetable (LlmProvider& provider, const WavetableData& table, CancellationToken& cancel);

} // namespace autosynth::ai
