#include "ui/ParamLayout.h"

#include "ui/Format.h"

#include <algorithm>
#include <map>

namespace autosynth::ui
{

ControlKind kindFor (const ParamSpec& s)
{
    switch (s.type)
    {
        case ParamType::Choice: return ControlKind::Menu;
        case ParamType::Bool:   return ControlKind::Toggle;
        case ParamType::Float:
        case ParamType::Int:    break;
    }
    return ControlKind::Knob;
}

namespace
{
struct Lookup
{
    explicit Lookup (const std::vector<ParamSpec>& s) : specs (s)
    {
        for (size_t i = 0; i < specs.size(); ++i)
            index[specs[i].id] = (int) i;
    }

    int operator() (const juce::String& id) const
    {
        const auto it = index.find (id.toStdString());
        return it == index.end() ? -1 : it->second;
    }

    bool anyWithPrefix (const juce::String& prefix) const
    {
        for (const auto& s : specs)
            if (juce::String (s.id).startsWith (prefix))
                return true;
        return false;
    }

    const std::vector<ParamSpec>& specs;
    std::map<std::string, int> index;
};

// Adds a slot for `id` if the parameter exists (missing ids are skipped).
void add (std::vector<Slot>& slots, const Lookup& find, const std::vector<ParamSpec>& specs, const juce::String& id,
          const juce::String& label, const juce::String& altId = {}, const juce::String& altWhenId = {},
          const juce::String& enableId = {})
{
    const int p = find (id);
    if (p < 0)
        return;
    Slot s;
    s.param = p;
    s.label = label.isNotEmpty() ? label : shortLabel (specs[(size_t) p]);
    s.kind = kindFor (specs[(size_t) p]);
    if (altId.isNotEmpty() && find (altId) >= 0 && find (altWhenId) >= 0)
    {
        s.altParam = find (altId);
        s.altWhen = find (altWhenId);
    }
    s.enableParam = enableId.isNotEmpty() ? find (enableId) : -1;
    slots.push_back (s);
}

// Highest n for which ids "<stem>{n}_*" exist, counting from 1.
int countSections (const Lookup& find, const juce::String& stem)
{
    int n = 0;
    while (find.anyWithPrefix (stem + juce::String (n + 1) + "_"))
        ++n;
    return n;
}
} // namespace

std::set<int> MainLayout::placed() const
{
    std::set<int> s;
    auto addSection = [&] (const Section& sec)
    {
        for (int p : { sec.enableParam, sec.menuParam, sec.orderParam })
            if (p >= 0)
                s.insert (p);
        for (const auto& slot : sec.slots)
            for (int p : { slot.param, slot.altParam, slot.altWhen, slot.enableParam })
                if (p >= 0)
                    s.insert (p);
    };
    for (const auto* list : { &oscillators, &filters, &envelopes, &lfos, &effects })
        for (const auto& sec : *list)
            addSection (sec);
    addSection (subNoise);
    for (int p : { masterVolume, polyphony, glideTime })
        if (p >= 0)
            s.insert (p);
    s.insert (voiceSettings.begin(), voiceSettings.end());
    s.insert (modMatrix.begin(), modMatrix.end());
    return s;
}

MainLayout buildMainLayout (const std::vector<ParamSpec>& specs)
{
    const Lookup find (specs);
    MainLayout L;

    for (int n = 1, count = countSections (find, "osc"); n <= count; ++n)
    {
        const auto o = "osc" + juce::String (n) + "_";
        Section s;
        s.title = "OSC " + juce::String (n);
        s.prefix = o;
        s.enableParam = find (o + "enable");
        s.menuParam = find (o + "wavetable");
        // Two rows of five: the tone, then the unison stack.
        add (s.slots, find, specs, o + "position", "Position");
        add (s.slots, find, specs, o + "warp_amount", "Warp");
        add (s.slots, find, specs, o + "level", "Level");
        add (s.slots, find, specs, o + "pan", "Pan");
        add (s.slots, find, specs, o + "semitone", "Semi");
        add (s.slots, find, specs, o + "unison_voices", "Unison");
        add (s.slots, find, specs, o + "unison_detune", "Detune");
        add (s.slots, find, specs, o + "unison_spread", "Spread");
        add (s.slots, find, specs, o + "unison_stack", "Stack");
        add (s.slots, find, specs, o + "unison_frame_spread", "Frames");
        L.oscillators.push_back (std::move (s));
    }

    L.subNoise.title = "SUB / NOISE";
    L.subNoise.prefix = "sub_";
    add (L.subNoise.slots, find, specs, "sub_level", "Sub", {}, {}, "sub_enable");
    add (L.subNoise.slots, find, specs, "noise_level", "Noise", {}, {}, "noise_enable");
    add (L.subNoise.slots, find, specs, "noise_type", "Color");

    for (int n = 1, count = countSections (find, "filter"); n <= count; ++n)
    {
        const auto f = "filter" + juce::String (n) + "_";
        Section s;
        s.title = "FILTER " + juce::String (n);
        s.prefix = f;
        s.enableParam = find (f + "enable");
        s.menuParam = find (f + "type");
        add (s.slots, find, specs, f + "cutoff", "Cutoff");
        add (s.slots, find, specs, f + "resonance", "Reso");
        // Blend (LP -> BP -> HP); the Notch Spread type shows its spread in the same place.
        add (s.slots, find, specs, f + "blend", "Blend", f + "spread", f + "type");
        if (! s.slots.empty() && s.slots.back().altWhen >= 0)
            s.slots.back().altWhenValue = (int) std::distance (choices::filterTypes().begin(),
                                                               std::find (choices::filterTypes().begin(), choices::filterTypes().end(), "Notch Spread"));
        add (s.slots, find, specs, f + "drive", "Drive");
        add (s.slots, find, specs, f + "keytrack", "Key");
        add (s.slots, find, specs, f + "mix", "Mix");
        L.filters.push_back (std::move (s));
    }

    for (int n = 1, count = countSections (find, "env"); n <= count; ++n)
    {
        const auto e = "env" + juce::String (n) + "_";
        Section s;
        s.title = "ENV " + juce::String (n);
        s.prefix = e;
        // Row 1: the ADSR; row 2: delay, hold and the stage curves (DAHDSR).
        add (s.slots, find, specs, e + "attack", "Attack");
        add (s.slots, find, specs, e + "decay", "Decay");
        add (s.slots, find, specs, e + "sustain", "Sustain");
        add (s.slots, find, specs, e + "release", "Release");
        if (n == 1)
            add (s.slots, find, specs, "velocity_sensitivity", "Velocity");  // envelope 1 is the amp envelope
        else
            add (s.slots, find, specs, e + "curve", "Curve");
        add (s.slots, find, specs, e + "delay", "Delay");
        add (s.slots, find, specs, e + "hold", "Hold");
        add (s.slots, find, specs, e + "attack_curve", "A curve");
        add (s.slots, find, specs, e + "decay_curve", "D curve");
        add (s.slots, find, specs, e + "release_curve", "R curve");
        L.envelopes.push_back (std::move (s));
    }

    for (int n = 1, count = countSections (find, "lfo"); n <= count; ++n)
    {
        const auto l = "lfo" + juce::String (n) + "_";
        Section s;
        s.title = "LFO " + juce::String (n);
        s.prefix = l;
        add (s.slots, find, specs, l + "rate", "Rate", l + "sync_rate", l + "sync");
        add (s.slots, find, specs, l + "shape", "Shape");
        add (s.slots, find, specs, l + "sync", "Sync");
        add (s.slots, find, specs, l + "phase", "Phase");
        add (s.slots, find, specs, l + "fade", "Fade");
        add (s.slots, find, specs, l + "mode", "Trigger");
        add (s.slots, find, specs, l + "delay", "Delay");
        add (s.slots, find, specs, l + "smooth", "Smooth");
        L.lfos.push_back (std::move (s));
    }

    // Labels that would not fit under a knob.
    static const std::map<std::string, const char*> shortLabels { { "eq_low_resonance", "Low Reso" }, { "eq_high_resonance", "High Reso" },
                                                                  { "dist_filter_cutoff", "Filter Freq" }, { "dist_filter_resonance", "Filter Reso" },
                                                                  { "dist_filter_type", "Filter Type" }, { "flanger_stereo_phase", "Stereo" },
                                                                  { "filterfx_resonance", "Reso" } };
    // Effects: every parameter with the prefix gets a slot (new effect parameters appear automatically).
    for (const auto& info : choices::effects())
    {
        Section s;
        s.title = info.name;
        s.prefix = info.id + "_";
        s.enableParam = find (s.prefix + "enable");
        s.orderParam = find ("fxorder_" + info.id);
        // Delay time / flanger rate show the sync division while sync is on.
        const int syncP = find (s.prefix + "sync"), divP = find (s.prefix + "division");
        const int timeP = find (s.prefix + "time") >= 0 ? find (s.prefix + "time") : find (s.prefix + "rate");
        for (size_t i = 0; i < specs.size(); ++i)
        {
            const juce::String id (specs[i].id);
            if (! id.startsWith (s.prefix) || (int) i == s.enableParam || (int) i == divP)
                continue;
            if ((int) i == timeP && divP >= 0 && syncP >= 0)
                add (s.slots, find, specs, id, {}, specs[(size_t) divP].id, specs[(size_t) syncP].id);
            else
                add (s.slots, find, specs, id, shortLabels.count (id.toStdString()) ? juce::String (shortLabels.at (id.toStdString())) : juce::String());
        }
        if (s.enableParam >= 0 || ! s.slots.empty())
            L.effects.push_back (std::move (s));
    }

    L.masterVolume = find ("master_volume");
    L.polyphony = find ("polyphony");
    L.glideTime = find ("glide_time");
    // The header's voice settings pop-over (opened from "Voices" / "Glide").
    for (const char* id : { "voice_mode", "polyphony", "voice_priority", "glide_time", "glide_slope", "glide_octave_scale", "glide_always" })
        if (const int p = find (id); p >= 0)
            L.voiceSettings.push_back (p);

    for (int n = 1;; ++n)
    {
        const auto m = "mod" + juce::String (n) + "_";
        const int src = find (m + "source"), dst = find (m + "destination"), amt = find (m + "amount");
        if (src < 0 && dst < 0 && amt < 0)
            break;
        for (int p : { src, dst, amt, find (m + "scale_source"), find (m + "curve"), find (m + "bipolar") })
            if (p >= 0)
                L.modMatrix.push_back (p);
    }
    return L;
}

std::vector<FallbackGroup> fallbackGroups (const MainLayout& layout, const std::vector<ParamSpec>& specs)
{
    const auto placed = layout.placed();
    std::vector<FallbackGroup> groups;
    for (size_t i = 0; i < specs.size(); ++i)
    {
        if (placed.count ((int) i) > 0)
            continue;
        const juce::String g (specs[i].group);
        if (groups.empty() || groups.back().title != g)
        {
            // Groups are contiguous in the list; if one reappears later, append to it.
            auto it = std::find_if (groups.begin(), groups.end(), [&] (const FallbackGroup& x) { return x.title == g; });
            if (it == groups.end())
                groups.push_back ({ g, {} });
            else
                std::rotate (it, it + 1, groups.end());
        }
        Slot s;
        s.param = (int) i;
        s.label = shortLabel (specs[i]);
        s.kind = kindFor (specs[i]);
        groups.back().slots.push_back (s);
    }
    return groups;
}

} // namespace autosynth::ui
