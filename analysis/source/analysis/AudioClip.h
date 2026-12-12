#pragma once

// A stereo clip held in memory, plus WAV/AIFF read and write.
// Everything in the analysis library works on AudioClip and is safe to call from any
// thread except the audio thread (it allocates).

#include <juce_core/juce_core.h>

#include <vector>

namespace autosynth::analysis
{

struct AudioClip
{
    double sampleRate = 48000.0;
    std::vector<float> left, right;  // always the same length; mono sources are duplicated

    int numSamples() const noexcept { return (int) left.size(); }
    double durationSeconds() const noexcept { return sampleRate > 0.0 ? (double) left.size() / sampleRate : 0.0; }

    static AudioClip fromMono (std::vector<float> mono, double sampleRate);
    static AudioClip fromStereo (std::vector<float> l, std::vector<float> r, double sampleRate);
};

// Reads any format JUCE's basic format manager understands (WAV, AIFF, FLAC ...).
// Mono files are duplicated to both channels; channels beyond two are ignored.
// Returns false and fills `error` on failure.
bool readAudioFile (const juce::File& file, AudioClip& out, juce::String& error);

// Writes a 24-bit stereo WAV. Returns false and fills `error` on failure.
bool writeWav (const juce::File& file, const AudioClip& clip, juce::String& error);

} // namespace autosynth::analysis
