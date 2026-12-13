#include "ai/PatchTools.h"

#include "dsp/DspUtils.h"

#include "preset/Preset.h"

#include <cmath>
#include <map>

namespace autosynth::ai
{

namespace
{
bool isDimensionless (const std::string& unit)
{
    return unit == "fraction" || unit == "bipolar" || unit == "option" || unit == "on/off" || unit.empty();
}

juce::String normaliseLabel (const juce::String& s)
{
    return s.toLowerCase().removeCharacters (" -_");
}

juce::String numberText (double v)
{
    if (v == 0.0)
        return "0";
    const int digits = juce::jlimit (0, 6, 4 - (int) std::ceil (std::log10 (std::abs (v))));
    auto t = juce::String (v, digits);
    if (t.containsChar ('.'))
        t = t.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    return t;
}

double roundSignificant (double v)
{
    return numberText (v).getDoubleValue();
}

bool readNumber (const juce::var& v, double& out)
{
    if (v.isInt() || v.isInt64() || v.isDouble())
    {
        out = (double) v;
        return true;
    }
    if (v.isString())
    {
        const auto t = v.toString().trim();
        if (t.isEmpty() || ! (juce::CharacterFunctions::isDigit (t[0]) || t[0] == '-' || t[0] == '+' || t[0] == '.'))
            return false;
        out = t.getDoubleValue();
        return true;
    }
    return false;
}

juce::var toVar (const juce::StringArray& a)
{
    juce::Array<juce::var> arr;
    for (const auto& s : a)
        arr.add (s);
    return arr;
}

juce::String resultJson (const juce::var& v) { return toCompactJson (v); }

ToolOutcome errorOutcome (const juce::String& message)
{
    ToolOutcome o;
    o.isError = true;
    o.result = resultJson (makeObject ({ { "error", message } }));
    return o;
}

juce::var schema (std::initializer_list<std::pair<const char*, juce::var>> props, juce::StringArray required)
{
    auto* p = new juce::DynamicObject();
    for (const auto& kv : props)
        p->setProperty (juce::Identifier (kv.first), kv.second);
    auto s = makeObject ({ { "type", "object" }, { "properties", juce::var (p) } });
    if (! required.isEmpty())
        s.getDynamicObject()->setProperty ("required", toVar (required));
    return s;
}

juce::var prop (const char* type, const juce::String& description)
{
    return makeObject ({ { "type", type }, { "description", description } });
}
} // namespace

//==============================================================================
void PresetLibrary::addDirectory (const juce::File& dir)
{
    for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, "*.json"))
    {
        preset::Preset p;
        if (preset::fromJson (f.loadFileAsString(), p).ok)
            add (p.name.isNotEmpty() ? p.name : f.getFileNameWithoutExtension(), f);
    }
    std::sort (entries.begin(), entries.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });
}

void PresetLibrary::add (const juce::String& name, const juce::File& file)
{
    entries.emplace_back (name, file);
}

juce::StringArray PresetLibrary::names() const
{
    juce::StringArray n;
    for (const auto& e : entries)
        n.add (e.first);
    return n;
}

bool PresetLibrary::load (const juce::String& name, std::vector<float>& out, juce::String& error) const
{
    for (const auto& e : entries)
        if (e.first.equalsIgnoreCase (name.trim()))
        {
            preset::Preset p;
            const auto report = preset::fromJson (e.second.loadFileAsString(), p);
            if (! report.ok)
            {
                error = report.error;
                return false;
            }
            out = p.values;
            return true;
        }
    error = "no preset named '" + name + "'. Available: " + names().joinIntoString (", ");
    return false;
}

//==============================================================================
ValueCheck validateValue (const ParamSpec& s, const juce::var& v)
{
    ValueCheck c;
    switch (s.type)
    {
        case ParamType::Choice:
        {
            if (v.isString())
            {
                const auto text = v.toString().trim();
                for (size_t i = 0; i < s.choices.size(); ++i)
                    if (text.equalsIgnoreCase (juce::String (s.choices[i])))
                        return { true, (float) i, false, {} };
                for (size_t i = 0; i < s.choices.size(); ++i)
                    if (normaliseLabel (text) == normaliseLabel (juce::String (s.choices[i])))
                        return { true, (float) i, false, {} };
            }
            double d = 0.0;
            if (! v.isString() && ! v.isBool() && readNumber (v, d) && std::isfinite (d))
            {
                const double r = std::round (d);
                if (r >= 0.0 && r < (double) s.choices.size())
                    return { true, (float) r, false, {} };
            }
            c.note = s.choices.size() > 24 ? "must be 'none' or the id of a modulatable parameter"
                                           : "must be one of: " + juce::StringArray ([&] {
                                                 juce::StringArray a;
                                                 for (const auto& x : s.choices)
                                                     a.add (x);
                                                 return a;
                                             }()).joinIntoString (", ");
            c.note = "invalid option '" + v.toString() + "': " + c.note;
            return c;
        }

        case ParamType::Bool:
        {
            if (v.isBool())
                return { true, (bool) v ? 1.0f : 0.0f, false, {} };
            if (v.isString())
            {
                const auto t = v.toString().trim().toLowerCase();
                if (t == "on" || t == "true" || t == "yes" || t == "1")
                    return { true, 1.0f, false, {} };
                if (t == "off" || t == "false" || t == "no" || t == "0")
                    return { true, 0.0f, false, {} };
            }
            double d = 0.0;
            if (readNumber (v, d) && (d == 0.0 || d == 1.0))
                return { true, (float) d, false, {} };
            c.note = "expected true or false, got " + juce::JSON::toString (v);
            return c;
        }

        case ParamType::Int:
        case ParamType::Float:
        {
            double d = 0.0;
            if (v.isBool() || ! readNumber (v, d))
            {
                c.note = "expected a number, got " + juce::JSON::toString (v);
                return c;
            }
            if (! std::isfinite (d))
            {
                c.note = "value is not finite";
                return c;
            }
            c.ok = true;
            const auto unit = isDimensionless (s.unit) ? juce::String() : " " + juce::String (s.unit);
            double clamped = d;
            if (d < s.min)
            {
                clamped = s.min;
                c.adjusted = true;
                c.note = "clamped " + numberText (d) + " to the minimum " + numberText (s.min) + unit;
            }
            else if (d > s.max)
            {
                clamped = s.max;
                c.adjusted = true;
                c.note = "clamped " + numberText (d) + " to the maximum " + numberText (s.max) + unit;
            }
            c.value = s.snap ((float) clamped);
            if (! c.adjusted && std::abs ((double) c.value - clamped) > 1.0e-6 * std::max (1.0, (double) (s.max - s.min)))
            {
                c.adjusted = true;
                c.note = "rounded " + numberText (d) + " to " + numberText (c.value) + unit + " (step " + numberText (s.step) + ")";
            }
            return c;
        }
    }
    return c;
}

juce::var valueToJson (const ParamSpec& s, float v)
{
    switch (s.type)
    {
        case ParamType::Choice:
            return juce::String (s.choices[(size_t) juce::jlimit (0, (int) s.choices.size() - 1, (int) std::lround (v))]);
        case ParamType::Bool:
            return v > 0.5f;
        case ParamType::Int:
            return (int) std::lround (v);
        case ParamType::Float:
            return roundSignificant (v);
    }
    return {};
}

juce::String formatValue (const ParamSpec& s, float v)
{
    switch (s.type)
    {
        case ParamType::Choice:
            return valueToJson (s, v).toString();
        case ParamType::Bool:
            return v > 0.5f ? "on" : "off";
        case ParamType::Int:
        case ParamType::Float:
            return numberText (s.type == ParamType::Int ? std::round (v) : v) + (isDimensionless (s.unit) ? juce::String() : " " + juce::String (s.unit));
    }
    return {};
}

//==============================================================================
PatchToolbox::PatchToolbox (std::vector<float> start, const PresetLibrary* p) : values (std::move (start)), presets (p)
{
    if (values.size() != specs.size())
    {
        auto defaults = preset::defaultValues();
        for (size_t i = 0; i < values.size() && i < defaults.size(); ++i)
            defaults[i] = values[i];
        values = defaults;
    }
}

PatchToolbox::SlotIds PatchToolbox::slot (int i)
{
    const auto prefix = "mod" + std::to_string (i + 1) + "_";
    return { paramIndex (prefix + "source"), paramIndex (prefix + "destination"), paramIndex (prefix + "amount"),
             paramIndex (prefix + "scale_source"), paramIndex (prefix + "curve"), paramIndex (prefix + "bipolar") };
}

std::vector<ToolDefinition> PatchToolbox::definitions (const PresetLibrary* presets)
{
    std::vector<ToolDefinition> d;

    d.push_back ({ "get_patch",
                   "Returns the current patch: every parameter that differs from its default (plain units, choices as text) "
                   "and the active modulation slots. Parameters not listed are at their catalogue default. Also the "
                   "microtuning's name (\"tuning\", when not standard 12-TET) and the name of each LFO's drawn Custom shape.",
                   schema ({ { "group", prop ("string", "Optional: only parameters whose group or id prefix matches, e.g. \"Filter 1\" or \"osc2\".") },
                             { "include_defaults", prop ("boolean", "Also list parameters at their default value. Default false.") } },
                           {}) });

    auto valuesProp = makeObject ({ { "type", "object" },
                                    { "description", "Map of parameter id to new value in plain units, e.g. {\"filter1_cutoff\": 800, "
                                                     "\"filter1_type\": \"Low-pass 24\", \"osc2_enable\": true}. Choices take their text." },
                                    { "additionalProperties", makeObject ({ { "type", toVar ({ "number", "string", "boolean" }) } }) } });
    d.push_back ({ "set_parameters",
                   "Sets any number of parameters at once. Values are checked against the catalogue: out-of-range numbers are "
                   "clamped, stepped values rounded, and invalid ids or options rejected; the result lists what was applied, "
                   "adjusted or rejected. Prefer add_modulation/remove_modulation for the mod matrix.",
                   schema ({ { "values", valuesProp } }, { "values" }) });

    d.push_back ({ "add_modulation",
                   "Routes a modulation source to a parameter (uses a free slot of the " + juce::String (kNumModSlots)
                       + ", or updates the slot that already has this source and destination). The amount (-1..1) is added to the "
                         "destination's normalised knob position times the source value. Optional: scaled_by, curve, bipolar "
                         "(left at their defaults when omitted on a new route; kept when updating).",
                   schema ({ { "source", prop ("string", "Source, e.g. \"LFO 1\", \"Env 2\", \"Velocity\", \"Mod Wheel\", \"Macro 1\".") },
                             { "destination", prop ("string", "Id of a modulatable parameter, e.g. \"filter1_cutoff\".") },
                             { "amount", prop ("number", "Depth, -1..1. 0.2-0.4 is a clear but moderate effect.") },
                             { "scaled_by", prop ("string", "Optional second source that multiplies the amount, e.g. \"Mod Wheel\" to fade "
                                                            "the route in with the wheel. \"None\" removes it.") },
                             { "curve", prop ("number", "Optional -1..1 bend of the source: 0 straight, positive rises late, negative rises early.") },
                             { "bipolar", prop ("boolean", "Optional: centre a 0..1 source (envelope, velocity, macro...) to -1..1.") } },
                           { "source", "destination", "amount" }) });

    d.push_back ({ "remove_modulation",
                   "Clears modulation slots: by slot number, or every slot matching a destination (and optionally a source).",
                   schema ({ { "slot", prop ("integer", "Slot number 1-" + juce::String (kNumModSlots) + ".") },
                             { "source", prop ("string", "Only slots with this source.") },
                             { "destination", prop ("string", "Slots targeting this parameter id.") } },
                           {}) });

    d.push_back ({ "load_wavetable",
                   "Selects the wavetable of an oscillator (and turns the oscillator on). Optionally sets the morph position. "
                   "\"User\" plays the oscillator's own table; get_patch lists each one's name and description under "
                   "user_wavetables.",
                   schema ({ { "oscillator", prop ("integer", "1, 2 or 3.") },
                             { "wavetable", makeObject ({ { "type", "string" }, { "enum", [] {
                                                              juce::Array<juce::var> a;
                                                              for (const auto& w : choices::wavetables())
                                                                  a.add (juce::String (w));
                                                              return juce::var (a);
                                                          }() } }) },
                             { "position", prop ("number", "Optional morph position 0..1.") } },
                           { "oscillator", "wavetable" }) });

    if (presets != nullptr && ! presets->names().isEmpty())
    {
        juce::Array<juce::var> names;
        for (const auto& n : presets->names())
            names.add (n);
        d.push_back ({ "load_preset",
                       "Replaces the whole patch with a factory preset as a starting point; refine it afterwards with the other tools.",
                       schema ({ { "name", makeObject ({ { "type", "string" }, { "enum", juce::var (names) } }) } }, { "name" }) });
    }
    return d;
}

ToolOutcome PatchToolbox::execute (const juce::String& name, const juce::var& input)
{
    if (name == "get_patch")         return getPatch (input);
    if (name == "set_parameters")    return setParameters (input);
    if (name == "add_modulation")    return addModulation (input);
    if (name == "remove_modulation") return removeModulation (input);
    if (name == "load_wavetable")    return loadWavetable (input);
    if (name == "load_preset")       return loadPreset (input);
    return errorOutcome ("unknown tool '" + name + "'. Tools: get_patch, set_parameters, add_modulation, remove_modulation, load_wavetable, load_preset.");
}

ToolOutcome PatchToolbox::getPatch (const juce::var& input) const
{
    const auto filter = input.getProperty ("group", "").toString().trim();
    const bool includeDefaults = (bool) input.getProperty ("include_defaults", false);

    auto* vals = new juce::DynamicObject();
    for (size_t i = 0; i < specs.size(); ++i)
    {
        const auto& s = specs[i];
        if (s.group == "Mod Matrix")
            continue;
        if (filter.isNotEmpty() && ! juce::String (s.group).equalsIgnoreCase (filter) && ! juce::String (s.id).startsWithIgnoreCase (filter))
            continue;
        const bool atDefault = std::abs (values[i] - s.defaultValue) <= 1.0e-6f * std::max (1.0f, s.max - s.min);
        if (atDefault && ! includeDefaults)
            continue;
        vals->setProperty (juce::Identifier (s.id), valueToJson (s, values[i]));
    }

    juce::Array<juce::var> mods;
    for (int k = 0; k < kNumModSlots; ++k)
    {
        const auto ids = slot (k);
        if (std::lround (values[(size_t) ids.destination]) == 0)
            continue;
        auto route = makeObject ({ { "slot", k + 1 },
                                   { "source", valueToJson (specs[(size_t) ids.source], values[(size_t) ids.source]) },
                                   { "destination", valueToJson (specs[(size_t) ids.destination], values[(size_t) ids.destination]) },
                                   { "amount", valueToJson (specs[(size_t) ids.amount], values[(size_t) ids.amount]) } });
        // The optional fields only when set, to keep the patch compact.
        if (std::lround (values[(size_t) ids.scaleSource]) != 0)
            route.getDynamicObject()->setProperty ("scaled_by", valueToJson (specs[(size_t) ids.scaleSource], values[(size_t) ids.scaleSource]));
        if (std::abs (values[(size_t) ids.curve]) > 1.0e-6f)
            route.getDynamicObject()->setProperty ("curve", valueToJson (specs[(size_t) ids.curve], values[(size_t) ids.curve]));
        if (values[(size_t) ids.bipolar] > 0.5f)
            route.getDynamicObject()->setProperty ("bipolar", true);
        mods.add (route);
    }

    auto result = makeObject ({ { "values", juce::var (vals) }, { "modulation", mods },
                                { "note", includeDefaults ? "all values listed" : "parameters not listed are at their default" } });
    // The resulting effect order, only when it differs from the default.
    const auto order = effectOrder (values);
    bool reordered = false;
    for (size_t e = 0; e < order.size(); ++e)
        reordered = reordered || order[e] != (int) e;
    if (reordered && (filter.isEmpty() || juce::String ("Effect Order").containsIgnoreCase (filter) || filter.startsWithIgnoreCase ("fxorder")))
    {
        juce::StringArray names;
        for (int e : order)
            names.add (choices::effects()[(size_t) e].name);
        result.getDynamicObject()->setProperty ("effect_order", names.joinIntoString (" > "));
    }
    juce::Array<juce::var> tables;
    for (int k = 0; k < kNumOscillators; ++k)
    {
        const auto& t = userTables[(size_t) k];
        if (t.frames <= 0)
            continue;
        if (filter.isNotEmpty() && ! ("osc" + juce::String (k + 1)).startsWithIgnoreCase (filter)
            && ! juce::String ("Oscillator " + juce::String (k + 1)).equalsIgnoreCase (filter) && ! filter.equalsIgnoreCase ("wavetables"))
            continue;
        auto entry = makeObject ({ { "oscillator", k + 1 }, { "name", t.name }, { "frames", t.frames } });
        if (t.description.isNotEmpty())
            entry.getDynamicObject()->setProperty ("description", t.description);
        tables.add (entry);
    }
    if (! tables.isEmpty())
        result.getDynamicObject()->setProperty ("user_wavetables", tables);  // wavetable "User" plays these

    // Microtuning (not a parameter): its name, when it is not standard.
    if (extras.tuningName.isNotEmpty() && (filter.isEmpty() || filter.containsIgnoreCase ("tun") || filter.equalsIgnoreCase ("Master")))
        result.getDynamicObject()->setProperty ("tuning", extras.tuningName);
    // LFOs playing their drawn shape ("Custom"): the shape's name.
    juce::Array<juce::var> shapes;
    for (int k = 0; k < kNumLfos; ++k)
    {
        const int shapeParam = findParamIndex ("lfo" + std::to_string (k + 1) + "_shape");
        if (shapeParam < 0 || (int) std::lround (values[(size_t) shapeParam]) != dsp::kLfoCustom)
            continue;
        if (filter.isNotEmpty() && ! ("lfo" + juce::String (k + 1)).startsWithIgnoreCase (filter)
            && ! juce::String ("LFO " + juce::String (k + 1)).equalsIgnoreCase (filter))
            continue;
        shapes.add (makeObject ({ { "lfo", k + 1 }, { "custom_shape", extras.customShapeNames[(size_t) k].isNotEmpty() ? extras.customShapeNames[(size_t) k] : juce::String ("Custom") } }));
    }
    if (! shapes.isEmpty())
        result.getDynamicObject()->setProperty ("lfo_custom_shapes", shapes);
    ToolOutcome o;
    o.result = resultJson (result);
    return o;
}

bool PatchToolbox::setChecked (int index, const juce::var& v, juce::var& applied, juce::StringArray& adjustments, juce::String& error)
{
    const auto& s = specs[(size_t) index];
    const auto check = validateValue (s, v);
    if (! check.ok)
    {
        error = check.note;
        return false;
    }
    values[(size_t) index] = check.value;
    applied = valueToJson (s, check.value);
    if (check.adjusted)
        adjustments.add (juce::String (s.id) + ": " + check.note);
    return true;
}

ToolOutcome PatchToolbox::setParameters (const juce::var& input)
{
    // Accept {"values": {...}} and, leniently, the map at the top level.
    auto map = input.getProperty ("values", {});
    if (! map.isObject() && input.isObject())
        map = input;
    if (! map.isObject() || map.getDynamicObject()->getProperties().isEmpty())
        return errorOutcome ("expected {\"values\": {\"<parameter id>\": <value>, ...}}");

    auto* applied = new juce::DynamicObject();
    auto* errors = new juce::DynamicObject();
    ToolOutcome o;
    for (const auto& kv : map.getDynamicObject()->getProperties())
    {
        const auto id = kv.name.toString();
        const int index = findParamIndex (id.toStdString());
        if (index < 0)
        {
            errors->setProperty (kv.name, "unknown parameter id");
            continue;
        }
        juce::var appliedValue;
        juce::String error;
        if (setChecked (index, kv.value, appliedValue, o.adjustments, error))
            applied->setProperty (kv.name, appliedValue);
        else
            errors->setProperty (kv.name, error);
    }

    auto result = makeObject ({ { "applied", juce::var (applied) } });
    if (! o.adjustments.isEmpty())
        result.getDynamicObject()->setProperty ("adjusted", toVar (o.adjustments));
    if (! errors->getProperties().isEmpty())
        result.getDynamicObject()->setProperty ("rejected", juce::var (errors));
    o.isError = applied->getProperties().isEmpty();
    o.result = resultJson (result);
    return o;
}

ToolOutcome PatchToolbox::addModulation (const juce::var& input)
{
    const auto s0 = slot (0);
    const auto& srcSpec = specs[(size_t) s0.source];
    const auto& dstSpec = specs[(size_t) s0.destination];
    const auto& amtSpec = specs[(size_t) s0.amount];

    const auto src = validateValue (srcSpec, input.getProperty ("source", {}));
    if (! src.ok || std::lround (src.value) == 0)
        return errorOutcome ("source: " + (src.ok ? juce::String ("must not be None") : src.note));
    const auto dst = validateValue (dstSpec, input.getProperty ("destination", {}));
    if (! dst.ok || std::lround (dst.value) == 0)
    {
        const auto id = input.getProperty ("destination", "").toString();
        const int idx = findParamIndex (id.toStdString());
        return errorOutcome ("destination: " + (idx >= 0 ? "'" + id + "' cannot be modulated" : dst.note));
    }
    if (input.getProperty ("amount", {}).isVoid())
        return errorOutcome ("amount is required (-1..1)");
    const auto amt = validateValue (amtSpec, input.getProperty ("amount", {}));
    if (! amt.ok)
        return errorOutcome ("amount: " + amt.note);

    // Optional fields.
    const auto scaleVar = input.getProperty ("scaled_by", {}), curveVar = input.getProperty ("curve", {}),
               bipolarVar = input.getProperty ("bipolar", {});
    ValueCheck scale, curve, bipolar;
    if (! scaleVar.isVoid() && ! (scale = validateValue (specs[(size_t) s0.scaleSource], scaleVar)).ok)
        return errorOutcome ("scaled_by: " + scale.note);
    if (! curveVar.isVoid() && ! (curve = validateValue (specs[(size_t) s0.curve], curveVar)).ok)
        return errorOutcome ("curve: " + curve.note);
    if (! bipolarVar.isVoid() && ! (bipolar = validateValue (specs[(size_t) s0.bipolar], bipolarVar)).ok)
        return errorOutcome ("bipolar: " + bipolar.note);

    int target = -1;
    for (int k = 0; k < kNumModSlots && target < 0; ++k)
    {
        const auto ids = slot (k);
        if (std::lround (values[(size_t) ids.source]) == std::lround (src.value)
            && std::lround (values[(size_t) ids.destination]) == std::lround (dst.value))
            target = k;
    }
    bool isNew = false;
    for (int k = 0; k < kNumModSlots && target < 0; ++k)
        if (std::lround (values[(size_t) slot (k).destination]) == 0)
        {
            target = k;
            isNew = true;
        }
    if (target < 0)
        return errorOutcome ("all " + juce::String (kNumModSlots) + " modulation slots are in use; remove one first");

    const auto ids = slot (target);
    values[(size_t) ids.source] = src.value;
    values[(size_t) ids.destination] = dst.value;
    values[(size_t) ids.amount] = amt.value;
    auto setOptional = [&] (int id, const juce::var& requested, const ValueCheck& check)
    {
        if (! requested.isVoid())
            values[(size_t) id] = check.value;
        else if (isNew)
            values[(size_t) id] = specs[(size_t) id].defaultValue;
    };
    setOptional (ids.scaleSource, scaleVar, scale);
    setOptional (ids.curve, curveVar, curve);
    setOptional (ids.bipolar, bipolarVar, bipolar);

    ToolOutcome o;
    if (amt.adjusted)
        o.adjustments.add ("mod" + juce::String (target + 1) + "_amount: " + amt.note);
    if (curve.adjusted)
        o.adjustments.add ("mod" + juce::String (target + 1) + "_curve: " + curve.note);
    auto result = makeObject ({ { "slot", target + 1 },
                                { "source", valueToJson (srcSpec, src.value) },
                                { "destination", valueToJson (dstSpec, dst.value) },
                                { "amount", valueToJson (amtSpec, amt.value) } });
    if (std::lround (values[(size_t) ids.scaleSource]) != 0)
        result.getDynamicObject()->setProperty ("scaled_by", valueToJson (specs[(size_t) ids.scaleSource], values[(size_t) ids.scaleSource]));
    if (std::abs (values[(size_t) ids.curve]) > 1.0e-6f)
        result.getDynamicObject()->setProperty ("curve", valueToJson (specs[(size_t) ids.curve], values[(size_t) ids.curve]));
    if (values[(size_t) ids.bipolar] > 0.5f)
        result.getDynamicObject()->setProperty ("bipolar", true);
    if (! o.adjustments.isEmpty())
        result.getDynamicObject()->setProperty ("adjusted", toVar (o.adjustments));
    o.result = resultJson (result);
    return o;
}

ToolOutcome PatchToolbox::removeModulation (const juce::var& input)
{
    const auto s0 = slot (0);
    const auto slotVar = input.getProperty ("slot", {});
    const auto srcVar = input.getProperty ("source", {});
    const auto dstVar = input.getProperty ("destination", {});

    int wantSlot = -1, wantSrc = -1, wantDst = -1;
    if (! slotVar.isVoid())
    {
        double d = 0.0;
        if (! readNumber (slotVar, d) || d < 1 || d > kNumModSlots)
            return errorOutcome ("slot must be 1-" + juce::String (kNumModSlots));
        wantSlot = (int) std::lround (d) - 1;
    }
    if (! srcVar.isVoid())
    {
        const auto c = validateValue (specs[(size_t) s0.source], srcVar);
        if (! c.ok)
            return errorOutcome ("source: " + c.note);
        wantSrc = (int) std::lround (c.value);
    }
    if (! dstVar.isVoid())
    {
        const auto c = validateValue (specs[(size_t) s0.destination], dstVar);
        if (! c.ok)
            return errorOutcome ("destination: " + c.note);
        wantDst = (int) std::lround (c.value);
    }
    if (wantSlot < 0 && wantSrc < 0 && wantDst < 0)
        return errorOutcome ("give a slot number, or a destination (and optionally a source)");

    juce::Array<juce::var> removed;
    for (int k = 0; k < kNumModSlots; ++k)
    {
        const auto ids = slot (k);
        if (wantSlot >= 0 && k != wantSlot)
            continue;
        if (wantSrc >= 0 && std::lround (values[(size_t) ids.source]) != wantSrc)
            continue;
        if (wantDst >= 0 && std::lround (values[(size_t) ids.destination]) != wantDst)
            continue;
        if (std::lround (values[(size_t) ids.destination]) == 0 && std::lround (values[(size_t) ids.source]) == 0)
            continue;
        values[(size_t) ids.source] = specs[(size_t) ids.source].defaultValue;
        values[(size_t) ids.destination] = specs[(size_t) ids.destination].defaultValue;
        for (int id : { ids.amount, ids.scaleSource, ids.curve, ids.bipolar })
            values[(size_t) id] = specs[(size_t) id].defaultValue;
        removed.add (k + 1);
    }
    if (removed.isEmpty())
        return errorOutcome ("no matching modulation slot");
    ToolOutcome o;
    o.result = resultJson (makeObject ({ { "removed_slots", removed } }));
    return o;
}

ToolOutcome PatchToolbox::loadWavetable (const juce::var& input)
{
    double d = 0.0;
    if (! readNumber (input.getProperty ("oscillator", {}), d) || std::lround (d) < 1 || std::lround (d) > kNumOscillators)
        return errorOutcome ("oscillator must be 1, 2 or 3");
    const auto osc = "osc" + juce::String (std::lround (d)) + "_";
    const int wtIndex = paramIndex ((osc + "wavetable").toStdString());

    ToolOutcome o;
    juce::var applied;
    juce::String error;
    auto requested = input.getProperty ("wavetable", {});
    const int oscIndex = (int) std::lround (d) - 1;
    const auto& own = userTables[(size_t) oscIndex];
    const auto userChoice = juce::String (choices::wavetables().back());
    juce::String ownName;
    if (requested.isString())
    {
        const auto asked = requested.toString().trim();
        if (own.frames > 0 && asked.equalsIgnoreCase (own.name.trim()) && ! asked.equalsIgnoreCase (userChoice))
        {
            requested = userChoice;
            ownName = own.name;
        }
        else if (asked.equalsIgnoreCase (userChoice) && own.frames > 0)
            ownName = own.name;
        else
            for (int k = 0; k < kNumOscillators; ++k)
                if (k != oscIndex && userTables[(size_t) k].frames > 0 && asked.equalsIgnoreCase (userTables[(size_t) k].name.trim()))
                    return errorOutcome ("\"" + asked + "\" belongs to oscillator " + juce::String (k + 1)
                                         + "; each oscillator plays only its own user table");
    }
    if (! setChecked (wtIndex, requested, applied, o.adjustments, error))
        return errorOutcome ("wavetable: " + error);

    auto result = makeObject ({ { "wavetable", applied } });
    if (ownName.isNotEmpty())
        result.getDynamicObject()->setProperty ("table", ownName);
    const auto pos = input.getProperty ("position", {});
    if (! pos.isVoid())
    {
        juce::var p;
        if (! setChecked (paramIndex ((osc + "position").toStdString()), pos, p, o.adjustments, error))
            return errorOutcome ("position: " + error);
        result.getDynamicObject()->setProperty ("position", p);
    }
    const int enableIndex = paramIndex ((osc + "enable").toStdString());
    if (values[(size_t) enableIndex] < 0.5f)
    {
        values[(size_t) enableIndex] = 1.0f;
        result.getDynamicObject()->setProperty ("note", "oscillator was off and has been turned on");
    }
    if (! o.adjustments.isEmpty())
        result.getDynamicObject()->setProperty ("adjusted", toVar (o.adjustments));
    o.result = resultJson (result);
    return o;
}

ToolOutcome PatchToolbox::loadPreset (const juce::var& input)
{
    if (presets == nullptr)
        return errorOutcome ("no presets are available");
    const auto name = input.getProperty ("name", "").toString();
    std::vector<float> loaded;
    juce::String error;
    if (! presets->load (name, loaded, error))
        return errorOutcome (error);
    values = loaded;
    ToolOutcome o;
    o.result = resultJson (makeObject ({ { "loaded", name }, { "note", "the whole patch was replaced; call get_patch to see it" } }));
    return o;
}

//==============================================================================
namespace
{
std::string withoutDigits (const std::string& text)
{
    std::string out;
    for (char c : text)
        if (c < '0' || c > '9')
            out += c;
    return out;
}
} // namespace

namespace
{
int findParamIndexIn (const std::vector<ParamSpec>& specs, const std::string& id)
{
    for (size_t i = 0; i < specs.size(); ++i)
        if (specs[i].id == id)
            return (int) i;
    return -1;
}
} // namespace

std::vector<int> effectOrder (const std::vector<float>& values)
{
    const auto& fx = choices::effects();
    std::vector<int> order;
    std::vector<long> pos;
    for (size_t e = 0; e < fx.size(); ++e)
    {
        order.push_back ((int) e);
        const int i = findParamIndex ("fxorder_" + fx[e].id);
        pos.push_back (i >= 0 && i < (int) values.size() ? std::lround (values[(size_t) i]) : (long) e + 1);
    }
    std::stable_sort (order.begin(), order.end(), [&] (int a, int b) { return pos[(size_t) a] < pos[(size_t) b]; });
    return order;
}

juce::String buildSystemPrompt (const std::vector<ParamSpec>& specs)
{
    juce::String p;
    p << "You are the sound designer inside AutoSynth, a wavetable synthesizer. The user describes a sound in words; "
         "you build it by changing the synth's parameters with the tools.\n\n"
         "How to work:\n"
         "- Start each request by calling get_patch: the user may have moved knobs since your last change.\n"
         "- Make all related changes in as few set_parameters calls as you can; use add_modulation / remove_modulation for movement "
         "(LFOs, envelopes, velocity, macros), load_wavetable to pick oscillator tables, and load_preset only when a factory preset is a "
         "much better starting point than the current patch.\n"
         "- When the user refines (\"darker\", \"more movement\", \"less reverb\"), adjust the current patch; do not start over unless asked.\n"
         "- Your changes become a proposal that the user auditions and then applies or discards, so change only what the request needs.\n"
         "- Tool results report values that were clamped, rounded or rejected. Fix rejected values; accept clamps unless they matter.\n"
         "- Keep the output level sensible: master_volume near -6 dB, and lower oscillator levels when stacking unison voices or several oscillators.\n"
         "- Envelope 1 is the amplitude envelope. Notes are tested at middle C unless the user says otherwise.\n"
         "- Finish with one to three plain sentences saying what you changed and why. No lists of every value.\n\n"
         "Values are plain units. Units: fraction = 0..1, bipolar = -1..1. Skewed ranges list the value at the knob's middle "
         "(\"mid\"). Modulation adds source x amount to the destination's normalised (0..1) knob position, so amount 0.25 sweeps a "
         "quarter of the knob range. Parameters marked ~mod can be modulation destinations.\n\n"
         "Parameter catalogue (id: range, default, description):\n";

    std::map<std::string, std::string> seen;  // description -> first id
    std::map<std::string, int> seenOptions;   // id without digits -> first parameter with those options

    // A repeated section (Oscillator 2 and 3, Filter 2, Envelope 3 and 4, LFO 2 to 4) whose
    // parameters match an earlier section's apart from the number and the defaults is written as
    // one line: which section it copies and the defaults that differ.
    std::map<std::string, std::string> groupSignature;  // group -> signature
    std::map<std::string, std::string> firstWithSignature;  // signature -> first group
    {
        std::map<std::string, std::string> sig;
        for (const auto& s : specs)
        {
            auto& g = sig[s.group];
            g += withoutDigits (s.id) + "|" + std::to_string ((int) s.type) + "|" + std::to_string (s.min) + "|" + std::to_string (s.max)
                 + "|" + std::to_string (s.skew) + "|" + (s.modulatable ? "m" : "") + "|" + s.unit + "|" + withoutDigits (s.description)
                 + "|" + std::to_string (s.choices.size()) + "\n";
        }
        for (const auto& s : specs)
            if (groupSignature.count (s.group) == 0)
            {
                groupSignature[s.group] = sig[s.group];
                firstWithSignature.emplace (sig[s.group], s.group);
            }
    }
    auto prefixOf = [] (const std::string& id) { return id.substr (0, id.find ('_') + 1); };
    auto firstOfGroup = [&specs] (const std::string& g) -> const ParamSpec*
    {
        for (const auto& x : specs)
            if (x.group == g)
                return &x;
        return nullptr;
    };

    // Low / mid / high copies of one setting (the multiband compressor's bands) whose ranges,
    // defaults and descriptions match apart from the band are written once, as
    // "comp_{low,mid,high}_gain: ... - ... each band".
    const char* bands[] = { "low", "mid", "high" };
    auto bandKey = [&] (const ParamSpec& s, int& band) -> std::string
    {
        for (int b = 0; b < 3; ++b)
        {
            const std::string w = std::string ("_") + bands[b] + "_", phrase = std::string ("the ") + bands[b] + " band";
            const auto at = s.id.find (w);
            if (at == std::string::npos || s.description.find (phrase) == std::string::npos)
                continue;
            band = b;
            auto d = s.description;
            d.replace (d.find (phrase), phrase.size(), "each band");
            return s.id.substr (0, at) + "_{}_" + s.id.substr (at + w.size()) + "|" + std::to_string (s.min) + "|" + std::to_string (s.max) + "|"
                   + std::to_string (s.defaultValue) + "|" + d;
        }
        band = -1;
        return {};
    };
    std::map<std::string, int> bandCount;
    for (const auto& s : specs)
    {
        int b = -1;
        if (const auto k = bandKey (s, b); ! k.empty())
            ++bandCount[k];
    }

    std::string group;
    for (const auto& s : specs)
    {
        if (s.group == "Mod Matrix")
            continue;
        int band = -1;
        const auto bk = bandKey (s, band);
        const bool merged = ! bk.empty() && bandCount[bk] == 3;
        if (merged && band > 0)
            continue;  // written with the low band
        if (const auto& model = firstWithSignature[groupSignature[s.group]]; model != s.group && prefixOf (s.id) != s.id)
        {
            if (group == s.group)
                continue;
            group = s.group;
            const auto* m = firstOfGroup (model);
            const auto from = prefixOf (m->id), to = prefixOf (s.id);
            p << "\n## " << group << "\n" << to << "*: same parameters as " << model << " with " << to << " for " << from;
            juce::StringArray defaults;
            for (const auto& o : specs)
                if (o.group == s.group)
                {
                    const auto mid = from + o.id.substr (to.size());
                    const int mi = findParamIndexIn (specs, mid);
                    if (mi < 0 || specs[(size_t) mi].defaultValue != o.defaultValue)
                        defaults.add (juce::String (o.id) + " " + formatValue (o, o.defaultValue));
                }
            if (! defaults.isEmpty())
                p << "; defaults that differ: " << defaults.joinIntoString (", ");
            p << ".\n";
            continue;
        }
        if (s.group == "Effect Order")
        {
            // One line for the whole group: the positions only differ by effect.
            if (group == s.group)
                continue;
            group = s.group;
            p << "\n## " << group << "\n";
            juce::StringArray ids;
            for (const auto& o : specs)
                if (o.group == s.group)
                    ids.add (juce::String (o.id) + ": def " + numberText (o.defaultValue));
            p << ids.joinIntoString (", ") << " (each " << numberText (s.min) << ".." << numberText (s.max)
              << " int) - Place of each effect in the chain, 1 = first; effects run in ascending position, ties keep the "
                 "default order. To move one effect, renumber the positions. Global distortion placed after another effect runs "
                 "without oversampling; Per Voice distortion always comes first. get_patch shows the result as effect_order.\n";
            continue;
        }
        if (s.group != group)
        {
            group = s.group;
            p << "\n## " << group << "\n";
        }
        juce::String range;
        switch (s.type)
        {
            case ParamType::Choice:
            {
                // A list of options is written once; later menus with the same options point to it.
                std::string optionsKey;
                for (const auto& x : s.choices)
                    optionsKey += x + "|";
                if (const auto o = seenOptions.find (optionsKey); o != seenOptions.end())
                {
                    range = "options as " + juce::String (specs[(size_t) o->second].id);
                    break;
                }
                seenOptions[optionsKey] = (int) (&s - specs.data());
                juce::StringArray c;
                for (const auto& x : s.choices)
                    c.add (x);
                range = c.joinIntoString ("|");
                break;
            }
            case ParamType::Bool:
                range = "on/off";
                break;
            case ParamType::Int:
            case ParamType::Float:
                range = numberText (s.min) + ".." + numberText (s.max) + (isDimensionless (s.unit) ? juce::String() : " " + juce::String (s.unit));
                if (s.unit == "fraction" || s.unit == "bipolar")
                    range << " " << s.unit;
                if (s.type == ParamType::Int)
                    range << " int";
                if (s.curve == Curve::Skewed && s.hasCentre)
                    range << " (mid " << numberText (s.centre) << ")";
                break;
        }
        if (merged)
        {
            const auto at = s.id.find ("_low_");
            p << s.id.substr (0, at) << "_{low,mid,high}_" << s.id.substr (at + 5) << ": " << range << ", def "
              << formatValue (s, s.defaultValue) << (s.modulatable ? " ~mod" : "") << " - " << bk.substr (bk.rfind ('|') + 1) << "\n";
            continue;
        }
        p << s.id << ": " << range << ", def " << formatValue (s, s.defaultValue) << (s.modulatable ? " ~mod" : "");
        // Repeated sections (osc 2-3, env 2-4, ...) describe a parameter the same way apart from the
        // section number: describe it once and point the others at it.
        const auto key = withoutDigits (s.id) + "|" + withoutDigits (s.description);
        auto it = seen.find (key);
        if (it == seen.end())
        {
            seen[key] = s.id;
            // The options are already listed as the range: drop a repeat of them in the description.
            juce::String desc (s.description);
            if (s.type == ParamType::Choice)
            {
                juce::StringArray c;
                for (const auto& x : s.choices)
                    c.add (x);
                desc = desc.replace ("Options: " + c.joinIntoString (", ") + ". ", "");
            }
            p << " - " << desc;
        }
        else
            p << " - same as " << it->second;
        p << "\n";
    }

    juce::StringArray sources;
    for (const auto& x : choices::modSources())
        if (x != "None")
            sources.add (x);
    p << "\n## Mod Matrix\n"
      << kNumModSlots << " slots (mod1..mod" << kNumModSlots << "_source/_destination/_amount/_scale_source/_curve/_bipolar); manage them "
         "with add_modulation (optional scaled_by, curve, bipolar) and remove_modulation. Sources: " << sources.joinIntoString (", ")
      << ". LFOs, Note, Pitch Bend, Random are -1..1; Stereo is +1 left/-1 right on oscillator and filter parameters (e.g. "
         "osc1_fine for stereo detune); the rest are 0..1 (Slide = CC 74, Lift = release velocity).\n";
    return p;
}

} // namespace autosynth::ai
