#include "dsp/UserWavetable.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

#include <cmath>
#include <cstring>

namespace autosynth
{
namespace
{
constexpr int N = TableView::kFrameSize;
constexpr int kFftOrder = 11;  // 2048
constexpr int kMaxSingleCycle = 8192;
constexpr int kMaxFileSamples = 1 << 22;  // ~4M samples (Serum tables are at most 256 * 2048 = 512k)

bool isPowerOfTwo (int x) { return x > 0 && (x & (x - 1)) == 0; }

int log2Int (int x)
{
    int o = 0;
    while ((1 << o) < x)
        ++o;
    return o;
}

// Resamples one cycle of `m` samples to N samples (cyclic).
void resampleCycle (const float* in, int m, float* out)
{
    if (m == N)
    {
        std::copy (in, in + N, out);
        return;
    }
    if (isPowerOfTwo (m) && m >= 2)
    {
        // Band-limited: move the spectrum into a 2048-point frame (dropping bins above the
        // smaller Nyquist), then inverse transform.
        juce::dsp::FFT fwd (log2Int (m)), inv (kFftOrder);
        std::vector<float> a ((size_t) m * 2, 0.0f), b ((size_t) N * 2, 0.0f);
        std::copy (in, in + m, a.begin());
        fwd.performRealOnlyForwardTransform (a.data());
        const int bins = std::min (m, N) / 2;  // copy bins 0 .. bins-1 (skip the shared Nyquist bin)
        const float scale = (float) N / (float) m;
        for (int k = 0; k < bins; ++k)
        {
            b[(size_t) (2 * k)] = a[(size_t) (2 * k)] * scale;
            b[(size_t) (2 * k + 1)] = a[(size_t) (2 * k + 1)] * scale;
        }
        inv.performRealOnlyInverseTransform (b.data());
        std::copy (b.begin(), b.begin() + N, out);
        return;
    }
    // Any other length: cyclic cubic (Catmull-Rom) interpolation.
    for (int i = 0; i < N; ++i)
    {
        const double pos = (double) i * m / N;
        const int i1 = (int) pos;
        const float t = (float) (pos - i1);
        auto at = [&] (int k) { return in[((k % m) + m) % m]; };
        const float y0 = at (i1 - 1), y1 = at (i1), y2 = at (i1 + 1), y3 = at (i1 + 2);
        out[i] = y1 + 0.5f * t * (y2 - y0 + t * (2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3 + t * (3.0f * (y1 - y2) + y3 - y0)));
    }
}
} // namespace

//==============================================================================
std::unique_ptr<UserWavetable> UserWavetable::create (WavetableData data)
{
    if (! data.isValid() || data.numFrames > kMaxFrames)
        return nullptr;
    for (auto& s : data.samples)
        if (! std::isfinite (s))
            s = 0.0f;

    std::unique_ptr<UserWavetable> t (new UserWavetable());
    t->src = std::move (data);
    const int frames = t->src.numFrames;
    t->mips.assign ((size_t) kNumLevels * (size_t) frames * TableView::kStride, 0.0f);

    juce::dsp::FFT fft (kFftOrder);
    std::vector<float> spectrum ((size_t) N * 2), work ((size_t) N * 2);
    const auto v = t->view();
    for (int fr = 0; fr < frames; ++fr)
    {
        std::fill (spectrum.begin(), spectrum.end(), 0.0f);
        const float* in = t->src.samples.data() + (size_t) fr * N;
        std::copy (in, in + N, spectrum.begin());
        fft.performRealOnlyForwardTransform (spectrum.data());
        spectrum[0] = spectrum[1] = 0.0f;  // remove DC

        for (int level = 0; level < kNumLevels; ++level)
        {
            const int maxHarmonic = 1024 >> level;
            work = spectrum;
            for (int k = maxHarmonic + 1; k <= N / 2; ++k)
                work[(size_t) (2 * k)] = work[(size_t) (2 * k + 1)] = 0.0f;
            fft.performRealOnlyInverseTransform (work.data());
            auto* dst = const_cast<float*> (v.frame (level, fr));
            std::copy (work.begin(), work.begin() + N, dst);
            dst[N] = dst[0];
        }
    }
    return t;
}

//==============================================================================
namespace wavetable_import
{

int readClmFrameSize (const void* data, size_t size)
{
    const auto* d = static_cast<const uint8_t*> (data);
    if (size < 12 || std::memcmp (d, "RIFF", 4) != 0 || std::memcmp (d + 8, "WAVE", 4) != 0)
        return 0;
    size_t pos = 12;
    while (pos + 8 <= size)
    {
        const uint32_t len = (uint32_t) d[pos + 4] | ((uint32_t) d[pos + 5] << 8) | ((uint32_t) d[pos + 6] << 16)
                           | ((uint32_t) d[pos + 7] << 24);
        const size_t body = pos + 8;
        if (std::memcmp (d + pos, "clm ", 4) == 0)
        {
            const size_t end = std::min (size, body + (size_t) len);
            const juce::String text (juce::CharPointer_UTF8 (reinterpret_cast<const char*> (d + body)),
                                     juce::CharPointer_UTF8 (reinterpret_cast<const char*> (d + end)));
            const int marker = text.indexOf ("<!>");
            if (marker < 0)
                return 0;
            const int value = text.substring (marker + 3).initialSectionContainingOnly ("0123456789").getIntValue();
            return value > 0 ? value : 0;
        }
        pos = body + (size_t) len + (len & 1u);  // chunks are word-aligned
    }
    return 0;
}

Result fromSamples (const float* mono, int length, int frameSize, const juce::String& name)
{
    Result r;
    if (mono == nullptr || length < 2)
    {
        r.error = "the file contains no audio";
        return r;
    }
    if (frameSize <= 0)
    {
        if (length % N == 0)
            frameSize = N;
        else if (length <= kMaxSingleCycle)
            frameSize = length;
        else
            frameSize = N;
    }
    if (frameSize < 2 || frameSize > length)
    {
        r.error = "frame size " + juce::String (frameSize) + " does not fit the file's " + juce::String (length) + " samples";
        return r;
    }

    const int available = length / frameSize;
    const int frames = std::min (available, UserWavetable::kMaxFrames);
    r.sourceFrameSize = frameSize;
    r.data.name = name;
    r.data.numFrames = frames;
    r.data.samples.assign ((size_t) frames * N, 0.0f);

    for (int f = 0; f < frames; ++f)
    {
        // More than 256 frames: keep 256 spread evenly over the table.
        const int srcFrame = available == frames ? f
                                                 : (int) std::lround ((double) f * (available - 1) / (double) (frames - 1));
        float* out = r.data.samples.data() + (size_t) f * N;
        resampleCycle (mono + (size_t) srcFrame * (size_t) frameSize, frameSize, out);
        double mean = 0.0;
        for (int i = 0; i < N; ++i)
            mean += out[i];
        mean /= N;
        for (int i = 0; i < N; ++i)
            out[i] -= (float) mean;
    }

    float peak = 0.0f;
    for (float s : r.data.samples)
        if (std::isfinite (s))
            peak = std::max (peak, std::abs (s));
    if (peak < 1.0e-6f)
    {
        r.error = "the wavetable is silent";
        return r;
    }
    for (auto& s : r.data.samples)
        s = std::isfinite (s) ? s / peak : 0.0f;

    r.ok = true;
    return r;
}

Result fromMemory (const void* data, size_t size, const juce::String& name, int frameSizeHint)
{
    Result r;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (
        formats.createReaderFor (std::make_unique<juce::MemoryInputStream> (data, size, false)));
    if (reader == nullptr)
    {
        r.error = "not a readable audio file";
        return r;
    }
    if (reader->lengthInSamples <= 0 || reader->lengthInSamples > kMaxFileSamples || reader->numChannels == 0)
    {
        r.error = "unsupported length (" + juce::String (reader->lengthInSamples) + " samples)";
        return r;
    }

    const int length = (int) reader->lengthInSamples;
    const int channels = (int) reader->numChannels;
    juce::AudioBuffer<float> buffer (channels, length);
    if (! reader->read (&buffer, 0, length, 0, true, true))
    {
        r.error = "could not read the audio data";
        return r;
    }
    std::vector<float> mono ((size_t) length, 0.0f);
    for (int c = 0; c < channels; ++c)
    {
        const float* d = buffer.getReadPointer (c);
        for (int i = 0; i < length; ++i)
            mono[(size_t) i] += d[i] / (float) channels;
    }

    int frameSize = readClmFrameSize (data, size);
    if (frameSize <= 0)
        frameSize = frameSizeHint;
    return fromSamples (mono.data(), length, frameSize, name);
}

Result fromFile (const juce::File& file, int frameSizeHint)
{
    juce::MemoryBlock bytes;
    if (! file.existsAsFile() || ! file.loadFileAsData (bytes))
    {
        Result r;
        r.error = "could not read " + file.getFullPathName();
        return r;
    }
    return fromMemory (bytes.getData(), bytes.getSize(), file.getFileNameWithoutExtension(), frameSizeHint);
}

juce::String encodeSamples (const std::vector<float>& samples)
{
    juce::MemoryBlock block (samples.size() * 4);
    auto* d = static_cast<uint8_t*> (block.getData());
    for (size_t i = 0; i < samples.size(); ++i)
    {
        uint32_t bits;
        std::memcpy (&bits, &samples[i], 4);
        for (int b = 0; b < 4; ++b)
            d[i * 4 + (size_t) b] = (uint8_t) (bits >> (8 * b));
    }
    return juce::Base64::toBase64 (block.getData(), block.getSize());
}

bool decodeSamples (const juce::String& base64, std::vector<float>& out)
{
    juce::MemoryOutputStream stream;
    if (! juce::Base64::convertFromBase64 (stream, base64))
        return false;
    const auto size = stream.getDataSize();
    if (size % 4 != 0)
        return false;
    const auto* d = static_cast<const uint8_t*> (stream.getData());
    out.resize (size / 4);
    for (size_t i = 0; i < out.size(); ++i)
    {
        const uint32_t bits = juce::ByteOrder::littleEndianInt (d + i * 4);
        std::memcpy (&out[i], &bits, 4);
    }
    return true;
}

} // namespace wavetable_import
} // namespace autosynth
