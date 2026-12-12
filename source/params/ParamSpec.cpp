#include "params/ParamSpec.h"

#include <cmath>
#include <unordered_map>

namespace autosynth
{

const char* toString (ParamType t)
{
    switch (t)
    {
        case ParamType::Float:  return "float";
        case ParamType::Int:    return "int";
        case ParamType::Bool:   return "bool";
        case ParamType::Choice: return "choice";
    }
    return "float";
}

const char* toString (Curve c)
{
    return c == Curve::Skewed ? "skewed" : "linear";
}

int ParamSpec::numSteps() const
{
    if (step <= 0.0f)
        return 0;
    return (int) std::lround ((max - min) / step) + 1;
}

float ParamSpec::snap (float plain) const
{
    float v = juce::jlimit (min, max, plain);
    if (step > 0.0f)
        v = juce::jlimit (min, max, min + step * std::round ((v - min) / step));
    return v;
}

float ParamSpec::toNormalised (float plain) const
{
    if (max <= min)
        return 0.0f;
    const float p = (juce::jlimit (min, max, plain) - min) / (max - min);
    if (curve == Curve::Skewed && skew != 1.0f && p > 0.0f)
        return std::pow (p, skew);
    return p;
}

float ParamSpec::fromNormalised (float norm) const
{
    float n = juce::jlimit (0.0f, 1.0f, norm);
    if (curve == Curve::Skewed && skew != 1.0f && n > 0.0f)
        n = std::exp (std::log (n) / skew);
    return snap (min + (max - min) * n);
}

bool ParamSpec::operator== (const ParamSpec& o) const
{
    auto close = [] (float a, float b)
    {
        return std::abs (a - b) <= 1.0e-6f * std::max (1.0f, std::max (std::abs (a), std::abs (b)));
    };

    return id == o.id && name == o.name && group == o.group && type == o.type
        && close (min, o.min) && close (max, o.max) && close (step, o.step)
        && close (defaultValue, o.defaultValue) && unit == o.unit && curve == o.curve
        && close (skew, o.skew) && hasCentre == o.hasCentre && (! hasCentre || close (centre, o.centre))
        && choices == o.choices && modulatable == o.modulatable && description == o.description;
}

int findParamIndex (std::string_view id)
{
    static const auto lookup = []
    {
        std::unordered_map<std::string, int> m;
        const auto& list = parameterList();
        for (int i = 0; i < (int) list.size(); ++i)
            m.emplace (list[(size_t) i].id, i);
        return m;
    }();

    auto it = lookup.find (std::string (id));
    return it == lookup.end() ? -1 : it->second;
}

int paramIndex (std::string_view id)
{
    const int index = findParamIndex (id);
    jassert (index >= 0);  // unknown parameter id used by the engine
    return index;
}

//==============================================================================
juce::var parameterListToVar (const std::vector<ParamSpec>& list)
{
    juce::Array<juce::var> params;

    for (const auto& p : list)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("id", juce::String (p.id));
        o->setProperty ("name", juce::String (p.name));
        o->setProperty ("group", juce::String (p.group));
        o->setProperty ("type", toString (p.type));
        o->setProperty ("min", (double) p.min);
        o->setProperty ("max", (double) p.max);
        o->setProperty ("step", (double) p.step);
        o->setProperty ("default", (double) p.defaultValue);
        o->setProperty ("unit", juce::String (p.unit));

        auto* curve = new juce::DynamicObject();
        curve->setProperty ("type", toString (p.curve));
        curve->setProperty ("skew", (double) p.skew);
        if (p.hasCentre)
            curve->setProperty ("centre", (double) p.centre);
        o->setProperty ("curve", juce::var (curve));

        if (p.type == ParamType::Choice)
        {
            juce::Array<juce::var> c;
            for (const auto& s : p.choices)
                c.add (juce::String (s));
            o->setProperty ("choices", c);
        }

        o->setProperty ("modulatable", p.modulatable);
        o->setProperty ("description", juce::String (p.description));
        params.add (juce::var (o));
    }

    auto* root = new juce::DynamicObject();
    root->setProperty ("schema", "autosynth-parameters");
    root->setProperty ("version", 1);
    root->setProperty ("count", (int) list.size());
    root->setProperty ("notes",
                       "Values are plain (unnormalised) units. Skewed curves map a knob position "
                       "norm in 0..1 to min + (max - min) * norm^(1/skew). Mod-matrix amounts add "
                       "amount * source to the destination's normalised (0..1) knob position. "
                       "Choice parameters accept either the index or the choice text in presets. "
                       "Units: 'fraction' = dimensionless 0..1 amount, 'bipolar' = dimensionless -1..1 amount, "
                       "'option' = choice index, 'on/off' = switch.");
    root->setProperty ("parameters", params);
    return juce::var (root);
}

juce::String parameterListToJson (const std::vector<ParamSpec>& list)
{
    return juce::JSON::toString (parameterListToVar (list), false) + "\n";
}

static bool parseType (const juce::String& s, ParamType& t)
{
    if (s == "float")  { t = ParamType::Float;  return true; }
    if (s == "int")    { t = ParamType::Int;    return true; }
    if (s == "bool")   { t = ParamType::Bool;   return true; }
    if (s == "choice") { t = ParamType::Choice; return true; }
    return false;
}

bool parameterListFromJson (const juce::String& json, std::vector<ParamSpec>& out, juce::String& error)
{
    juce::var root;
    auto result = juce::JSON::parse (json, root);
    if (result.failed())
    {
        error = result.getErrorMessage();
        return false;
    }

    auto* arr = root.getProperty ("parameters", {}).getArray();
    if (arr == nullptr)
    {
        error = "missing 'parameters' array";
        return false;
    }

    out.clear();
    for (const auto& v : *arr)
    {
        ParamSpec p;
        p.id = v.getProperty ("id", {}).toString().toStdString();
        p.name = v.getProperty ("name", {}).toString().toStdString();
        p.group = v.getProperty ("group", {}).toString().toStdString();
        if (! parseType (v.getProperty ("type", {}).toString(), p.type))
        {
            error = "bad type for " + juce::String (p.id);
            return false;
        }
        p.min = (float) (double) v.getProperty ("min", 0.0);
        p.max = (float) (double) v.getProperty ("max", 1.0);
        p.step = (float) (double) v.getProperty ("step", 0.0);
        p.defaultValue = (float) (double) v.getProperty ("default", 0.0);
        p.unit = v.getProperty ("unit", {}).toString().toStdString();

        const auto curve = v.getProperty ("curve", {});
        p.curve = curve.getProperty ("type", "linear").toString() == "skewed" ? Curve::Skewed : Curve::Linear;
        p.skew = (float) (double) curve.getProperty ("skew", 1.0);
        p.hasCentre = curve.hasProperty ("centre");
        p.centre = p.hasCentre ? (float) (double) curve.getProperty ("centre", 0.0) : 0.0f;

        if (auto* c = v.getProperty ("choices", {}).getArray())
            for (const auto& s : *c)
                p.choices.push_back (s.toString().toStdString());

        p.modulatable = (bool) v.getProperty ("modulatable", false);
        p.description = v.getProperty ("description", {}).toString().toStdString();
        out.push_back (std::move (p));
    }
    return true;
}

} // namespace autosynth
