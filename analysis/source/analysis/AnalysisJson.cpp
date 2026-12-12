#include "analysis/AnalysisJson.h"

#include <cmath>

namespace autosynth::analysis
{

namespace
{
juce::var rounded (double v, int decimals)
{
    if (! std::isfinite (v))
        return {};
    const double scale = std::pow (10.0, decimals);
    const double r = std::round (v * scale) / scale;
    return r == 0.0 ? juce::var (0.0) : juce::var (r);  // no "-0"
}

juce::DynamicObject::Ptr obj() { return new juce::DynamicObject(); }
} // namespace

juce::var describePresetRender (const juce::String& presetName, const RenderSettings& settings)
{
    auto o = obj();
    o->setProperty ("kind", "preset render");
    o->setProperty ("preset", presetName);
    juce::Array<juce::var> notes;
    for (const auto& n : settings.notes)
    {
        auto e = obj();
        e->setProperty ("note", n.note);
        e->setProperty ("velocity", n.velocity);
        e->setProperty ("start_s", rounded (n.start, 3));
        e->setProperty ("length_s", rounded (n.length, 3));
        notes.add (juce::var (e.get()));
    }
    o->setProperty ("notes", notes);
    o->setProperty ("tail_s", rounded (settings.tailSeconds, 3));
    o->setProperty ("sample_rate", settings.sampleRate);
    return juce::var (o.get());
}

juce::var describeFile (const juce::File& file, const AudioClip& clip)
{
    auto o = obj();
    o->setProperty ("kind", "audio file");
    o->setProperty ("file", file.getFileName());
    o->setProperty ("sample_rate", clip.sampleRate);
    return juce::var (o.get());
}

juce::var analysisToVar (const SoundFeatures& f, const juce::var& source)
{
    auto root = obj();
    root->setProperty ("format", "autosynth-analysis");
    root->setProperty ("version", 1);
    if (! source.isVoid())
        root->setProperty ("source", source);
    root->setProperty ("duration_s", rounded (f.duration, 3));
    root->setProperty ("silent", f.silent);
    root->setProperty ("summary", juce::String (f.summary()));

    auto m = obj();
    for (const auto& def : measurementDefinitions())
    {
        auto e = obj();
        e->setProperty ("value", rounded (f.*def.member, def.decimals));
        e->setProperty ("unit", def.unit);
        e->setProperty ("label", def.label);
        if (def.member == &SoundFeatures::pitchHz && std::isfinite (f.pitchHz))
            e->setProperty ("note", juce::String (f.pitchNoteName()));
        if (def.member == &SoundFeatures::releaseSeconds && f.releaseTruncated)
            e->setProperty ("note", "still sounding when the clip ends; the real release is at least this long");
        m->setProperty (def.id, juce::var (e.get()));
    }
    root->setProperty ("measurements", juce::var (m.get()));
    return juce::var (root.get());
}

juce::var comparisonToVar (const ComparisonResult& result, const juce::var& patchSource, const juce::var& referenceSource)
{
    auto root = obj();
    root->setProperty ("format", "autosynth-comparison");
    root->setProperty ("version", 1);
    if (! patchSource.isVoid())
        root->setProperty ("patch", patchSource);
    if (! referenceSource.isVoid())
        root->setProperty ("reference", referenceSource);
    root->setProperty ("diff_is", "reference minus patch");
    juce::Array<juce::var> summary;
    for (const auto& s : result.summary)
        summary.add (juce::String (s));
    if (summary.isEmpty())
        summary.add ("close match on every measurement");
    root->setProperty ("summary", summary);

    auto gaps = obj();
    for (const auto& g : result.gaps)
    {
        auto e = obj();
        const int dec = g.def->decimals;
        e->setProperty ("patch", rounded (g.patch, dec));
        e->setProperty ("reference", rounded (g.reference, dec));
        e->setProperty ("diff", rounded (g.diff, dec));
        e->setProperty ("unit", g.def->unit);
        if (g.def->scale == CompareScale::Octaves)
            e->setProperty ("diff_oct", rounded (g.scaled, 2));
        if (g.def->scale == CompareScale::Cents)
            e->setProperty ("diff_cents", rounded (g.scaled, 0));
        e->setProperty ("significant", g.significant);
        e->setProperty ("hint", juce::String (g.hint));
        gaps->setProperty (g.def->id, juce::var (e.get()));
    }
    root->setProperty ("gaps", juce::var (gaps.get()));
    return juce::var (root.get());
}

juce::String toJsonString (const juce::var& v, bool compact)
{
    return juce::JSON::toString (v, juce::JSON::FormatOptions{}
                                        .withSpacing (compact ? juce::JSON::Spacing::none : juce::JSON::Spacing::multiLine)
                                        .withMaxDecimalPlaces (6))
           + "\n";
}

} // namespace autosynth::analysis
