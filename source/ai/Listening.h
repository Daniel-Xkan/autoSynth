#pragma once

// Listening: the AI renders a patch offline, measures it, and (with a reference clip) reads
// the gaps between the clip and the patch. Used by the analyze_sound tool and by the
// listen-and-refine loop in AiAgent.
//
// The AI layer only knows this interface. The implementation (AnalysisListener, in
// source/ai/listen/) renders through the analysis library (analysis/), which depends on the
// engine; keeping it behind an interface means the core AI code has no link dependency on
// the analysis library. Rendering allocates and takes tens of milliseconds: it runs on the
// AI worker thread, never on the audio thread, and never touches the running synth.

#include "ai/AiTypes.h"
#include "dsp/LfoShapes.h"
#include "dsp/Tuning.h"
#include "dsp/UserWavetable.h"
#include "params/ParamSpec.h"

#include <array>
#include <vector>

namespace autosynth::ai
{

// The test note used for listening.
struct ListenNote
{
    int note = 60;
    int velocity = 100;
    double holdSeconds = 1.5;
    double tailSeconds = 1.5;
};

struct ListenSettings
{
    bool enabled = false;  // run the listen-and-refine loop after the model's draft
    int maxRounds = 3;     // times the model hears its proposal and may adjust it (0 = never)
    ListenNote note;
};

// One render + analysis.
struct Hearing
{
    bool ok = false;
    juce::String error;
    juce::String summary;    // plain-English summary, e.g. "bright, fast attack, wide"
    juce::var forModel;      // compact JSON object for the model (labels and units kept)
    juce::var measurements;  // {id: value} (numbers only, NaN omitted) for logs
    // Only when a reference clip is loaded:
    juce::var gaps;          // {id: {"diff": .., "unit": .., "significant": .., "hint": ..}} reference minus patch
    juce::StringArray gapHints;  // hints of the significant gaps, biggest first
    int significantGaps = -1;    // -1 without a reference
    double gapScore = -1.0;      // mean gap severity (1 = just noticeable, capped at 5 each); -1 without a reference
};

class SoundListener
{
public:
    virtual ~SoundListener() = default;

    // Renders `patch` (plain values, indexed like parameterList()) and measures it.
    // `what` describes the patch for the model ("proposed patch", "current patch").
    // Blocking; call from a background thread.
    virtual Hearing listen (const std::vector<float>& patch, const ListenNote& note, const juce::String& what,
                            CancellationToken& cancel) = 0;

    // The user wavetables the patch plays (invalid entry = none). Parameter changes do not touch
    // them, so they hold for every render of a turn. Not thread-safe against listen(): AiSession
    // sets them from the live patch at the start of each turn, before the worker starts.
    virtual void setUserWavetables (const std::array<WavetableData, kNumOscillators>& tables) = 0;
    // The tuning and drawn LFO shapes the patch plays (set like the wavetables).
    virtual void setTuningAndShapes (const TuningData&, const std::array<LfoShapeData, kNumLfos>&) {}

    // Reference clip (WAV/AIFF/FLAC). Not thread-safe against listen(): change it only while
    // no turn is running (AiSession enforces this).
    virtual bool setReferenceAudio (const juce::File& file, juce::String& error) = 0;
    virtual void clearReferenceAudio() = 0;
    virtual bool hasReference() const = 0;
    virtual juce::String referenceName() const = 0;
    // The reference's own measurements, compact, for the model.
    virtual juce::var referenceForModel() const = 0;
};

// One step of the listen-and-refine loop, for logs and progress display.
struct ListenRound
{
    int round = 0;          // 0 = the model's draft, 1.. = after each refinement round
    int changedParameters = 0;  // parameters the model changed in this round (vs the previous round)
    Hearing hearing;
};

} // namespace autosynth::ai
