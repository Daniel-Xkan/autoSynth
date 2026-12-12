#pragma once

// Compact JSON for LLMs and tools. Format documented in README.md ("Sound analysis").

#include "analysis/Comparison.h"
#include "analysis/OfflineRender.h"
#include "analysis/SoundFeatures.h"

#include <juce_core/juce_core.h>

namespace autosynth::analysis
{

// Describes where a clip came from ("source" in the JSON).
juce::var describePresetRender (const juce::String& presetName, const RenderSettings& settings);
juce::var describeFile (const juce::File& file, const AudioClip& clip);

// {"format": "autosynth-analysis", "version": 1, "source": ..., "summary": ..., "measurements": {...}}
juce::var analysisToVar (const SoundFeatures& features, const juce::var& source = {});

// {"format": "autosynth-comparison", "version": 1, "patch": ..., "reference": ..., "summary": [...], "gaps": {...}}
juce::var comparisonToVar (const ComparisonResult& result, const juce::var& patchSource = {},
                           const juce::var& referenceSource = {});

juce::String toJsonString (const juce::var& v, bool compact = false);

} // namespace autosynth::analysis
