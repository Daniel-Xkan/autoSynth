#include "ui/ModRoutes.h"

#include <cmath>

namespace autosynth::ui
{

namespace
{
std::vector<ModSlot> discover (const std::vector<ParamSpec>& specs)
{
    auto find = [&] (const juce::String& id)
    {
        for (size_t i = 0; i < specs.size(); ++i)
            if (specs[i].id == id.toStdString())
                return (int) i;
        return -1;
    };
    std::vector<ModSlot> out;
    for (int n = 1;; ++n)
    {
        const auto m = "mod" + juce::String (n) + "_";
        ModSlot s { n, find (m + "source"), find (m + "destination"), find (m + "amount"),
                    find (m + "scale_source"), find (m + "curve"), find (m + "bipolar") };
        if (s.source < 0 || s.destination < 0 || s.amount < 0)
            break;
        out.push_back (s);
    }
    return out;
}

int option (float v) { return (int) std::lround (v); }
} // namespace

ModRoutes::ModRoutes (const std::vector<ParamSpec>& s) : specs (s), slotList (discover (s)) {}

std::vector<Route> ModRoutes::active (const std::vector<float>& values) const
{
    std::vector<Route> out;
    for (size_t i = 0; i < slotList.size(); ++i)
    {
        const auto& s = slotList[i];
        if ((size_t) s.amount >= values.size())
            break;
        const int dst = paramForDestination (option (values[(size_t) s.destination]));
        if (dst < 0)
            continue;
        const auto& srcSpec = specs[(size_t) s.source];
        const int srcOpt = juce::jlimit (0, (int) srcSpec.choices.size() - 1, option (values[(size_t) s.source]));
        Route r { (int) i, juce::String (srcSpec.choices[(size_t) srcOpt]), dst, values[(size_t) s.amount] };
        if (s.scale >= 0 && (size_t) s.scale < values.size())
        {
            const auto& c = specs[(size_t) s.scale].choices;
            r.scaledBy = c[(size_t) juce::jlimit (0, (int) c.size() - 1, option (values[(size_t) s.scale]))];
        }
        if (s.curve >= 0 && (size_t) s.curve < values.size())
            r.curve = values[(size_t) s.curve];
        if (s.bipolar >= 0 && (size_t) s.bipolar < values.size())
            r.bipolar = values[(size_t) s.bipolar] > 0.5f;
        out.push_back (r);
    }
    return out;
}

float ModRoutes::depthFor (const std::vector<float>& values, int param) const
{
    float d = 0.0f;
    for (const auto& r : active (values))
        if (r.destParam == param && r.source != "None")
            d += r.amount;
    return d;
}

int ModRoutes::lastSlotFor (const std::vector<float>& values, int param) const
{
    int slot = -1;
    for (const auto& r : active (values))
        if (r.destParam == param)
            slot = r.slot;
    return slot;
}

int ModRoutes::freeSlot (const std::vector<float>& values) const
{
    for (size_t i = 0; i < slotList.size(); ++i)
        if ((size_t) slotList[i].destination < values.size() && paramForDestination (option (values[(size_t) slotList[i].destination])) < 0)
            return (int) i;
    return -1;
}

Changes ModRoutes::addRoute (const std::vector<float>& values, const juce::String& source, int param, float amount) const
{
    const int src = sourceIndex (source), dst = destinationIndex (param);
    if (src <= 0 || dst < 0)
        return {};
    for (const auto& r : active (values))
        if (r.destParam == param && sourceIndex (r.source) == src)
            return setAmount (r.slot, amount);
    const int slot = freeSlot (values);
    if (slot < 0)
        return {};
    const auto& s = slotList[(size_t) slot];
    Changes c { { s.source, (float) src }, { s.destination, (float) dst }, { s.amount, juce::jlimit (-1.0f, 1.0f, amount) } };
    for (int p : { s.scale, s.curve, s.bipolar })  // a reused slot starts plain
        if (p >= 0)
            c.push_back ({ p, specs[(size_t) p].defaultValue });
    return c;
}

Changes ModRoutes::setAmount (int slot, float amount) const
{
    if (slot < 0 || slot >= (int) slotList.size())
        return {};
    return { { slotList[(size_t) slot].amount, juce::jlimit (-1.0f, 1.0f, amount) } };
}

Changes ModRoutes::setSource (int slot, const juce::String& source) const
{
    const int src = sourceIndex (source);
    if (slot < 0 || slot >= (int) slotList.size() || src < 0)
        return {};
    return { { slotList[(size_t) slot].source, (float) src } };
}

Changes ModRoutes::setDestination (int slot, int param) const
{
    const int dst = destinationIndex (param);
    if (slot < 0 || slot >= (int) slotList.size() || dst < 0)
        return {};
    return { { slotList[(size_t) slot].destination, (float) dst } };
}

Changes ModRoutes::setScaledBy (int slot, const juce::String& source) const
{
    if (slot < 0 || slot >= (int) slotList.size() || slotList[(size_t) slot].scale < 0)
        return {};
    const auto& c = specs[(size_t) slotList[(size_t) slot].scale].choices;
    for (size_t i = 0; i < c.size(); ++i)
        if (juce::String (c[i]).equalsIgnoreCase (source))
            return { { slotList[(size_t) slot].scale, (float) i } };
    return {};
}

Changes ModRoutes::setCurve (int slot, float curve) const
{
    if (slot < 0 || slot >= (int) slotList.size() || slotList[(size_t) slot].curve < 0)
        return {};
    return { { slotList[(size_t) slot].curve, juce::jlimit (-1.0f, 1.0f, curve) } };
}

Changes ModRoutes::setBipolar (int slot, bool bipolar) const
{
    if (slot < 0 || slot >= (int) slotList.size() || slotList[(size_t) slot].bipolar < 0)
        return {};
    return { { slotList[(size_t) slot].bipolar, bipolar ? 1.0f : 0.0f } };
}

Changes ModRoutes::remove (int slot) const
{
    if (slot < 0 || slot >= (int) slotList.size())
        return {};
    const auto& s = slotList[(size_t) slot];
    Changes c { { s.source, 0.0f }, { s.destination, 0.0f }, { s.amount, 0.0f } };
    for (int p : { s.scale, s.curve, s.bipolar })
        if (p >= 0)
            c.push_back ({ p, specs[(size_t) p].defaultValue });
    return c;
}

int ModRoutes::sourceIndex (const juce::String& label) const
{
    if (slotList.empty())
        return -1;
    const auto& c = specs[(size_t) slotList.front().source].choices;
    for (size_t i = 0; i < c.size(); ++i)
        if (juce::String (c[i]).equalsIgnoreCase (label))
            return (int) i;
    return -1;
}

juce::StringArray ModRoutes::sources() const
{
    juce::StringArray out;
    if (! slotList.empty())
        for (const auto& c : specs[(size_t) slotList.front().source].choices)
            if (c != "None")
                out.add (c);
    return out;
}

int ModRoutes::destinationIndex (int param) const
{
    if (slotList.empty() || param < 0 || param >= (int) specs.size())
        return -1;
    const auto& c = specs[(size_t) slotList.front().destination].choices;
    for (size_t i = 1; i < c.size(); ++i)
        if (c[i] == specs[(size_t) param].id)
            return (int) i;
    return -1;
}

int ModRoutes::paramForDestination (int opt) const
{
    if (slotList.empty())
        return -1;
    const auto& c = specs[(size_t) slotList.front().destination].choices;
    if (opt <= 0 || opt >= (int) c.size())
        return -1;
    for (size_t i = 0; i < specs.size(); ++i)
        if (specs[i].id == c[(size_t) opt])
            return (int) i;
    return -1;
}

} // namespace autosynth::ui
