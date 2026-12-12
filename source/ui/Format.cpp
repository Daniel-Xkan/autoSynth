#include "ui/Format.h"

#include <cmath>

namespace autosynth::ui
{

namespace
{
const juce::String minus = juce::String::charToString ((juce::juce_wchar) 0x2212);

juce::String signedText (const juce::String& positiveText, bool negative)
{
    return negative ? minus + positiveText : positiveText;
}

// Up to `maxDecimals`, trailing zeros removed.
juce::String number (double v, int maxDecimals)
{
    auto s = juce::String (std::abs (v), maxDecimals);
    if (s.containsChar ('.'))
        s = s.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    const bool negative = v < 0.0 && s != "0";
    return signedText (s, negative);
}

// Decimals so values keep about three significant figures.
int decimalsFor (double v)
{
    const double a = std::abs (v);
    return a >= 100.0 ? 0 : (a >= 10.0 ? 1 : 2);
}
} // namespace

juce::String formatValue (const ParamSpec& s, float plain)
{
    switch (s.type)
    {
        case ParamType::Choice:
        {
            const int i = juce::jlimit (0, (int) s.choices.size() - 1, (int) std::lround (plain));
            return s.choices.empty() ? juce::String() : juce::String (s.choices[(size_t) i]);
        }
        case ParamType::Bool:
            return plain > 0.5f ? "On" : "Off";
        case ParamType::Int:
        case ParamType::Float:
            break;
    }

    const auto& u = s.unit;
    const double v = s.type == ParamType::Int ? std::round (plain) : plain;
    const bool isPan = juce::String (s.id).endsWith ("_pan");

    if (isPan && u == "bipolar")
    {
        const int pct = (int) std::lround (v * 100.0);
        return pct == 0 ? juce::String ("C") : (pct < 0 ? "L" : "R") + juce::String (std::abs (pct));
    }
    if (u == "fraction" && juce::String (s.id).endsWith ("_level"))
    {
        // Oscillator, sub and noise levels are linear gains; show them in dB like a mixer.
        if (v <= 1.0e-4)
            return signedText (juce::String::charToString ((juce::juce_wchar) 0x221E), true);
        return number (std::round (20.0 * std::log10 (v)), 0) + " dB";
    }
    if (u == "fraction")
        return juce::String ((int) std::lround (v * 100.0)) + "%";
    if (u == "bipolar")
    {
        const int pct = (int) std::lround (v * 100.0);
        return (pct > 0 ? "+" : "") + signedText (juce::String (std::abs (pct)), pct < 0) + "%";
    }
    if (u == "Hz")
    {
        if (std::abs (v) >= 1000.0)
            return number (v / 1000.0, std::abs (v) >= 10000.0 ? 1 : 2) + " kHz";
        return number (v, decimalsFor (v)) + " Hz";
    }
    if (u == "s")
    {
        if (std::abs (v) < 1.0)
            return number (v * 1000.0, std::abs (v) < 0.01 ? 1 : 0) + " ms";
        return number (v, decimalsFor (v)) + " s";
    }
    if (u == "ms")
    {
        if (std::abs (v) >= 1000.0)
            return number (v / 1000.0, 2) + " s";
        return number (v, decimalsFor (v)) + " ms";
    }
    if (u == "dB")
    {
        if (v <= s.min && s.min <= -60.0f)
            return signedText (juce::String::charToString ((juce::juce_wchar) 0x221E), true);
        return number (v, 1) + " dB";
    }
    if (u == "voices")
        return juce::String ((int) std::lround (v));
    if (u == ":1")
        return number (v, 1) + ":1";
    if (u == "st" || u == "oct")
        return (v > 0.0 ? "+" : "") + number (v, s.type == ParamType::Int ? 0 : 2) + (s.type == ParamType::Int ? "" : " " + juce::String (u));
    if (u == "ct")
        return (v > 0.0 ? "+" : "") + number (v, 1) + " ct";
    if (u == "Q")
        return number (v, 2);
    return number (v, decimalsFor (v)) + (u.empty() ? juce::String() : " " + juce::String (u));
}

juce::String shortLabel (const ParamSpec& s)
{
    // The spec's name repeats its group ("Filter 1 Cutoff", "Osc 1 Unison Detune"); drop the prefix.
    juce::String name (s.name);
    const juce::String group (s.group);
    juce::StringArray prefixes { group };
    prefixes.add (group.replace ("Oscillator", "Osc"));
    prefixes.add (group.replace ("Envelope", "Env"));
    prefixes.add (group.replace ("Sub Oscillator", "Sub"));
    for (const auto& p : prefixes)
        if (p.isNotEmpty() && name.startsWithIgnoreCase (p + " "))
            return name.substring (p.length() + 1);
    return name;
}

juce::String sectionName (const ParamSpec& s)
{
    juce::String g (s.group);
    if (g.startsWith ("Oscillator "))
        return "OSC " + g.fromFirstOccurrenceOf ("Oscillator ", false, false);
    if (g == "Envelope 1")
        return "Amp";
    if (g.startsWith ("Envelope "))
        return "Env " + g.fromFirstOccurrenceOf ("Envelope ", false, false);
    if (g == "Sub Oscillator")
        return "Sub";
    return g;
}

juce::String fullLabel (const ParamSpec& s)
{
    const auto shortName = shortLabel (s);
    if (shortName == juce::String (s.name))
        return shortName;
    return sectionName (s) + " " + shortName.toLowerCase();
}

} // namespace autosynth::ui
