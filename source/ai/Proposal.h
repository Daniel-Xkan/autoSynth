#pragma once

// Change proposals, undo/redo and A/B snapshots.
//
// Threading: ProposalController is used from one non-audio thread (the message thread in
// the plugin). It changes the synth only through a PatchTarget; the processor's target writes
// the plugin parameters (atomics the audio thread already reads every block), so applying a
// proposal adds no locks or allocation to processBlock. Continuous parameters then glide to
// their new values through the engine's existing smoothing; switches and choices change at the
// next block.

#include "ai/AiTypes.h"
#include "dsp/LfoShapes.h"
#include "dsp/Tuning.h"
#include "dsp/UserWavetable.h"
#include "params/ParamSpec.h"

#include <array>

#include <optional>
#include <vector>

namespace autosynth
{
class AutoSynthProcessor;
}

namespace autosynth::ai
{

struct ParamChange
{
    int index = -1;
    float oldValue = 0.0f;
    float newValue = 0.0f;
};

struct Proposal
{
    juce::String prompt;      // what the user asked
    juce::String summary;     // the model's explanation
    std::vector<ParamChange> changes;
    juce::StringArray adjustments;  // clamps / roundings the tools reported

    bool isEmpty() const noexcept { return changes.empty(); }
    // One line per change, e.g. "filter1_cutoff: 8000 Hz -> 800 Hz".
    juce::StringArray describe() const;
    juce::var toVar() const;
};

// Builds a proposal from two full value sets (only parameters that differ).
Proposal makeProposal (const std::vector<float>& before, const std::vector<float>& after);

// What a proposal is applied to.
class PatchTarget
{
public:
    virtual ~PatchTarget() = default;
    virtual std::vector<float> getValues() const = 0;            // all parameters, plain
    virtual void setValues (const std::vector<ParamChange>& changes, bool useNew) = 0;
    // Imported user wavetables per oscillator (invalid = none). The AI does not change them,
    // but listening must hear them. Message thread.
    virtual std::array<WavetableData, kNumOscillators> getUserWavetables() const { return {}; }
    // The tuning and the drawn LFO shapes (not parameters either; the AI reads their names).
    virtual TuningData getTuning() const { return {}; }
    virtual std::array<LfoShapeData, kNumLfos> getLfoShapes() const { return {}; }
};

// Applies changes through the processor's parameters (host-notifying, smoothing-friendly).
class ProcessorPatchTarget final : public PatchTarget
{
public:
    explicit ProcessorPatchTarget (AutoSynthProcessor& p) : proc (p) {}
    std::vector<float> getValues() const override;
    void setValues (const std::vector<ParamChange>& changes, bool useNew) override;
    std::array<WavetableData, kNumOscillators> getUserWavetables() const override;
    TuningData getTuning() const override;
    std::array<LfoShapeData, kNumLfos> getLfoShapes() const override;

private:
    AutoSynthProcessor& proc;
};

class ProposalController
{
public:
    explicit ProposalController (PatchTarget& target, size_t maxUndo = 100);

    // The values the next AI turn should start from: the pending proposal's result if there
    // is one (so "darker" refines it), otherwise the live patch.
    std::vector<float> workingBase() const;

    // Replaces any pending proposal with the difference between the live patch and `after`.
    const Proposal& propose (const std::vector<float>& after, const juce::String& prompt, const juce::String& summary,
                             const juce::StringArray& adjustments = {});
    const std::optional<Proposal>& pending() const noexcept { return pendingProposal; }

    // Applies the pending proposal (returns false if none). Old values are re-read at apply
    // time, so undo restores what was really live, even if knobs moved after proposing.
    bool apply();
    void discard();

    bool canUndo() const noexcept { return undoPos > 0; }
    bool canRedo() const noexcept { return undoPos < history.size(); }
    bool undo();
    bool redo();
    const std::vector<Proposal>& appliedHistory() const noexcept { return history; }

    // A/B: compare the patch before and after the most recent apply (or redo).
    enum class Slot
    {
        A,  // before
        B   // after
    };
    bool hasAB() const noexcept { return abBefore.has_value(); }
    bool selectAB (Slot slot);
    Slot currentAB() const noexcept { return abSlot; }

private:
    void setAB (const std::vector<float>& before, const std::vector<float>& after);

    PatchTarget& target;
    size_t maxUndo;
    std::optional<Proposal> pendingProposal;
    std::vector<float> pendingAfter;
    std::vector<Proposal> history;  // applied proposals (old -> new)
    size_t undoPos = 0;             // history[0, undoPos) are applied
    std::optional<std::vector<float>> abBefore, abAfter;
    Slot abSlot = Slot::B;
};

} // namespace autosynth::ai
