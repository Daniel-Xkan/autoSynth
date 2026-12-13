#pragma once

// The tools the model uses to read and change a patch, generated from the parameter list
// (the same list that writes params/parameters.json):
//   get_patch, set_parameters, add_modulation, remove_modulation, load_wavetable, load_preset
//
// Tools never touch the running synth. They edit a working copy of the patch (plain values
// indexed like parameterList()); when the model's turn ends the working copy is diffed
// against the live patch to make a proposal the user can apply or discard.
//
// Every value is validated: unknown ids and unreadable values are rejected, numbers are
// clamped to range and snapped to their step, choices accept their label (case-insensitive)
// or index. Clamps and rejections are reported back to the model in the tool result.

#include "ai/AiTypes.h"
#include "params/ParamSpec.h"

#include <array>
#include <vector>

namespace autosynth::ai
{

// Named presets the model may load (load_preset). Built from preset JSON files.
class PresetLibrary
{
public:
    void addDirectory (const juce::File& dir);  // adds every *.json preset in it
    void add (const juce::String& name, const juce::File& file);

    juce::StringArray names() const;
    // Fills `values` (plain, all parameters). Returns false and sets `error` on failure.
    bool load (const juce::String& name, std::vector<float>& values, juce::String& error) const;

private:
    std::vector<std::pair<juce::String, juce::File>> entries;
};

// Result of validating one value against its parameter.
struct ValueCheck
{
    bool ok = false;
    float value = 0.0f;   // plain value to store (clamped / snapped)
    bool adjusted = false;  // clamped or rounded
    juce::String note;    // why it was adjusted, or the error when !ok
};

ValueCheck validateValue (const ParamSpec& spec, const juce::var& requested);

// An oscillator's own wavetable (made in the wavetable editor or imported), as the model sees it:
// name and plain-English description only (no samples, to keep tokens low). frames 0 = none.
struct UserTableInfo
{
    juce::String name, description;
    int frames = 0;
};
using UserTables = std::array<UserTableInfo, kNumOscillators>;

// The tuning and drawn LFO shapes as the model sees them: names only.
struct PatchExtras
{
    juce::String tuningName;                            // empty = standard 12-tone equal temperament
    std::array<juce::String, kNumLfos> customShapeNames;  // name of each LFO's drawn ("Custom") shape
};

// Plain value -> JSON (choice label, bool, int or rounded float).
juce::var valueToJson (const ParamSpec& spec, float plain);
// Plain value -> short human text with unit, e.g. "800 Hz", "Low-pass 24", "on".
juce::String formatValue (const ParamSpec& spec, float plain);

struct ToolOutcome
{
    juce::String result;  // JSON text returned to the model
    bool isError = false;
    juce::StringArray adjustments;  // clamps/roundings, e.g. "filter1_cutoff: 50000 -> 20000 Hz (above max)"
};

class PatchToolbox
{
public:
    explicit PatchToolbox (std::vector<float> startPatch, const PresetLibrary* presets = nullptr);

    // Tool definitions (name, description, JSON Schema) for the provider.
    static std::vector<ToolDefinition> definitions (const PresetLibrary* presets);

    ToolOutcome execute (const juce::String& toolName, const juce::var& input);

    const std::vector<float>& patch() const noexcept { return values; }
    // The oscillators' own tables: listed by get_patch, selectable by name in load_wavetable.
    void setUserTables (const UserTables& t) { userTables = t; }
    void setExtras (const PatchExtras& e) { extras = e; }
    void setPatch (std::vector<float> v) { values = std::move (v); }

    // Individual tools (also used directly by tests).
    ToolOutcome getPatch (const juce::var& input) const;
    ToolOutcome setParameters (const juce::var& input);
    ToolOutcome addModulation (const juce::var& input);
    ToolOutcome removeModulation (const juce::var& input);
    ToolOutcome loadWavetable (const juce::var& input);
    ToolOutcome loadPreset (const juce::var& input);

private:
    struct SlotIds
    {
        int source, destination, amount, scaleSource, curve, bipolar;
    };
    static SlotIds slot (int index);  // 0-based
    bool setChecked (int paramIndex, const juce::var& v, juce::var& applied, juce::StringArray& adjustments, juce::String& error);

    std::vector<float> values;
    UserTables userTables {};
    PatchExtras extras;
    const PresetLibrary* presets;
    const std::vector<ParamSpec>& specs = parameterList();
};

// The system prompt: role, rules and a compact catalogue of every parameter (id, range,
// unit, default, description). Deterministic, so it caches well.
juce::String buildSystemPrompt (const std::vector<ParamSpec>& specs = parameterList());

// Effect indices (choices::effects()) in the order the fxorder_* values put them.
std::vector<int> effectOrder (const std::vector<float>& values);

} // namespace autosynth::ai
