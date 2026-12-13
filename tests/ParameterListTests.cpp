#include "params/ParamSpec.h"
#include "plugin/PluginProcessor.h"

#include <catch2/catch_test_macros.hpp>

#include <set>

using namespace autosynth;

TEST_CASE ("parameter ids are unique and well-formed", "[params]")
{
    const auto& list = parameterList();
    REQUIRE (list.size() > 100);

    std::set<std::string> ids;
    for (const auto& p : list)
    {
        INFO (p.id);
        CHECK (ids.insert (p.id).second);
        CHECK (! p.id.empty());
        for (char c : p.id)
            CHECK (((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'));
        CHECK (findParamIndex (p.id) >= 0);
    }
    CHECK (findParamIndex ("definitely_not_a_param") == -1);
}

TEST_CASE ("every parameter has a valid range, default, description and unit", "[params]")
{
    for (const auto& p : parameterList())
    {
        INFO (p.id);
        CHECK (! p.name.empty());
        CHECK (! p.group.empty());
        CHECK (p.description.size() >= 20);
        CHECK (p.min < p.max);
        CHECK (p.defaultValue >= p.min);
        CHECK (p.defaultValue <= p.max);
        CHECK (p.snap (p.defaultValue) == p.defaultValue);
        CHECK (p.step >= 0.0f);
        CHECK (p.skew > 0.0f);

        CHECK (! p.unit.empty());
        if (p.unit == "fraction")
            CHECK ((p.min >= 0.0f && p.max <= 1.0f));
        if (p.unit == "bipolar")
            CHECK ((p.min >= -1.0f && p.max <= 1.0f));

        switch (p.type)
        {
            case ParamType::Choice:
                CHECK (p.choices.size() >= 2);
                CHECK (p.max == (float) (p.choices.size() - 1));
                CHECK (p.step == 1.0f);
                CHECK (! p.modulatable);
                break;
            case ParamType::Bool:
                CHECK (p.min == 0.0f);
                CHECK (p.max == 1.0f);
                CHECK (! p.modulatable);
                break;
            case ParamType::Int:
                CHECK (p.step == 1.0f);
                CHECK (! p.modulatable);
                break;
            case ParamType::Float:
                CHECK (p.choices.empty());
                break;
        }

        if (p.curve == Curve::Skewed && p.hasCentre)
            CHECK (std::abs (p.fromNormalised (0.5f) - p.centre) <= 1.0e-3f * (p.max - p.min));

        // Normalisation round-trips.
        for (float n : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f })
        {
            const float plain = p.fromNormalised (n);
            CHECK (plain >= p.min);
            CHECK (plain <= p.max);
            CHECK (std::abs (p.fromNormalised (p.toNormalised (plain)) - plain) <= 1.0e-3f * (p.max - p.min));
        }
    }
}

TEST_CASE ("engine sections are fully represented", "[params]")
{
    CHECK (choices::modSources().size() == 23);  // + Note in Octave, Stereo, Slide, Lift
    CHECK (choices::modDestinations().front() == "none");
    for (size_t i = 1; i < choices::modDestinations().size(); ++i)
    {
        const int idx = findParamIndex (choices::modDestinations()[i]);
        REQUIRE (idx >= 0);
        CHECK (parameterList()[(size_t) idx].modulatable);
    }
    for (int i = 1; i <= kNumModSlots; ++i)
    {
        CHECK (findParamIndex ("mod" + std::to_string (i) + "_source") >= 0);
        CHECK (findParamIndex ("mod" + std::to_string (i) + "_destination") >= 0);
        CHECK (findParamIndex ("mod" + std::to_string (i) + "_amount") >= 0);
    }
    for (const char* fx : { "dist", "comp", "chorus", "phaser", "eq", "delay", "reverb" })
    {
        CHECK (findParamIndex (std::string (fx) + "_enable") >= 0);
        CHECK (findParamIndex (std::string (fx) + "_mix") >= 0);
    }
}

TEST_CASE ("parameter list survives a JSON round trip", "[params]")
{
    const auto& list = parameterList();
    const auto json = parameterListToJson (list);

    std::vector<ParamSpec> parsed;
    juce::String error;
    REQUIRE (parameterListFromJson (json, parsed, error));
    REQUIRE (parsed.size() == list.size());
    for (size_t i = 0; i < list.size(); ++i)
    {
        INFO (list[i].id);
        CHECK (parsed[i] == list[i]);
    }

    std::vector<ParamSpec> bad;
    CHECK_FALSE (parameterListFromJson ("{ not json", bad, error));
}

TEST_CASE ("committed params/parameters.json matches the code", "[params]")
{
    const auto file = juce::File (AUTOSYNTH_SOURCE_DIR).getChildFile ("params/parameters.json");
    REQUIRE (file.existsAsFile());

    std::vector<ParamSpec> parsed;
    juce::String error;
    REQUIRE (parameterListFromJson (file.loadFileAsString(), parsed, error));
    const auto& list = parameterList();
    INFO ("params/parameters.json is stale: run `cmake --build build --target export_params`");
    REQUIRE (parsed.size() == list.size());
    for (size_t i = 0; i < list.size(); ++i)
    {
        INFO (list[i].id);
        CHECK (parsed[i] == list[i]);
    }
}

TEST_CASE ("JUCE parameters mirror the parameter list", "[params]")
{
    AutoSynthProcessor proc;
    const auto& list = parameterList();
    CHECK (proc.getParameters().size() == (int) list.size());

    for (const auto& s : list)
    {
        INFO (s.id);
        auto* p = proc.getState().getParameter (s.id);
        REQUIRE (p != nullptr);
        CHECK (std::abs (p->convertFrom0to1 (p->getDefaultValue()) - s.defaultValue) <= 1.0e-4f * (s.max - s.min));
        CHECK (std::abs (proc.getParameterValue (s.id) - s.defaultValue) <= 1.0e-4f * (s.max - s.min));
        if (s.type == ParamType::Float)
            for (float n : { 0.1f, 0.5f, 0.9f })
                CHECK (std::abs (p->convertFrom0to1 (n) - s.fromNormalised (n)) <= 1.0e-3f * (s.max - s.min));
    }
}
