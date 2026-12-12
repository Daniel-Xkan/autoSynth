#pragma once

// Presets for the browser: factory presets (presets/*.json, embedded in the plugin) and the
// user's own (~/Library/Application Support/autoSynth/Presets). Files use the normal preset
// format (preset/Preset.h) plus an optional "meta" object the browser reads and writes:
//   "meta": { "type": "Pad", "character": ["warm", "wide"], "description": "...",
//             "description_by": "claude", "source": "claude" }
// Presets without meta get a type, character tags and a description derived from the patch.

#include "preset/Preset.h"

#include <map>
#include <set>

namespace autosynth::ui
{

enum class PresetSource
{
    Factory,
    User,
    Claude  // saved after applying AI changes ("Made with Claude")
};

juce::String sourceLabel (PresetSource);  // "Factory", "Yours", "Made with Claude"

struct PresetInfo
{
    juce::String name;
    juce::String type;             // Pad, Bass, Lead, Pluck, Keys, FX, Other
    juce::StringArray character;   // lower-case tags
    juce::String description;
    bool descriptionByClaude = false;
    PresetSource source = PresetSource::Factory;
    juce::File file;               // user presets
    juce::String json;             // the whole preset
    std::vector<float> values;     // plain values, indexed like parameterList()
};

// Derived from a patch when the preset has no meta.
juce::String inferType (const juce::String& name, const std::vector<float>& values);
juce::StringArray inferCharacter (const std::vector<float>& values);
juce::String describePatch (const std::vector<float>& values);

class PresetStore
{
public:
    static juce::File defaultUserDir();

    explicit PresetStore (juce::File userDir = defaultUserDir(), bool includeFactory = true);

    void rescan();
    const std::vector<PresetInfo>& all() const noexcept { return presets; }
    int indexOf (const juce::String& name) const;

    struct Filter
    {
        juce::String query;  // matches name, description, type and character
        std::set<juce::String> types, characters, sources;  // empty = any; sources use sourceLabel()
    };
    std::vector<int> filter (const Filter& f) const;

    enum class Facet
    {
        Type,
        Character,
        Source
    };
    // Values with how many presets have them; types and sources in a fixed order, characters by count.
    std::vector<std::pair<juce::String, int>> facet (Facet f, size_t maxValues = 8) const;

    // Writes a user preset (overwrites one with the same name). Returns its index, -1 on failure.
    int save (const juce::String& name, const std::vector<float>& values, PresetSource source, const juce::String& description,
              juce::String& error);

    // Factory presets as files (written once to a cache folder), for the AI's load_preset tool.
    juce::File factoryFolder() const;

    static PresetInfo parse (const juce::String& json, PresetSource defaultSource);

private:
    juce::File userDir;
    bool includeFactory;
    std::vector<PresetInfo> presets;
};

} // namespace autosynth::ui
