#pragma once

// The parameter list is the single source of truth for every knob in AutoSynth.
// JUCE parameters, presets, the JSON export (params/parameters.json), the future
// UI and the future AI controller are all derived from parameterList().

#include <juce_core/juce_core.h>

#include <string>
#include <string_view>
#include <vector>

namespace autosynth
{

enum class ParamType
{
    Float,  // continuous value
    Int,    // whole numbers, step 1
    Bool,   // 0 = off, 1 = on
    Choice  // index into `choices`
};

enum class Curve
{
    Linear,
    Skewed  // JUCE-style skew: plain = min + (max - min) * norm^(1 / skew)
};

struct ParamSpec
{
    std::string id;           // stable, snake_case, used in presets and automation
    std::string name;         // short human-readable name
    std::string group;        // section, e.g. "Oscillator 1"
    ParamType type = ParamType::Float;
    float min = 0.0f;
    float max = 1.0f;
    float step = 0.0f;        // 0 = continuous
    float defaultValue = 0.0f;
    std::string unit;         // "Hz", "dB", "s", "%", "st", "ct", "" (none) ...
    Curve curve = Curve::Linear;
    float skew = 1.0f;        // 1 for linear curves
    float centre = 0.0f;      // plain value at the knob's mid-point (skewed only, 0 if unset)
    bool hasCentre = false;
    std::vector<std::string> choices;  // Choice parameters only
    bool modulatable = false; // can be a mod-matrix destination
    std::string description;  // plain English, written for humans and the AI

    float toNormalised (float plain) const;   // 0..1, honours skew
    float fromNormalised (float norm) const;  // honours skew and step
    float snap (float plain) const;           // clamp to range and step
    int numSteps() const;                     // number of discrete values, 0 if continuous

    bool operator== (const ParamSpec& other) const;
};

const char* toString (ParamType);
const char* toString (Curve);

// The full list, in a stable order. Built once on first use (not on the audio thread).
const std::vector<ParamSpec>& parameterList();

// Index of a parameter id in parameterList(), or -1 if unknown.
int findParamIndex (std::string_view id);

// Index lookup that asserts the id exists (used for engine wiring).
int paramIndex (std::string_view id);

// JSON export / import of the list itself.
juce::var parameterListToVar (const std::vector<ParamSpec>& list);
juce::String parameterListToJson (const std::vector<ParamSpec>& list);
// Returns false and fills `error` if the JSON is malformed.
bool parameterListFromJson (const juce::String& json, std::vector<ParamSpec>& out, juce::String& error);

// Shared choice lists (also used by the engine).
// An effect of the master chain: its parameter id prefix and display name, in default order.
struct EffectInfo
{
    std::string id;    // "dist", "comp", ... (parameters "<id>_*", position "fxorder_<id>")
    std::string name;  // "Distortion", ...
};

namespace choices
{
    const std::vector<std::string>& wavetables();
    const std::vector<std::string>& warpModes();
    const std::vector<std::string>& unisonStacks();
    const std::vector<std::string>& voicePriorities();
    const std::vector<std::string>& lfoModes();
    const std::vector<std::string>& oscDestinations();
    const std::vector<std::string>& filterTypes();
    const std::vector<std::string>& lfoShapes();
    const std::vector<std::string>& oscModSources();  // FM / RM source: Off, Osc 1-3, Sub, Noise
    const std::vector<std::string>& syncSources();    // hard sync source: Off, Osc 1-3
    const std::vector<std::string>& syncDivisions();
    const std::vector<std::string>& modSources();
    const std::vector<std::string>& modDestinations();  // "none" + ids of modulatable params
    const std::vector<EffectInfo>& effects();           // master effects in their default order
}

constexpr int kNumOscillators = 3;
constexpr int kNumFilters = 2;
constexpr int kNumEnvelopes = 4;
constexpr int kNumLfos = 4;
constexpr int kNumMacros = 4;
constexpr int kNumModSlots = 64;
constexpr int kMaxUnison = 16;
constexpr int kMaxPolyphony = 32;
constexpr int kNumEffects = 9;  // choices::effects().size()

// Musical length of a sync division, in quarter notes.
double syncDivisionInBeats (int index);

} // namespace autosynth
