#include "ui/ProposalSummary.h"

#include "ui/Format.h"
#include "ui/ModRoutes.h"

#include <algorithm>
#include <cmath>

namespace autosynth::ui
{

juce::String changeCategory (const ParamSpec& s)
{
    const juce::String id (s.id);
    if (id.startsWith ("osc"))
        return "Oscillators";
    if (id.startsWith ("sub_") || id.startsWith ("noise_"))
        return "Sub and noise";
    if (id.startsWith ("filter") || id.startsWith ("env"))
        return "Filter and envelopes";
    if (id.startsWith ("mod") || id.startsWith ("lfo") || id.startsWith ("macro"))
        return "Modulation";
    for (auto* fx : { "dist_", "comp_", "chorus_", "phaser_", "eq_", "delay_", "reverb_" })
        if (id.startsWith (fx))
            return "FX";
    return "Voice and master";
}

namespace
{
juce::String percent (float a)
{
    const int p = (int) std::lround (a * 100.0f);
    return (p > 0 ? "+" : (p < 0 ? juce::String::charToString ((juce::juce_wchar) 0x2212) : juce::String())) + juce::String (std::abs (p)) + "%";
}

// One row per changed mod slot: "LFO 1 to Filter 1 cutoff", old amount (or "off") -> new.
std::vector<ChangeRow> modRows (const ai::Proposal& proposal, const std::vector<ParamSpec>& specs, const std::vector<float>& live,
                                std::vector<bool>& folded)
{
    std::vector<ChangeRow> out;
    const ModRoutes routes (specs);
    auto before = live, after = live;
    for (const auto& c : proposal.changes)
        if (c.index >= 0 && c.index < (int) live.size())
        {
            before[(size_t) c.index] = c.oldValue;
            after[(size_t) c.index] = c.newValue;
        }
    auto describe = [&] (const ModSlot& s, const std::vector<float>& v, juce::String& label, float& amount)
    {
        const int dst = routes.paramForDestination ((int) std::lround (v[(size_t) s.destination]));
        const auto& srcSpec = specs[(size_t) s.source];
        const int si = juce::jlimit (0, (int) srcSpec.choices.size() - 1, (int) std::lround (v[(size_t) s.source]));
        const juce::String src (srcSpec.choices[(size_t) si]);
        if (dst < 0 || src == "None")
            return false;
        label = src + " to " + fullLabel (specs[(size_t) dst]);
        amount = v[(size_t) s.amount];
        return true;
    };
    for (const auto& s : routes.slots())
    {
        bool touched = false;
        for (size_t i = 0; i < proposal.changes.size(); ++i)
        {
            const int idx = proposal.changes[i].index;
            if (idx == s.source || idx == s.destination || idx == s.amount)
            {
                touched = true;
                folded[i] = true;
            }
        }
        if (! touched)
            continue;
        juce::String l0, l1;
        float a0 = 0.0f, a1 = 0.0f;
        const bool was = describe (s, before, l0, a0), is = describe (s, after, l1, a1);
        ChangeRow r;
        r.param = s.amount;
        if (is)
        {
            r.label = l1;
            r.before = was && l0 == l1 ? percent (a0) : juce::String ("off");
            r.after = percent (a1);
        }
        else if (was)
        {
            r.label = l0;
            r.before = percent (a0);
            r.after = "removed";
        }
        else
            continue;
        r.weight = juce::jmax (0.3f, std::abs (a1 - (was && l0 == l1 ? a0 : 0.0f)));
        out.push_back (r);
    }
    return out;
}
} // namespace

ProposalSummary summarise (const ai::Proposal& proposal, size_t topCount, const std::vector<ParamSpec>& specs, const std::vector<float>* live)
{
    ProposalSummary out;
    std::vector<ChangeRow> rows;
    std::vector<bool> folded (proposal.changes.size(), false);
    std::vector<ChangeRow> mods;
    if (live != nullptr && live->size() == specs.size())
        mods = modRows (proposal, specs, *live, folded);
    for (size_t ci = 0; ci < proposal.changes.size(); ++ci)
    {
        const auto& c = proposal.changes[ci];
        if (c.index < 0 || c.index >= (int) specs.size() || folded[ci])
            continue;
        const auto& s = specs[(size_t) c.index];
        ChangeRow r;
        r.param = c.index;
        r.label = fullLabel (s);
        r.before = formatValue (s, c.oldValue);
        r.after = formatValue (s, c.newValue);
        // Menus count as a large change; switches less (the module's on-mark already shows red).
        r.weight = s.type == ParamType::Choice ? 0.5f
                 : s.type == ParamType::Bool   ? 0.25f
                                               : std::abs (s.toNormalised (c.newValue) - s.toNormalised (c.oldValue));
        rows.push_back (r);
    }
    rows.insert (rows.end(), mods.begin(), mods.end());
    out.total = (int) rows.size();

    std::vector<size_t> order (rows.size());
    for (size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    // Biggest first; ties keep list order (stable), so the table reads top to bottom like the synth.
    std::stable_sort (order.begin(), order.end(), [&] (size_t a, size_t b) { return rows[a].weight > rows[b].weight; });
    std::vector<bool> inTop (rows.size(), false);
    for (size_t i = 0; i < order.size() && i < topCount; ++i)
        inTop[order[i]] = true;
    for (size_t i = 0; i < rows.size(); ++i)
        if (inTop[i])
            out.top.push_back (rows[i]);

    for (const char* name : { "Oscillators", "Sub and noise", "Filter and envelopes", "Modulation", "FX", "Voice and master" })
    {
        ChangeGroup g { name, {} };
        for (size_t i = 0; i < rows.size(); ++i)
            if (! inTop[i] && changeCategory (specs[(size_t) rows[i].param]) == name)
                g.rows.push_back (rows[i]);
        if (! g.rows.empty())
            out.groups.push_back (std::move (g));
    }
    return out;
}

} // namespace autosynth::ui
