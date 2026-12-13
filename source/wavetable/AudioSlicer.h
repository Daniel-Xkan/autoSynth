#pragma once

// "From audio": turns any audio file into wavetable frames. A region (start..end) of the file is
// cut into N slices, evenly spaced; each slice becomes one 2048-sample frame:
//  - Fixed size: each slice is 2048 samples of the file, copied as they are.
//  - Pitch-detected: the region's fundamental is found with YIN (the analysis library's pitch
//    tracker); each slice is one cycle of that period, started at an upward zero crossing and
//    resampled (cubic) to 2048 samples, so every frame is a single cycle that loops.
// Optional clean-up: normalize each frame; remove DC and fix the loop seam.
// Message thread (allocates).

#include "wavetable/FrameDsp.h"

#include <juce_core/juce_core.h>

namespace autosynth::wt
{

struct AudioSource
{
    juce::String name;          // file name with extension
    double sampleRate = 48000.0;
    int channels = 1;
    std::vector<float> mono;    // channels mixed down

    int length() const noexcept { return (int) mono.size(); }
    double seconds() const noexcept { return sampleRate > 0.0 ? (double) mono.size() / sampleRate : 0.0; }
    // "2.40 s, 48 kHz, mono"
    juce::String describe() const;
};

// Reads WAV, AIFF, FLAC, Ogg (and on macOS the CoreAudio formats). Up to 10 minutes.
bool loadAudioFile (const juce::File& file, AudioSource& out, juce::String& error);

enum class Slicing
{
    PitchDetected,
    FixedSize
};

struct SliceSettings
{
    int start = 0, end = 0;      // region in samples (end exclusive)
    Slicing slicing = Slicing::PitchDetected;
    double periodSamples = 0.0;  // pitch-detected: one cycle (from detectPeriod); <= 0 falls back to fixed size
    int numFrames = 64;          // 1..256
    bool normalizeEach = true;
    bool fixSeam = true;         // remove DC and fix the loop seam
};

// YIN fundamental of mono samples (Hz), or 0 when there is no clear pitch. Implemented with the
// analysis library (linked into the plugin through the AI's listening module).
double detectPitchHz (const float* mono, int length, double sampleRate);
// Period in samples of the region's fundamental, or 0.
double detectPeriod (const AudioSource& src, int start, int end);
// "C3", "A4" (C4 = MIDI 60, A4 = 440 Hz).
juce::String noteName (double hz);

// Where each slice starts (samples), and how long a slice is.
std::vector<double> sliceStarts (const AudioSource& src, const SliceSettings& s);
double sliceLength (const SliceSettings& s);

std::vector<Frame> sliceToFrames (const AudioSource& src, const SliceSettings& s);

} // namespace autosynth::wt
