#include "ui/PresetStore.h"

#include "BinaryData.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace autosynth::ui
{

juce::String sourceLabel (PresetSource s)
{
    switch (s)
    {
        case PresetSource::User:   return "Yours";
        case PresetSource::Claude: return "Made with Claude";
        case PresetSource::Factory: break;
    }
    return "Factory";
}

namespace
{
float value (const std::vector<float>& v, const char* id)
{
    const int i = findParamIndex (id);
    return i >= 0 && i < (int) v.size() ? v[(size_t) i] : 0.0f;
}

juce::String choice (const std::vector<float>& v, const char* id)
{
    const int i = findParamIndex (id);
    if (i < 0 || i >= (int) v.size())
        return {};
    const auto& c = parameterList()[(size_t) i].choices;
    const int k = juce::jlimit (0, (int) c.size() - 1, (int) std::lround (v[(size_t) i]));
    return c.empty() ? juce::String() : juce::String (c[(size_t) k]);
}

bool on (const std::vector<float>& v, const char* id) { return value (v, id) > 0.5f; }

int activeRoutes (const std::vector<float>& v)
{
    int n = 0;
    for (int s = 1; s <= kNumModSlots; ++s)
    {
        const auto d = "mod" + std::to_string (s) + "_destination";
        const auto a = "mod" + std::to_string (s) + "_amount";
        if (value (v, d.c_str()) > 0.5f && std::abs (value (v, a.c_str())) > 1.0e-4f)
            ++n;
    }
    return n;
}

juce::String niceList (const juce::StringArray& items)
{
    if (items.size() <= 1)
        return items.joinIntoString ("");
    return items.joinIntoString (", ", 0, items.size() - 1) + " and " + items[items.size() - 1];
}
} // namespace

juce::String inferType (const juce::String& name, const std::vector<float>& v)
{
    const auto n = name.toLowerCase();
    const std::pair<const char*, const char*> words[] = { { "pad", "Pad" },     { "bass", "Bass" },   { "lead", "Lead" },
                                                          { "pluck", "Pluck" }, { "keys", "Keys" },   { "piano", "Keys" },
                                                          { "organ", "Keys" },  { "bell", "Keys" },   { "fx", "FX" },
                                                          { "riser", "FX" },    { "sweep", "FX" } };
    for (const auto& [w, t] : words)
        if (n.contains (w))
            return t;
    if (value (v, "env1_attack") > 0.3f)
        return "Pad";
    if (value (v, "env1_sustain") < 0.2f && value (v, "env1_decay") < 0.8f)
        return "Pluck";
    if (value (v, "osc1_octave") <= -1.0f || value (v, "sub_level") > 0.5f)
        return "Bass";
    if (choice (v, "voice_mode") != "Poly")
        return "Lead";
    return "Other";
}

juce::StringArray inferCharacter (const std::vector<float>& v)
{
    juce::StringArray tags;
    const bool lowpass = on (v, "filter1_enable") && choice (v, "filter1_type").startsWith ("Low-pass");
    const float cutoff = value (v, "filter1_cutoff");
    if (lowpass && cutoff < 1200.0f)
        tags.add ("dark");
    else if (lowpass && cutoff < 5000.0f)
        tags.add ("warm");
    else
        tags.add ("bright");
    if (activeRoutes (v) >= 2)
        tags.add ("evolving");
    if (value (v, "osc1_unison_voices") >= 4.0f && value (v, "osc1_unison_spread") > 0.4f)
        tags.add ("wide");
    if (on (v, "reverb_enable") && value (v, "reverb_mix") > 0.25f)
        tags.add ("airy");
    if (value (v, "env1_attack") > 0.3f)
        tags.add ("slow attack");
    if (on (v, "dist_enable"))
        tags.add ("gritty");
    return tags;
}

juce::String describePatch (const std::vector<float>& v)
{
    juce::StringArray oscs;
    for (int n = 1; n <= kNumOscillators; ++n)
    {
        const auto e = "osc" + std::to_string (n) + "_enable", w = "osc" + std::to_string (n) + "_wavetable";
        if (on (v, e.c_str()))
            oscs.add (choice (v, w.c_str()));
    }
    juce::StringArray parts;
    if (! oscs.isEmpty())
        parts.add (juce::String (oscs.size() == 1 ? "One oscillator" : (oscs.size() == 2 ? "Two oscillators" : "Three oscillators")) + " ("
                   + niceList (oscs) + ")");
    if (on (v, "filter1_enable"))
        parts.add ("through a " + choice (v, "filter1_type").toLowerCase() + " filter");
    const int routes = activeRoutes (v);
    if (routes > 0)
        parts.add (juce::String (routes) + (routes == 1 ? " modulation route" : " modulation routes"));
    auto sentence = parts.joinIntoString (", ");
    if (sentence.isNotEmpty())
        sentence += ".";

    juce::StringArray tail;
    tail.add (value (v, "env1_attack") > 0.3f ? "slow attack" : "fast attack");
    tail.add (value (v, "env1_release") > 1.0f ? "long release" : "short release");
    juce::StringArray fx;
    for (const auto& [id, label] : std::initializer_list<std::pair<const char*, const char*>> {
             { "dist_enable", "distortion" }, { "chorus_enable", "chorus" }, { "phaser_enable", "phaser" },
             { "delay_enable", "delay" },     { "reverb_enable", "reverb" } })
        if (on (v, id))
            fx.add (label);
    auto second = niceList (tail);
    if (! fx.isEmpty())
        second += "; " + niceList (fx);
    return (sentence + " " + second.substring (0, 1).toUpperCase() + second.substring (1) + ".").trim();
}

//==============================================================================
juce::File PresetStore::defaultUserDir()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Application Support/autoSynth/Presets");
}

PresetStore::PresetStore (juce::File dir, bool factory) : userDir (std::move (dir)), includeFactory (factory)
{
    rescan();
}

PresetInfo PresetStore::parse (const juce::String& json, PresetSource defaultSource)
{
    PresetInfo info;
    info.json = json;
    info.source = defaultSource;
    preset::Preset p;
    const auto report = preset::fromJson (json, p);
    if (! report.ok)
        return info;
    info.name = p.name;
    info.values = p.values;

    const auto meta = juce::JSON::parse (json).getProperty ("meta", {});
    info.type = meta.getProperty ("type", {}).toString();
    if (auto* arr = meta.getProperty ("character", {}).getArray())
        for (const auto& c : *arr)
            info.character.add (c.toString().toLowerCase());
    info.description = meta.getProperty ("description", {}).toString();
    info.author = meta.getProperty ("author", {}).toString().trim();
    info.descriptionByClaude = meta.getProperty ("description_by", {}).toString() == "claude";
    const auto src = meta.getProperty ("source", {}).toString();
    if (src == "claude")
        info.source = PresetSource::Claude;
    else if (src == "user")
        info.source = PresetSource::User;

    if (info.author.isEmpty() && info.source == PresetSource::Claude)
        info.author = "Claude";
    if (info.type.isEmpty())
        info.type = inferType (info.name, info.values);
    if (info.character.isEmpty())
        info.character = inferCharacter (info.values);
    if (info.description.isEmpty())
        info.description = describePatch (info.values);
    return info;
}

void PresetStore::rescan()
{
    presets.clear();
    if (includeFactory)
    {
        for (int i = 0; i < BinaryData::namedResourceListSize; ++i)
        {
            const juce::String file (BinaryData::originalFilenames[i]);
            if (! file.endsWithIgnoreCase (".json"))
                continue;
            int size = 0;
            const char* data = BinaryData::getNamedResource (BinaryData::namedResourceList[i], size);
            auto info = parse (juce::String::fromUTF8 (data, size), PresetSource::Factory);
            info.source = PresetSource::Factory;
            if (info.author.isEmpty())
                info.author = "autoSynth";
            if (info.values.size() == parameterList().size())
                presets.push_back (std::move (info));
        }
    }
    for (const auto& f : userDir.findChildFiles (juce::File::findFiles, false, "*.json"))
    {
        auto info = parse (f.loadFileAsString(), PresetSource::User);
        info.file = f;
        if (info.values.size() == parameterList().size())
            presets.push_back (std::move (info));
    }
    std::stable_sort (presets.begin(), presets.end(),
                      [] (const PresetInfo& a, const PresetInfo& b) { return a.name.compareNatural (b.name) < 0; });
    loadFavourites();
}

void PresetStore::loadFavourites()
{
    favourites.clear();
    juce::StringArray lines;
    lines.addLines (favouritesFile().loadFileAsString());
    for (const auto& l : lines)
        if (l.trim().isNotEmpty())
            favourites.insert (l.trim());
    for (auto& p : presets)
        p.favourite = favourites.count (p.name) > 0;
}

void PresetStore::setFavourite (const juce::String& name, bool on)
{
    if (on)
        favourites.insert (name);
    else
        favourites.erase (name);
    for (auto& p : presets)
        if (p.name == name)
            p.favourite = on;
    juce::StringArray lines;
    for (const auto& f : favourites)
        lines.add (f);
    userDir.createDirectory();
    favouritesFile().replaceWithText (lines.joinIntoString ("\n") + "\n");
}

int PresetStore::numFavourites() const
{
    int n = 0;
    for (const auto& p : presets)
        n += p.favourite ? 1 : 0;
    return n;
}

int PresetStore::indexOf (const juce::String& name) const
{
    for (size_t i = 0; i < presets.size(); ++i)
        if (presets[i].name == name)
            return (int) i;
    return -1;
}

std::vector<int> PresetStore::filter (const Filter& f) const
{
    std::vector<int> out;
    juce::StringArray words;
    words.addTokens (f.query.toLowerCase(), " ,", "");
    words.removeEmptyStrings();
    for (size_t i = 0; i < presets.size(); ++i)
    {
        const auto& p = presets[i];
        if (! f.types.empty() && f.types.count (p.type) == 0)
            continue;
        if (! f.sources.empty() && f.sources.count (sourceLabel (p.source)) == 0)
            continue;
        if (f.favouritesOnly && ! p.favourite)
            continue;
        if (! f.characters.empty())
        {
            bool any = false;
            for (const auto& c : p.character)
                any = any || f.characters.count (c) > 0;
            if (! any)
                continue;
        }
        // Every word must appear somewhere; a word may also match a stem ("evolving" ~ "evolve").
        const auto hay = (p.name + " " + p.description + " " + p.type + " " + p.character.joinIntoString (" ") + " " + p.author).toLowerCase();
        bool all = true;
        for (const auto& w : words)
            all = all && (hay.contains (w) || (w.length() > 4 && hay.contains (w.dropLastCharacters (3))));
        if (all)
            out.push_back ((int) i);
    }
    return out;
}

std::vector<std::pair<juce::String, int>> PresetStore::facet (Facet f, size_t maxValues) const
{
    std::map<juce::String, int> counts;
    for (const auto& p : presets)
    {
        if (f == Facet::Type)
            ++counts[p.type];
        else if (f == Facet::Source)
            ++counts[sourceLabel (p.source)];
        else
            for (const auto& c : p.character)
                ++counts[c];
    }
    std::vector<std::pair<juce::String, int>> out;
    if (f == Facet::Character)
    {
        out.assign (counts.begin(), counts.end());
        std::stable_sort (out.begin(), out.end(), [] (const auto& a, const auto& b) { return a.second > b.second; });
        if (out.size() > maxValues)
            out.resize (maxValues);
        return out;
    }
    const juce::StringArray order = f == Facet::Type ? juce::StringArray { "Pad", "Bass", "Lead", "Pluck", "Keys", "FX", "Other" }
                                                     : juce::StringArray { "Factory", "Yours", "Made with Claude" };
    for (const auto& k : order)
        if (f == Facet::Source || counts[k] > 0)
            out.push_back ({ k, counts[k] });
    for (const auto& [k, n] : counts)
        if (! order.contains (k))
            out.push_back ({ k, n });
    return out;
}

int PresetStore::save (const juce::String& name, const std::vector<float>& values, PresetSource source, const juce::String& description,
                       juce::String& error, const juce::String& author)
{
    const auto clean = juce::File::createLegalFileName (name.trim());
    if (clean.isEmpty())
    {
        error = "Give the preset a name.";
        return -1;
    }
    auto root = preset::toVar ({ name.trim(), values });
    auto* meta = new juce::DynamicObject();
    meta->setProperty ("type", inferType (name, values));
    meta->setProperty ("source", source == PresetSource::Claude ? "claude" : "user");
    if (const auto who = author.trim().isNotEmpty() ? author.trim() : (source == PresetSource::Claude ? juce::String ("Claude") : juce::String());
        who.isNotEmpty())
        meta->setProperty ("author", who);
    if (description.isNotEmpty())
    {
        meta->setProperty ("description", description);
        if (source == PresetSource::Claude)
            meta->setProperty ("description_by", "claude");
    }
    if (auto* o = root.getDynamicObject())
        o->setProperty ("meta", juce::var (meta));

    if (! userDir.createDirectory())
    {
        error = "Could not create " + userDir.getFullPathName();
        return -1;
    }
    const auto file = userDir.getChildFile (clean + ".json");
    if (! file.replaceWithText (juce::JSON::toString (root)))
    {
        error = "Could not write " + file.getFullPathName();
        return -1;
    }
    rescan();
    return indexOf (name.trim());
}

juce::File PresetStore::factoryFolder() const
{
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("autoSynth-factory-presets");
    dir.createDirectory();
    for (const auto& p : presets)
        if (p.source == PresetSource::Factory)
        {
            const auto f = dir.getChildFile (juce::File::createLegalFileName (p.name) + ".json");
            if (f.loadFileAsString() != p.json)
                f.replaceWithText (p.json);
        }
    return dir;
}

} // namespace autosynth::ui
