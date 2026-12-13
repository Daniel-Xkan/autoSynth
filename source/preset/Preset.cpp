#include "preset/Preset.h"

namespace autosynth::preset
{

std::vector<float> defaultValues()
{
    std::vector<float> v;
    for (const auto& p : parameterList())
        v.push_back (p.defaultValue);
    return v;
}

juce::var toVar (const Preset& preset)
{
    const auto& specs = parameterList();
    auto* params = new juce::DynamicObject();
    for (size_t i = 0; i < specs.size(); ++i)
    {
        const auto& s = specs[i];
        const float v = i < preset.values.size() ? s.snap (preset.values[i]) : s.defaultValue;
        switch (s.type)
        {
            case ParamType::Bool:
                params->setProperty (juce::Identifier (s.id), v > 0.5f);
                break;
            case ParamType::Choice:
                params->setProperty (juce::Identifier (s.id),
                                     juce::String (s.choices[(size_t) juce::jlimit (0, (int) s.choices.size() - 1, (int) std::lround (v))]));
                break;
            case ParamType::Int:
                params->setProperty (juce::Identifier (s.id), (int) std::lround (v));
                break;
            case ParamType::Float:
                params->setProperty (juce::Identifier (s.id), (double) v);
                break;
        }
    }

    auto* root = new juce::DynamicObject();
    root->setProperty ("format", "autosynth-preset");
    root->setProperty ("version", 1);
    root->setProperty ("name", preset.name);
    root->setProperty ("parameters", juce::var (params));

    auto* tables = new juce::DynamicObject();
    for (int o = 0; o < kNumOscillators; ++o)
    {
        const auto& t = preset.wavetables[(size_t) o];
        if (! t.isValid())
            continue;
        auto* entry = new juce::DynamicObject();
        entry->setProperty ("name", t.name);
        if (t.description.isNotEmpty())
            entry->setProperty ("description", t.description);
        if (t.betweenFrames != 0)
            entry->setProperty ("between_frames", t.betweenFrames == 1 ? "step" : "spectral");
        entry->setProperty ("frame_size", TableView::kFrameSize);
        entry->setProperty ("num_frames", t.numFrames);
        entry->setProperty ("encoding", "float32le-base64");
        entry->setProperty ("data", wavetable_import::encodeSamples (t.samples));
        tables->setProperty ("osc" + juce::String (o + 1), juce::var (entry));
    }
    if (! tables->getProperties().isEmpty())
        root->setProperty ("user_wavetables", juce::var (tables));
    else
        delete tables;

    if (! preset.tuning.isStandard())
    {
        auto* t = new juce::DynamicObject();
        t->setProperty ("name", preset.tuning.name);
        if (preset.tuning.tun.isNotEmpty())
            t->setProperty ("tun", preset.tuning.tun);
        else
        {
            t->setProperty ("scl", preset.tuning.scl);
            if (preset.tuning.kbm.isNotEmpty())
                t->setProperty ("kbm", preset.tuning.kbm);
        }
        root->setProperty ("tuning", juce::var (t));
    }

    auto* shapes = new juce::DynamicObject();
    for (int k = 0; k < kNumLfos; ++k)
        if (preset.lfoShapes[(size_t) k].isValid())
            shapes->setProperty ("lfo" + juce::String (k + 1), lfo::toVar (preset.lfoShapes[(size_t) k]));
    if (! shapes->getProperties().isEmpty())
        root->setProperty ("lfo_shapes", juce::var (shapes));
    else
        delete shapes;
    return juce::var (root);
}

juce::String toJson (const Preset& preset)
{
    return juce::JSON::toString (toVar (preset), false) + "\n";
}

static bool readValue (const ParamSpec& s, const juce::var& v, float& out)
{
    if (s.type == ParamType::Choice && v.isString())
    {
        const auto text = v.toString();
        for (size_t c = 0; c < s.choices.size(); ++c)
            if (text.equalsIgnoreCase (juce::String (s.choices[c])))
            {
                out = (float) c;
                return true;
            }
        return false;
    }
    if (v.isBool())
    {
        out = (bool) v ? 1.0f : 0.0f;
        return true;
    }
    if (v.isInt() || v.isInt64() || v.isDouble())
    {
        const double d = (double) v;
        if (! std::isfinite (d))
            return false;
        out = s.snap ((float) d);
        return true;
    }
    if (v.isString() && s.type == ParamType::Bool)
    {
        const auto t = v.toString().trim().toLowerCase();
        if (t == "on" || t == "true") { out = 1.0f; return true; }
        if (t == "off" || t == "false") { out = 0.0f; return true; }
    }
    return false;
}

LoadReport fromVar (const juce::var& root, Preset& out)
{
    LoadReport report;
    const auto& specs = parameterList();
    out.values = defaultValues();
    out.wavetables = {};
    out.tuning = {};
    out.lfoShapes = {};
    out.name = root.getProperty ("name", "Untitled").toString();

    auto* params = root.getProperty ("parameters", {}).getDynamicObject();
    if (params == nullptr)
    {
        report.error = "preset has no 'parameters' object";
        return report;
    }

    for (const auto& prop : params->getProperties())
        if (findParamIndex (prop.name.toString().toStdString()) < 0)
            report.unknownIds.add (prop.name.toString());

    for (size_t i = 0; i < specs.size(); ++i)
    {
        const auto& s = specs[i];
        const juce::Identifier id (s.id);
        if (! params->hasProperty (id))
        {
            report.missingIds.add (s.id);
            continue;
        }
        float value = s.defaultValue;
        if (readValue (s, params->getProperty (id), value))
            out.values[i] = s.snap (value);
        else
            report.invalidIds.add (s.id);
    }

    if (auto* tables = root.getProperty ("user_wavetables", {}).getDynamicObject())
    {
        for (int o = 0; o < kNumOscillators; ++o)
        {
            const juce::String key = "osc" + juce::String (o + 1);
            if (! tables->hasProperty (key))
                continue;
            const auto entry = tables->getProperty (key);
            WavetableData t;
            t.name = entry.getProperty ("name", "User").toString();
            t.description = entry.getProperty ("description", "").toString();
            const auto between = entry.getProperty ("between_frames", "crossfade").toString();
            t.betweenFrames = between.equalsIgnoreCase ("step") ? 1 : (between.equalsIgnoreCase ("spectral") ? 2 : 0);
            t.numFrames = (int) entry.getProperty ("num_frames", 0);
            const int frameSize = (int) entry.getProperty ("frame_size", TableView::kFrameSize);
            const auto encoding = entry.getProperty ("encoding", "float32le-base64").toString();
            if (frameSize == TableView::kFrameSize && encoding == "float32le-base64"
                && t.numFrames > 0 && t.numFrames <= UserWavetable::kMaxFrames
                && wavetable_import::decodeSamples (entry.getProperty ("data", "").toString(), t.samples) && t.isValid())
                out.wavetables[(size_t) o] = std::move (t);
            else
                report.invalidWavetables.add (key);
        }
    }

    if (const auto t = root.getProperty ("tuning", {}); t.isObject())
    {
        TuningData data { t.getProperty ("name", "Tuning").toString(), t.getProperty ("scl", "").toString(),
                          t.getProperty ("kbm", "").toString(), t.getProperty ("tun", "").toString() };
        tuning::PitchTable table;
        juce::String error;
        if (tuning::tableFor (data, table, error))
            out.tuning = data;
        else
            report.invalidTuning = error.isNotEmpty() ? error : juce::String ("unreadable tuning");
    }

    if (auto* shapes = root.getProperty ("lfo_shapes", {}).getDynamicObject())
        for (int k = 0; k < kNumLfos; ++k)
        {
            const juce::String key = "lfo" + juce::String (k + 1);
            if (! shapes->hasProperty (key))
                continue;
            if (! lfo::fromVar (shapes->getProperty (key), out.lfoShapes[(size_t) k]))
                report.invalidLfoShapes.add (key);
        }

    report.ok = true;
    return report;
}

LoadReport fromJson (const juce::String& json, Preset& out)
{
    juce::var root;
    const auto result = juce::JSON::parse (json, root);
    if (result.failed() || ! root.isObject())
    {
        LoadReport report;
        report.error = result.failed() ? result.getErrorMessage() : juce::String ("preset is not a JSON object");
        return report;
    }
    return fromVar (root, out);
}

} // namespace autosynth::preset
