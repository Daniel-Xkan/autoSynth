#pragma once

// User wavetables: imported from audio files (single-cycle waves or Serum-style
// multi-frame tables), stored in presets, and played by an oscillator whose
// wavetable is set to "User". Import and mip-map building allocate and take time,
// so they run on the message thread; the engine swaps a finished table in
// lock-free (see SynthEngine::setUserWavetable).

#include "dsp/Wavetable.h"

#include <juce_core/juce_core.h>

#include <memory>
#include <vector>

namespace autosynth
{

// The raw table: what presets store. Frames are kFrameSize samples, back to back.
struct WavetableData
{
    juce::String name;
    int numFrames = 0;
    std::vector<float> samples;  // numFrames * TableView::kFrameSize

    bool isValid() const noexcept
    {
        return numFrames > 0 && samples.size() == (size_t) numFrames * (size_t) TableView::kFrameSize;
    }
    bool operator== (const WavetableData& o) const { return name == o.name && numFrames == o.numFrames && samples == o.samples; }
};

class UserWavetable
{
public:
    static constexpr int kMaxFrames = 256;
    static constexpr int kNumLevels = WavetableBank::kNumLevels;

    // Builds the band-limited mip levels. Returns nullptr if `data` is not valid.
    static std::unique_ptr<UserWavetable> create (WavetableData data);

    const WavetableData& source() const noexcept { return src; }
    TableView view() const noexcept { return { mips.data(), src.numFrames }; }

private:
    UserWavetable() = default;
    WavetableData src;
    std::vector<float> mips;  // [level][frame][kStride]
};

namespace wavetable_import
{
    struct Result
    {
        bool ok = false;
        juce::String error;
        WavetableData data;
        int sourceFrameSize = 0;  // frame length found in the file (before resampling to 2048)
    };

    // Reads an audio file (WAV, AIFF, FLAC...). Frame size, in order of preference: a Serum
    // 'clm ' chunk, `frameSizeHint` (> 0), 2048 when the length is a multiple of 2048, the whole
    // file as one single-cycle frame when it is at most 8192 samples, else 2048 (tail dropped).
    // Channels are mixed to mono; every frame is resampled to 2048 samples, DC is removed and
    // the table is normalised to a peak of 1. Tables with more than 256 frames are thinned out.
    Result fromFile (const juce::File& file, int frameSizeHint = 0);
    Result fromMemory (const void* data, size_t size, const juce::String& name, int frameSizeHint = 0);
    // Same rules, from mono samples already in memory (`frameSize` 0 = automatic).
    Result fromSamples (const float* mono, int length, int frameSize, const juce::String& name);

    // Frame size from a WAV file's Serum-style 'clm ' chunk ("<!>2048 ..."), or 0 if absent.
    int readClmFrameSize (const void* data, size_t size);

    // Preset encoding: little-endian float32 samples as base64.
    juce::String encodeSamples (const std::vector<float>& samples);
    bool decodeSamples (const juce::String& base64, std::vector<float>& out);
} // namespace wavetable_import

} // namespace autosynth
