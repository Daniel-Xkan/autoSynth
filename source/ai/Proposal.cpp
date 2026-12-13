#include "ai/Proposal.h"

#include "ai/PatchTools.h"
#include "plugin/PluginProcessor.h"

namespace autosynth::ai
{

juce::StringArray Proposal::describe() const
{
    const auto& specs = parameterList();
    juce::StringArray lines;
    for (const auto& c : changes)
    {
        const auto& s = specs[(size_t) c.index];
        lines.add (juce::String (s.id) + ": " + formatValue (s, c.oldValue) + " -> " + formatValue (s, c.newValue));
    }
    return lines;
}

juce::var Proposal::toVar() const
{
    const auto& specs = parameterList();
    juce::Array<juce::var> list;
    for (const auto& c : changes)
    {
        const auto& s = specs[(size_t) c.index];
        list.add (makeObject ({ { "id", juce::String (s.id) }, { "old", valueToJson (s, c.oldValue) }, { "new", valueToJson (s, c.newValue) } }));
    }
    juce::Array<juce::var> adj;
    for (const auto& a : adjustments)
        adj.add (a);
    return makeObject ({ { "prompt", prompt }, { "summary", summary }, { "changes", list }, { "adjustments", adj } });
}

Proposal makeProposal (const std::vector<float>& before, const std::vector<float>& after)
{
    const auto& specs = parameterList();
    Proposal p;
    for (size_t i = 0; i < specs.size() && i < before.size() && i < after.size(); ++i)
    {
        const float tolerance = 1.0e-6f * std::max (1.0f, specs[i].max - specs[i].min);
        if (std::abs (before[i] - after[i]) > tolerance)
            p.changes.push_back ({ (int) i, before[i], after[i] });
    }
    return p;
}

//==============================================================================
std::vector<float> ProcessorPatchTarget::getValues() const
{
    return proc.getCurrentPreset().values;
}

TuningData ProcessorPatchTarget::getTuning() const { return proc.getTuning(); }

std::array<LfoShapeData, kNumLfos> ProcessorPatchTarget::getLfoShapes() const
{
    std::array<LfoShapeData, kNumLfos> s {};
    for (int k = 0; k < kNumLfos; ++k)
        s[(size_t) k] = proc.getLfoShape (k);
    return s;
}

std::array<WavetableData, kNumOscillators> ProcessorPatchTarget::getUserWavetables() const
{
    std::array<WavetableData, kNumOscillators> tables {};
    for (int o = 0; o < kNumOscillators; ++o)
        if (const auto* t = proc.getUserWavetable (o))
            tables[(size_t) o] = *t;
    return tables;
}

void ProcessorPatchTarget::setValues (const std::vector<ParamChange>& changes, bool useNew)
{
    for (const auto& c : changes)
        proc.setParameterValueByIndex (c.index, useNew ? c.newValue : c.oldValue);
}

//==============================================================================
namespace
{
// Changes that take `from` to `to` (only differing parameters).
std::vector<ParamChange> diff (const std::vector<float>& from, const std::vector<float>& to)
{
    return makeProposal (from, to).changes;
}
} // namespace

ProposalController::ProposalController (PatchTarget& t, size_t maxUndoSteps) : target (t), maxUndo (std::max<size_t> (1, maxUndoSteps)) {}

std::vector<float> ProposalController::workingBase() const
{
    return pendingProposal ? pendingAfter : target.getValues();
}

const Proposal& ProposalController::propose (const std::vector<float>& after, const juce::String& prompt,
                                             const juce::String& summary, const juce::StringArray& adjustments)
{
    auto p = makeProposal (target.getValues(), after);
    p.prompt = prompt;
    p.summary = summary;
    p.adjustments = adjustments;
    pendingAfter = after;
    pendingProposal = std::move (p);
    return *pendingProposal;
}

bool ProposalController::apply()
{
    if (! pendingProposal)
        return false;
    const auto before = target.getValues();
    auto applied = makeProposal (before, pendingAfter);  // re-read old values now
    applied.prompt = pendingProposal->prompt;
    applied.summary = pendingProposal->summary;
    applied.adjustments = pendingProposal->adjustments;
    target.setValues (applied.changes, true);

    history.resize (undoPos);  // drop the redo branch
    history.push_back (std::move (applied));
    if (history.size() > maxUndo)
        history.erase (history.begin());
    undoPos = history.size();

    setAB (before, pendingAfter);
    pendingProposal.reset();
    pendingAfter.clear();
    return true;
}

void ProposalController::discard()
{
    pendingProposal.reset();
    pendingAfter.clear();
}

bool ProposalController::undo()
{
    if (! canUndo())
        return false;
    // Return to B first so the undo starts from the applied state, not from the A snapshot.
    if (hasAB() && abSlot == Slot::A)
        selectAB (Slot::B);
    const auto& p = history[--undoPos];
    target.setValues (p.changes, false);
    abBefore.reset();
    abAfter.reset();
    return true;
}

bool ProposalController::redo()
{
    if (! canRedo())
        return false;
    const auto before = target.getValues();
    const auto& p = history[undoPos++];
    target.setValues (p.changes, true);
    setAB (before, target.getValues());
    return true;
}

void ProposalController::setAB (const std::vector<float>& before, const std::vector<float>& after)
{
    abBefore = before;
    abAfter = after;
    abSlot = Slot::B;
}

bool ProposalController::selectAB (Slot slot)
{
    if (! hasAB())
        return false;
    if (slot == abSlot)
        return true;
    const auto current = target.getValues();
    target.setValues (diff (current, slot == Slot::A ? *abBefore : *abAfter), true);
    abSlot = slot;
    return true;
}

} // namespace autosynth::ai
