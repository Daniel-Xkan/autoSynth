#include "ai/listen/AnalysisListener.h"

#include "analysis/AudioClip.h"
#include "analysis/Comparison.h"
#include "analysis/OfflineRender.h"

#include <algorithm>
#include <cmath>

namespace autosynth::ai
{

namespace
{
using namespace autosynth::analysis;

juce::String number (double v, int decimals)
{
    // juce::String (double, 0) means "full precision", so whole numbers go through int64.
    const double scale = std::pow (10.0, std::max (0, decimals));
    const double r = std::round (v * scale) / scale;
    if (decimals <= 0)
        return juce::String ((juce::int64) r);
    auto t = juce::String (r, decimals);
    if (t.containsChar ('.'))
        t = t.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    return t == "-0" ? juce::String ("0") : t;
}

// "1830 Hz", "0.42 (0..1)", "-14.2 LUFS"
juce::String withUnit (const MeasurementDef& def, double v)
{
    const juce::String unit (def.unit);
    return number (v, def.decimals) + (unit.contains ("..") ? " (" + unit + ")" : " " + unit);
}

juce::String noteName (int midi)
{
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return juce::String (names[((midi % 12) + 12) % 12]) + juce::String (midi / 12 - 1);
}

double cappedSeverity (const Gap& g) { return std::min (5.0, std::max (0.0, g.severity)); }
} // namespace

juce::var compactFeatures (const SoundFeatures& f)
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("summary", juce::String (f.summary()));
    if (f.silent)
    {
        root->setProperty ("silent", true);
        return juce::var (root);
    }
    auto* m = new juce::DynamicObject();
    juce::Array<juce::var> missing;
    for (const auto& def : measurementDefinitions())
    {
        const double v = f.*def.member;
        if (! std::isfinite (v))
        {
            missing.add (juce::String (def.id));
            continue;
        }
        auto text = withUnit (def, v);
        if (def.member == &SoundFeatures::pitchHz)
            text << " (" << juce::String (f.pitchNoteName()) << ")";
        if (def.member == &SoundFeatures::releaseSeconds && f.releaseTruncated)
            text << " (at least; still sounding when the clip ends)";
        m->setProperty (def.id, text + " - " + juce::String (def.label));
    }
    root->setProperty ("measurements", juce::var (m));
    if (! missing.isEmpty())
        root->setProperty ("not_measurable", missing);
    return juce::var (root);
}

Hearing AnalysisListener::listen (const std::vector<float>& patch, const ListenNote& note, const juce::String& what,
                                  CancellationToken& cancel)
{
    Hearing h;
    if (cancel.isCancelled())
    {
        h.error = "cancelled";
        return h;
    }
    auto settings = RenderSettings::singleNote (juce::jlimit (0, 127, note.note), juce::jlimit (1, 127, note.velocity),
                                                juce::jlimit (0.05, 8.0, note.holdSeconds), juce::jlimit (0.0, 8.0, note.tailSeconds));
    settings.tuning = tuningData;
    settings.lfoShapes = lfoShapes;
    const auto clip = renderValues (patch, wavetables, settings);
    if (cancel.isCancelled())
    {
        h.error = "cancelled";
        return h;
    }
    const auto features = analyse (clip);

    h.ok = true;
    h.summary = features.summary();

    auto* values = new juce::DynamicObject();
    for (const auto& def : measurementDefinitions())
        if (const double v = features.*def.member; std::isfinite (v))
            values->setProperty (def.id, std::round (v * std::pow (10.0, def.decimals)) / std::pow (10.0, def.decimals));
    h.measurements = juce::var (values);

    auto model = compactFeatures (features);
    auto* obj = model.getDynamicObject();
    // Put what was rendered first, for readability.
    auto* ordered = new juce::DynamicObject();
    ordered->setProperty ("rendered", what);
    ordered->setProperty ("test_note", noteName (settings.notes[0].note) + ", velocity " + juce::String (settings.notes[0].velocity)
                                           + ", held " + number (settings.notes[0].length, 2) + " s + " + number (settings.tailSeconds, 2) + " s tail");
    for (const auto& kv : obj->getProperties())
        ordered->setProperty (kv.name, kv.value);

    if (reference.has_value())
    {
        const auto cmp = compare (features, *reference);
        auto* gaps = new juce::DynamicObject();
        juce::Array<juce::var> significant;
        juce::Array<juce::var> close;
        double severitySum = 0.0;
        int counted = 0, sig = 0;
        for (const auto& g : cmp.gaps)
        {
            const bool both = std::isfinite (g.patch) && std::isfinite (g.reference);
            if (both || g.significant)
            {
                severitySum += cappedSeverity (g);
                ++counted;
            }
            if (g.significant)
                ++sig;

            auto* e = new juce::DynamicObject();
            if (both)
                e->setProperty ("diff", std::round (g.diff * std::pow (10.0, g.def->decimals)) / std::pow (10.0, g.def->decimals));
            e->setProperty ("unit", g.def->unit);
            e->setProperty ("significant", g.significant);
            e->setProperty ("hint", juce::String (g.hint));
            gaps->setProperty (g.def->id, juce::var (e));

            if (g.significant)
            {
                juce::String line;
                line << g.def->id << ": " << juce::String (g.hint);
                if (both && ! line.contains (" vs "))
                    line << "; patch " << withUnit (*g.def, g.patch) << ", reference " << withUnit (*g.def, g.reference);
                significant.add (line);
            }
            else if (both)
                close.add (juce::String (g.def->id));
        }
        for (const auto& s : cmp.summary)
            h.gapHints.add (juce::String (s));
        h.gaps = juce::var (gaps);
        h.significantGaps = sig;
        h.gapScore = counted > 0 ? severitySum / counted : 0.0;

        // Biggest gaps first, as the comparison orders its summary.
        std::stable_sort (significant.begin(), significant.end(), [&] (const juce::var& a, const juce::var& b)
        {
            auto severityOf = [&] (const juce::var& line)
            {
                const auto id = line.toString().upToFirstOccurrenceOf (":", false, false);
                for (const auto& g : cmp.gaps)
                    if (id == g.def->id)
                        return g.severity;
                return 0.0;
            };
            return severityOf (a) > severityOf (b);
        });

        auto* ref = new juce::DynamicObject();
        ref->setProperty ("clip", refName);
        ref->setProperty ("diff_is", "reference minus patch");
        ref->setProperty ("gap_score", std::round (h.gapScore * 100.0) / 100.0);
        ref->setProperty ("gap_score_is", "mean gap size over all measurements; 1 = just noticeable, 0 = identical");
        ref->setProperty ("significant_gaps", significant.isEmpty() ? juce::var (juce::Array<juce::var> { "none: close match on every measurement" })
                                                                     : juce::var (significant));
        ref->setProperty ("close_match", close);
        ordered->setProperty ("reference_gaps", juce::var (ref));
    }
    h.forModel = juce::var (ordered);
    return h;
}

bool AnalysisListener::setReferenceFeatures (const SoundFeatures& features, const juce::String& name, juce::String& error)
{
    if (features.silent)
    {
        error = "the reference clip is silent";
        return false;
    }
    reference = features;
    refName = name;
    auto v = compactFeatures (features);
    v.getDynamicObject()->setProperty ("clip", name);
    refForModel = v;
    return true;
}

bool AnalysisListener::setReferenceAudio (const juce::File& file, juce::String& error)
{
    AudioClip clip;
    if (! readAudioFile (file, clip, error))
        return false;
    if (clip.numSamples() == 0)
    {
        error = "the reference clip is empty: " + file.getFullPathName();
        return false;
    }
    return setReferenceFeatures (analyse (clip), file.getFileName(), error);
}

void AnalysisListener::clearReferenceAudio()
{
    reference.reset();
    refName = {};
    refForModel = juce::var();
}

} // namespace autosynth::ai
