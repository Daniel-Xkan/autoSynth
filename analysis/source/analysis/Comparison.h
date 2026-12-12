#pragma once

// Gaps between the current patch and a reference sound, measurement by measurement.

#include "analysis/SoundFeatures.h"

#include <string>
#include <vector>

namespace autosynth::analysis
{

struct Gap
{
    const MeasurementDef* def = nullptr;
    double patch = SoundFeatures::na;
    double reference = SoundFeatures::na;
    double diff = SoundFeatures::na;    // reference - patch, in the measurement's unit
    double scaled = SoundFeatures::na;  // the same gap in the compare scale (octaves, cents, log2 ratio ...)
    double severity = 0.0;              // |scaled| / threshold; >= 1 means noticeable
    bool significant = false;
    std::string hint;                   // e.g. "reference is brighter (+0.8 oct)", or "close match"
};

struct ComparisonResult
{
    std::vector<Gap> gaps;              // one per measurement, in definition order
    std::vector<std::string> summary;   // hints of the significant gaps, biggest first
};

ComparisonResult compare (const SoundFeatures& patch, const SoundFeatures& reference);

} // namespace autosynth::analysis
