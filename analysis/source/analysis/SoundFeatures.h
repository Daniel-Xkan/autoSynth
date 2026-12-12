#pragma once

// Perceptual measurements of a clip: brightness, envelope, loudness, stereo image,
// noisiness, pitch and movement. All values are plain doubles; NaN means "not available"
// (e.g. pitch of an unpitched sound). See measurementDefinitions() for units and labels.

#include "analysis/AudioClip.h"

#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace autosynth::analysis
{

struct SoundFeatures
{
    static constexpr double na = std::numeric_limits<double>::quiet_NaN();

    bool silent = true;
    double duration = 0.0;          // s, whole clip

    // Loudness
    double loudnessLufs = na;       // integrated loudness, ITU-R BS.1770-4 (K-weighted, gated), LUFS
    double rmsDb = na;              // RMS of the audible part, dBFS (louder channel)
    double peakDb = na;             // sample peak, dBFS

    // Brightness
    double centroidHz = na;         // spectral centroid (magnitude-weighted), Hz
    double rolloffHz = na;          // frequency below which 85% of the energy lies, Hz

    // Noisiness
    double flatness = na;           // spectral flatness 0 (pure tones) .. ~0.56 (white noise)

    // Envelope
    double attackSeconds = na;      // 10% -> 90% of peak level
    double releaseSeconds = na;     // last moment within 12 dB of peak -> 52 dB below peak
    bool releaseTruncated = false;  // the clip ended before the sound died away (value is a minimum)

    // Stereo
    double width = na;              // side energy / (mid + side energy): 0 mono, 0.5 uncorrelated or one-sided, 1 out of phase
    double correlation = na;        // L/R correlation, -1..1 (0 if one side is silent)
    double balance = na;            // -1 all left .. +1 all right

    // Pitch
    double pitchHz = na;            // median fundamental over pitched frames
    double pitchClarity = na;       // fraction of audible frames with a clear pitch, 0..1
    double pitchMovementCents = na; // standard deviation of pitch around its median
    double pitchRangeCents = na;    // 5th..95th percentile pitch range

    // Movement over time
    double ampMovementDb = na;          // std dev of the (detrended) level while sounding, dB
    double brightnessMovementOct = na;  // std dev of the spectral centroid over time, octaves
    double spectralFlux = na;           // mean frame-to-frame spectral change, 0 static .. 1

    std::string pitchNoteName() const;  // e.g. "A4 +3c", empty if no pitch
    std::string summary() const;        // short plain-English description, e.g. "bright, fast attack, ..."
};

enum class CompareScale
{
    Linear,       // difference in the measurement's unit
    Octaves,      // frequency: compare log2 ratio
    Ratio,        // times and small positive quantities: compare log2 ratio, with an absolute floor
    Cents         // pitch in Hz, compared in cents
};

struct MeasurementDef
{
    const char* id;          // JSON key
    const char* unit;
    const char* label;       // short plain-English meaning
    double SoundFeatures::* member;
    int decimals;            // rounding used in JSON
    CompareScale scale;
    double threshold;        // smallest gap worth mentioning (in the compare scale)
    double absFloor;         // Ratio scale only: gaps smaller than this (in `unit`) are ignored
    const char* moreText;    // hint when the reference is higher, e.g. "reference is brighter"
    const char* lessText;    // hint when the reference is lower
};

// Every numeric measurement, in output order.
const std::vector<MeasurementDef>& measurementDefinitions();

struct AnalysisOptions
{
    // Analysis frame length in seconds (rounded up to a power of two in samples).
    double frameSeconds = 0.04;
    // Frames quieter than this (dB below the loudest frame) are ignored for spectral stats.
    double activeRangeDb = 50.0;
    // Pitch detection range.
    double minPitchHz = 30.0;
    double maxPitchHz = 4000.0;
};

SoundFeatures analyse (const AudioClip& clip, const AnalysisOptions& options = {});

} // namespace autosynth::analysis
