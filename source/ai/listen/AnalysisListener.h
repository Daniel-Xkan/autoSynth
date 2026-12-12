#pragma once

// SoundListener backed by the sound analysis library (analysis/): renders the patch through
// the real engine offline, measures it, and compares it with an optional reference clip.
// Built as its own library (AutoSynthAiListen) because the analysis library itself links
// the engine's shared code.

#include "ai/Listening.h"
#include "analysis/OfflineRender.h"
#include "analysis/SoundFeatures.h"

#include <optional>

namespace autosynth::ai
{

class AnalysisListener final : public SoundListener
{
public:
    Hearing listen (const std::vector<float>& patch, const ListenNote& note, const juce::String& what,
                    CancellationToken& cancel) override;
    void setUserWavetables (const std::array<WavetableData, kNumOscillators>& tables) override { wavetables = tables; }

    bool setReferenceAudio (const juce::File& file, juce::String& error) override;
    void clearReferenceAudio() override;
    bool hasReference() const override { return reference.has_value(); }
    juce::String referenceName() const override { return refName; }
    juce::var referenceForModel() const override { return refForModel; }

    // Measures an in-memory clip as the reference (tests).
    bool setReferenceFeatures (const analysis::SoundFeatures& features, const juce::String& name, juce::String& error);

private:
    analysis::UserWavetables wavetables {};
    std::optional<analysis::SoundFeatures> reference;
    juce::String refName;
    juce::var refForModel;
};

// Compact model-facing form of a measurement set:
//   {"summary": "...", "measurements": {"centroid_hz": "1830 Hz - brightness: spectral centroid", ...},
//    "not_measurable": [...]}
juce::var compactFeatures (const analysis::SoundFeatures& features);

} // namespace autosynth::ai
