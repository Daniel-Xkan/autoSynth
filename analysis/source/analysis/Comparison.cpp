#include "analysis/Comparison.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace autosynth::analysis
{

namespace
{
std::string num (double v, int decimals, bool sign = false)
{
    char buf[64];
    std::snprintf (buf, sizeof (buf), sign ? "%+.*f" : "%.*f", decimals, v);
    return buf;
}

int hintDecimals (const MeasurementDef& d) { return std::clamp (d.decimals, 0, 2); }
} // namespace

ComparisonResult compare (const SoundFeatures& patch, const SoundFeatures& reference)
{
    ComparisonResult result;
    for (const auto& def : measurementDefinitions())
    {
        Gap g;
        g.def = &def;
        g.patch = patch.*def.member;
        g.reference = reference.*def.member;
        const bool hasP = std::isfinite (g.patch), hasR = std::isfinite (g.reference);

        if (! hasP || ! hasR)
        {
            if (! hasP && ! hasR)
                g.hint = "not measurable in either";
            else if (def.member == &SoundFeatures::pitchHz)
            {
                g.hint = hasP ? "reference has no clear pitch, the patch does" : "reference is pitched, the patch has no clear pitch";
                g.significant = true;
                g.severity = 1.5;
            }
            else
                g.hint = hasP ? "not measurable in the reference" : "not measurable in the patch";
            result.gaps.push_back (std::move (g));
            continue;
        }

        g.diff = g.reference - g.patch;
        std::string detail;
        bool aboveFloor = true;
        switch (def.scale)
        {
            case CompareScale::Linear:
                g.scaled = g.diff;
            {
                const std::string unit (def.unit);
                const bool dimensionless = unit.find ("..") != std::string::npos;
                detail = num (g.diff, hintDecimals (def), true) + (dimensionless ? "" : " " + unit);
            }
                break;
            case CompareScale::Octaves:
                g.scaled = (g.patch > 0 && g.reference > 0) ? std::log2 (g.reference / g.patch) : 0.0;
                detail = num (g.scaled, 2, true) + " oct: " + num (g.reference, 0) + " vs " + num (g.patch, 0) + " Hz";
                break;
            case CompareScale::Ratio:
            {
                const double fl = std::max (def.absFloor, 1e-9);
                g.scaled = std::log2 (std::max (g.reference, fl) / std::max (g.patch, fl));
                aboveFloor = std::abs (g.diff) >= def.absFloor;
                detail = num (g.reference, def.decimals) + " vs " + num (g.patch, def.decimals)
                         + (std::string (def.unit) == "s" ? " s" : "");
                break;
            }
            case CompareScale::Cents:
                g.scaled = (g.patch > 0 && g.reference > 0) ? 1200.0 * std::log2 (g.reference / g.patch) : 0.0;
                detail = num (g.scaled / 100.0, 1, true) + " semitones";
                break;
        }
        g.severity = def.threshold > 0 ? std::abs (g.scaled) / def.threshold : 0.0;
        g.significant = g.severity >= 1.0 && aboveFloor;
        if (g.significant)
            g.hint = std::string (g.scaled > 0 ? def.moreText : def.lessText) + " (" + detail + ")";
        else
            g.hint = "close match";

        // A release that runs past the end of its clip is only a lower bound.
        if (def.member == &SoundFeatures::releaseSeconds && (patch.releaseTruncated || reference.releaseTruncated))
        {
            const bool lowerIsTruncated = g.diff > 0 ? patch.releaseTruncated : reference.releaseTruncated;
            if (patch.releaseTruncated && reference.releaseTruncated)
            {
                g.significant = false;
                g.hint = "both still sounding when their clips end; cannot compare";
            }
            else if (lowerIsTruncated || ! g.significant)
            {
                g.significant = false;
                g.hint = patch.releaseTruncated ? "patch still sounding when its clip ends (render a longer tail to compare)"
                                                : "reference still sounding when its clip ends; cannot compare";
            }
        }
        result.gaps.push_back (std::move (g));
    }

    std::vector<const Gap*> sig;
    for (const auto& g : result.gaps)
        if (g.significant)
            sig.push_back (&g);
    std::stable_sort (sig.begin(), sig.end(), [] (const Gap* a, const Gap* b) { return a->severity > b->severity; });
    for (const auto* g : sig)
        result.summary.push_back (g->hint);
    return result;
}

} // namespace autosynth::analysis
