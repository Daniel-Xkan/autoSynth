#include "plugin/PluginProcessor.h"
#include "preset/Preset.h"

#include <catch2/catch_test_macros.hpp>

using namespace autosynth;

namespace
{
// A deterministic, non-default value for every parameter.
std::vector<float> scrambledValues()
{
    std::vector<float> v;
    juce::Random rng (42);
    for (const auto& s : parameterList())
        v.push_back (s.fromNormalised (rng.nextFloat()));
    return v;
}

void requireClose (const std::vector<float>& a, const std::vector<float>& b)
{
    const auto& list = parameterList();
    REQUIRE (a.size() == list.size());
    REQUIRE (b.size() == list.size());
    for (size_t i = 0; i < list.size(); ++i)
    {
        INFO (list[i].id << " " << a[i] << " vs " << b[i]);
        CHECK (std::abs (a[i] - b[i]) <= 1.0e-4f * (list[i].max - list[i].min));
    }
}
} // namespace

TEST_CASE ("preset JSON round trip", "[preset]")
{
    preset::Preset original { "Round Trip", scrambledValues() };
    const auto json = preset::toJson (original);

    preset::Preset loaded;
    const auto report = preset::fromJson (json, loaded);
    REQUIRE (report.ok);
    CHECK (report.unknownIds.isEmpty());
    CHECK (report.missingIds.isEmpty());
    CHECK (report.invalidIds.isEmpty());
    CHECK (loaded.name == "Round Trip");
    requireClose (loaded.values, original.values);
}

TEST_CASE ("preset ignores unknown ids and defaults missing ids", "[preset]")
{
    const juce::String json = R"({
        "format": "autosynth-preset", "version": 1, "name": "Partial",
        "parameters": {
            "osc1_level": 0.25,
            "filter1_type": "Band-pass 12",
            "lfo2_sync": true,
            "mod1_destination": "filter1_cutoff",
            "mod1_source": 5,
            "some_future_param": 3.0,
            "osc2_unison_voices": 99
        }
    })";

    preset::Preset loaded;
    const auto report = preset::fromJson (json, loaded);
    REQUIRE (report.ok);
    CHECK (report.unknownIds.contains ("some_future_param"));
    CHECK (report.missingIds.size() == (int) parameterList().size() - 6);

    auto value = [&] (const char* id) { return loaded.values[(size_t) findParamIndex (id)]; };
    CHECK (value ("osc1_level") == 0.25f);
    CHECK (value ("filter1_type") == 4.0f);
    CHECK (value ("lfo2_sync") == 1.0f);
    CHECK (value ("mod1_source") == 5.0f);
    CHECK (value ("osc2_unison_voices") == (float) kMaxUnison);  // clamped to range
    const auto& dests = choices::modDestinations();
    CHECK (dests[(size_t) value ("mod1_destination")] == "filter1_cutoff");
    CHECK (value ("osc1_position") == parameterList()[(size_t) findParamIndex ("osc1_position")].defaultValue);
}

TEST_CASE ("malformed preset is rejected", "[preset]")
{
    preset::Preset loaded;
    CHECK_FALSE (preset::fromJson ("{ nope", loaded).ok);
    CHECK_FALSE (preset::fromJson ("[1,2,3]", loaded).ok);
    CHECK_FALSE (preset::fromJson (R"({"name":"x"})", loaded).ok);
}

TEST_CASE ("processor preset save/load and plugin state round trip", "[preset]")
{
    const auto values = scrambledValues();

    AutoSynthProcessor a;
    a.applyPreset ({ "Scrambled", values });
    const auto file = juce::File::createTempFile (".json");
    REQUIRE (a.savePresetToFile (file));

    AutoSynthProcessor b;
    const auto report = b.loadPresetFromFile (file);
    file.deleteFile();
    REQUIRE (report.ok);
    CHECK (b.presetName == "Scrambled");
    requireClose (b.getCurrentPreset().values, a.getCurrentPreset().values);
    requireClose (b.getCurrentPreset().values, values);

    juce::MemoryBlock state;
    a.getStateInformation (state);
    AutoSynthProcessor c;
    c.setStateInformation (state.getData(), (int) state.getSize());
    requireClose (c.getCurrentPreset().values, values);
}

TEST_CASE ("example presets in presets/ load cleanly", "[preset]")
{
    const auto dir = juce::File (AUTOSYNTH_SOURCE_DIR).getChildFile ("presets");
    const auto files = dir.findChildFiles (juce::File::findFiles, false, "*.json");
    REQUIRE (files.size() > 0);
    for (const auto& f : files)
    {
        INFO (f.getFileName());
        preset::Preset p;
        const auto report = preset::fromJson (f.loadFileAsString(), p);
        CHECK (report.ok);
        CHECK (report.unknownIds.isEmpty());
        CHECK (report.invalidIds.isEmpty());
    }
}
