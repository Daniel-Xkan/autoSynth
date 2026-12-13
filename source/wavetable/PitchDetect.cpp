// The wavetable editor's pitch detection reuses the analysis library's YIN tracker. This file is
// built into AutoSynthAiListen (which links the analysis library), like the AI's listening.

#include "analysis/AudioClip.h"
#include "analysis/SoundFeatures.h"
#include "wavetable/AudioSlicer.h"

#include <cmath>

namespace autosynth::wt
{

double detectPitchHz (const float* mono, int length, double sampleRate)
{
    if (mono == nullptr || length < 64 || sampleRate <= 0.0)
        return 0.0;
    // At most 4 s around the middle of the region is plenty for a median pitch.
    const int maxLen = (int) (4.0 * sampleRate);
    const int offset = length > maxLen ? (length - maxLen) / 2 : 0;
    const int n = std::min (length, maxLen);
    std::vector<float> region (mono + offset, mono + offset + n);
    analysis::AnalysisOptions options;
    options.minPitchHz = 20.0;
    options.maxPitchHz = 4000.0;
    const auto features = analysis::analyse (analysis::AudioClip::fromMono (std::move (region), sampleRate), options);
    return std::isfinite (features.pitchHz) && features.pitchHz > 0.0 ? features.pitchHz : 0.0;
}

} // namespace autosynth::wt
