#include "dsp/Tuning.h"

#include <limits>

namespace autosynth::tuning
{
namespace
{
// Non-comment lines (comments: lines starting with `comment`), trimmed. Blank lines are kept for
// .scl (a blank description is allowed) but skipped by callers that do not want them.
juce::StringArray contentLines (const juce::String& text, juce::juce_wchar comment)
{
    juce::StringArray lines, out;
    lines.addLines (text);
    for (auto l : lines)
    {
        l = l.trim();
        if (l.isNotEmpty() && l[0] == comment)
            continue;
        out.add (l);
    }
    return out;
}

// The first token of a line (Scala ignores anything after the value).
juce::String firstToken (const juce::String& line)
{
    return line.trim().upToFirstOccurrenceOf (" ", false, false).upToFirstOccurrenceOf ("\t", false, false);
}

bool parsePitch (const juce::String& line, double& cents)
{
    const auto t = firstToken (line);
    if (t.isEmpty())
        return false;
    if (t.containsChar ('.'))
    {
        if (! t.containsOnly ("0123456789.-+"))
            return false;
        cents = t.getDoubleValue();
        return std::isfinite (cents);
    }
    if (! t.containsOnly ("0123456789/"))
        return false;
    const double num = t.upToFirstOccurrenceOf ("/", false, false).getDoubleValue();
    const double den = t.containsChar ('/') ? t.fromFirstOccurrenceOf ("/", false, false).getDoubleValue() : 1.0;
    if (num <= 0.0 || den <= 0.0)
        return false;
    cents = 1200.0 * std::log2 (num / den);
    return std::isfinite (cents);
}

double degreeCents (const Scale& s, long long degree)
{
    const auto n = (long long) s.cents.size();
    const double period = s.cents.back();
    long long octaves = degree / n, idx = degree % n;
    if (idx < 0)
    {
        idx += n;
        --octaves;
    }
    return (double) octaves * period + (idx == 0 ? 0.0 : s.cents[(size_t) (idx - 1)]);
}

float pitchForFreq (double hz) { return (float) (69.0 + 12.0 * std::log2 (hz / 440.0)); }
} // namespace

bool parseScl (const juce::String& text, Scale& out, juce::String& error)
{
    const auto lines = contentLines (text, '!');
    if (lines.size() < 2)
    {
        error = "not a Scala file: no description and note count";
        return false;
    }
    out = {};
    out.description = lines[0];
    int i = 1;
    while (i < lines.size() && lines[i].isEmpty())
        ++i;
    if (i >= lines.size() || ! firstToken (lines[i]).containsOnly ("0123456789"))
    {
        error = "the note count is missing";
        return false;
    }
    const int count = firstToken (lines[i]).getIntValue();
    if (count < 1 || count > 1024)
    {
        error = "the note count must be 1 to 1024";
        return false;
    }
    for (++i; i < lines.size() && (int) out.cents.size() < count; ++i)
    {
        if (lines[i].isEmpty())
            continue;
        double c = 0.0;
        if (! parsePitch (lines[i], c))
        {
            error = "unreadable pitch: \"" + lines[i] + "\"";
            return false;
        }
        out.cents.push_back (c);
    }
    if ((int) out.cents.size() != count)
    {
        error = "expected " + juce::String (count) + " pitches, found " + juce::String ((int) out.cents.size());
        return false;
    }
    if (out.cents.back() <= 0.0)
    {
        error = "the period (last pitch) must be above 1/1";
        return false;
    }
    return true;
}

bool parseKbm (const juce::String& text, KeyboardMap& out, juce::String& error)
{
    juce::StringArray lines;
    for (const auto& l : contentLines (text, '!'))
        if (l.isNotEmpty())
            lines.add (firstToken (l));
    if (lines.size() < 7)
    {
        error = "not a keyboard mapping: expected at least 7 values";
        return false;
    }
    KeyboardMap m;
    m.size = lines[0].getIntValue();
    m.firstNote = lines[1].getIntValue();
    m.lastNote = lines[2].getIntValue();
    m.middleNote = lines[3].getIntValue();
    m.referenceNote = lines[4].getIntValue();
    m.referenceFreq = lines[5].getDoubleValue();
    m.octaveDegree = lines[6].getIntValue();
    if (m.size < 0 || m.size > 1024 || m.referenceFreq <= 0.0 || ! std::isfinite (m.referenceFreq)
        || m.middleNote < 0 || m.middleNote > 127 || m.referenceNote < 0 || m.referenceNote > 127)
    {
        error = "keyboard mapping values out of range";
        return false;
    }
    for (int k = 0; k < m.size; ++k)
    {
        const int line = 7 + k;
        if (line >= lines.size() || lines[line].equalsIgnoreCase ("x"))
            m.map.push_back (-1);  // missing entries are unmapped (Scala's rule)
        else
            m.map.push_back (lines[line].getIntValue());
    }
    out = m;
    return true;
}

bool parseTun (const juce::String& text, std::array<double, kNumNotes>& freqs, juce::String& name, juce::String& error)
{
    double base = 8.1757989156437073;  // MIDI note 0
    std::array<double, kNumNotes> cents {};
    std::array<bool, kNumNotes> set {};
    juce::String section;
    bool any = false;
    for (auto line : contentLines (text, ';'))
    {
        line = line.upToFirstOccurrenceOf (";", false, false).trim();
        if (line.isEmpty())
            continue;
        if (line.startsWithChar ('['))
        {
            section = line.removeCharacters ("[]").trim().toLowerCase();
            continue;
        }
        const auto key = line.upToFirstOccurrenceOf ("=", false, false).trim().toLowerCase();
        auto value = line.fromFirstOccurrenceOf ("=", false, false).trim();
        if (section == "info" && key == "name")
            name = value.unquoted();
        if (section != "tuning" && section != "exact tuning")
            continue;
        if (key == "basefreq")
            base = value.getDoubleValue();
        else if (key.startsWith ("note"))
        {
            const int note = key.fromFirstOccurrenceOf ("note", false, false).trim().getIntValue();
            if (note >= 0 && note < kNumNotes)
            {
                cents[(size_t) note] = value.getDoubleValue();
                set[(size_t) note] = true;
                any = true;
            }
        }
    }
    if (! any || base <= 0.0 || ! std::isfinite (base))
    {
        error = "no [Tuning] notes found";
        return false;
    }
    for (int k = 0; k < kNumNotes; ++k)
        freqs[(size_t) k] = base * std::exp2 ((set[(size_t) k] ? cents[(size_t) k] : 100.0 * k) / 1200.0);
    return true;
}

PitchTable standardTable()
{
    PitchTable t {};
    for (int k = 0; k < kNumNotes; ++k)
        t[(size_t) k] = (float) k;
    return t;
}

PitchTable buildTable (const Scale& scale, const KeyboardMap& m)
{
    const auto n = (long long) scale.cents.size();
    const long long octaveDegree = m.octaveDegree > 0 ? m.octaveDegree : n;
    // Scale degree of a key; false if the key is unmapped.
    auto degreeOf = [&] (int key, long long& degree)
    {
        const long long k = key - m.middleNote;
        if (m.size == 0)
        {
            degree = k;
            return true;
        }
        long long octave = k / m.size, idx = k % m.size;
        if (idx < 0)
        {
            idx += m.size;
            --octave;
        }
        const int d = m.map[(size_t) idx];
        if (d < 0)
            return false;
        degree = octave * octaveDegree + d;
        return true;
    };

    long long refDegree = 0;
    if (! degreeOf (m.referenceNote, refDegree))
        refDegree = m.referenceNote - m.middleNote;
    const double refCents = degreeCents (scale, refDegree);

    PitchTable t {};
    for (int key = 0; key < kNumNotes; ++key)
    {
        long long degree = 0;
        if (key < m.firstNote || key > m.lastNote || ! degreeOf (key, degree))
        {
            t[(size_t) key] = std::numeric_limits<float>::quiet_NaN();
            continue;
        }
        const double hz = m.referenceFreq * std::exp2 ((degreeCents (scale, degree) - refCents) / 1200.0);
        t[(size_t) key] = pitchForFreq (hz);
    }
    return t;
}

bool tableFor (const TuningData& data, PitchTable& out, juce::String& error)
{
    out = standardTable();
    if (data.tun.isNotEmpty())
    {
        std::array<double, kNumNotes> f {};
        juce::String name;
        if (! parseTun (data.tun, f, name, error))
            return false;
        for (int k = 0; k < kNumNotes; ++k)
            out[(size_t) k] = pitchForFreq (f[(size_t) k]);
        return true;
    }
    if (data.scl.isEmpty())
        return true;
    Scale s;
    if (! parseScl (data.scl, s, error))
        return false;
    KeyboardMap m;
    if (data.kbm.isNotEmpty() && ! parseKbm (data.kbm, m, error))
        return false;
    out = buildTable (s, m);
    return true;
}

bool loadFile (const juce::File& file, TuningData& io, juce::String& error)
{
    const auto text = file.loadFileAsString();
    const auto ext = file.getFileExtension().toLowerCase();
    TuningData next = io;
    if (ext == ".kbm")
    {
        if (io.scl.isEmpty())
        {
            error = "load a .scl scale before a keyboard mapping";
            return false;
        }
        next.kbm = text;
        next.name = io.name.upToFirstOccurrenceOf (" (", false, false) + " (" + file.getFileNameWithoutExtension() + ")";
    }
    else if (ext == ".tun")
        next = { file.getFileNameWithoutExtension(), {}, {}, text };
    else
        next = { file.getFileNameWithoutExtension(), text, {}, {} };
    PitchTable t;
    if (! tableFor (next, t, error))
        return false;
    io = next;
    return true;
}

const std::vector<BuiltIn>& builtIns()
{
    static const std::vector<BuiltIn> list {
        { "Just Intonation", "! 5-limit just intonation on C\nJust Intonation\n12\n16/15\n9/8\n6/5\n5/4\n4/3\n45/32\n3/2\n8/5\n5/3\n9/5\n15/8\n2/1\n" },
        { "Pythagorean", "! Pythagorean tuning on C (pure fifths)\nPythagorean\n12\n256/243\n9/8\n32/27\n81/64\n4/3\n729/512\n3/2\n128/81\n27/16\n16/9\n243/128\n2/1\n" },
        { "Werckmeister III", "! Werckmeister III well temperament\nWerckmeister III\n12\n90.225\n192.18\n294.135\n390.225\n498.045\n588.27\n696.09\n792.18\n888.27\n996.09\n1092.18\n2/1\n" },
        { "19-EDO", "! 19 equal divisions of the octave\n19-EDO\n19\n63.158\n126.316\n189.474\n252.632\n315.789\n378.947\n442.105\n505.263\n568.421\n631.579\n694.737\n757.895\n821.053\n884.211\n947.368\n1010.526\n1073.684\n1136.842\n2/1\n" },
        { "24-EDO (quarter tones)", "! 24 equal divisions of the octave\n24-EDO\n24\n50.\n100.\n150.\n200.\n250.\n300.\n350.\n400.\n450.\n500.\n550.\n600.\n650.\n700.\n750.\n800.\n850.\n900.\n950.\n1000.\n1050.\n1100.\n1150.\n2/1\n" },
    };
    return list;
}

} // namespace autosynth::tuning
