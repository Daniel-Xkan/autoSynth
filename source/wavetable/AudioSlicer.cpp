#include "wavetable/AudioSlicer.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>

namespace autosynth::wt
{

juce::String AudioSource::describe() const
{
    const double khz = sampleRate / 1000.0;
    const auto rate = std::abs (khz - std::round (khz)) < 0.05 ? juce::String ((int) std::round (khz)) : juce::String (khz, 1);
    const juce::String ch = channels == 1 ? "mono" : (channels == 2 ? "stereo" : juce::String (channels) + " channels");
    return juce::String (seconds(), 2) + " s, " + rate + " kHz, " + ch;
}

bool loadAudioFile (const juce::File& file, AudioSource& out, juce::String& error)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
    {
        error = "not a readable audio file";
        return false;
    }
    const auto maxLength = (juce::int64) (reader->sampleRate * 600.0);
    if (reader->lengthInSamples <= 1 || reader->numChannels == 0 || reader->sampleRate <= 0.0)
    {
        error = "the file contains no audio";
        return false;
    }
    if (reader->lengthInSamples > maxLength)
    {
        error = "the file is longer than 10 minutes";
        return false;
    }
    const int length = (int) reader->lengthInSamples;
    const int channels = (int) reader->numChannels;
    juce::AudioBuffer<float> buffer (channels, length);
    if (! reader->read (&buffer, 0, length, 0, true, true))
    {
        error = "could not read the audio data";
        return false;
    }
    out.name = file.getFileName();
    out.sampleRate = reader->sampleRate;
    out.channels = channels;
    out.mono.assign ((size_t) length, 0.0f);
    for (int c = 0; c < channels; ++c)
    {
        const float* d = buffer.getReadPointer (c);
        for (int i = 0; i < length; ++i)
            out.mono[(size_t) i] += d[i] / (float) channels;
    }
    return true;
}

juce::String noteName (double hz)
{
    if (! (hz > 0.0))
        return {};
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int midi = (int) std::lround (69.0 + 12.0 * std::log2 (hz / 440.0));
    return juce::String (names[((midi % 12) + 12) % 12]) + juce::String (midi / 12 - 1);
}

double detectPeriod (const AudioSource& src, int start, int end)
{
    start = std::clamp (start, 0, src.length());
    end = std::clamp (end, start, src.length());
    if (end - start < 64)
        return 0.0;
    const double hz = detectPitchHz (src.mono.data() + start, end - start, src.sampleRate);
    return hz > 0.0 ? src.sampleRate / hz : 0.0;
}

double sliceLength (const SliceSettings& s)
{
    return s.slicing == Slicing::PitchDetected && s.periodSamples > 1.0 ? s.periodSamples : (double) kFrameSize;
}

namespace
{
float at (const AudioSource& src, int i)
{
    return i >= 0 && i < src.length() ? src.mono[(size_t) i] : 0.0f;
}

// Cubic (Catmull-Rom) read at a fractional position.
float readCubic (const AudioSource& src, double pos)
{
    const int i1 = (int) std::floor (pos);
    const float t = (float) (pos - i1);
    const float y0 = at (src, i1 - 1), y1 = at (src, i1), y2 = at (src, i1 + 1), y3 = at (src, i1 + 2);
    return y1 + 0.5f * t * (y2 - y0 + t * (2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3 + t * (3.0f * (y1 - y2) + y3 - y0)));
}
} // namespace

std::vector<double> sliceStarts (const AudioSource& src, const SliceSettings& s)
{
    const int start = std::clamp (s.start, 0, src.length());
    const int end = std::clamp (s.end, start, src.length());
    const int n = std::clamp (s.numFrames, 1, kMaxFrames);
    const double len = sliceLength (s);
    const double room = std::max (0.0, (double) (end - start) - len);
    std::vector<double> starts;
    for (int k = 0; k < n; ++k)
        starts.push_back ((double) start + (n > 1 ? room * k / (n - 1) : 0.0));

    if (s.slicing == Slicing::PitchDetected && s.periodSamples > 1.0)
    {
        // Move each start to the nearest upward zero crossing (within one period) (keeps the
        // cycles in phase from frame to frame, so the table does not flicker as it morphs).
        const int reach = (int) std::ceil (s.periodSamples);
        for (auto& st : starts)
        {
            const int c = (int) st;
            int best = -1;
            for (int d = 0; d <= reach && best < 0; ++d)
                for (int cand : { c + d, c - d })
                    if (cand > start && cand + (int) len <= end && at (src, cand - 1) < 0.0f && at (src, cand) >= 0.0f)
                    {
                        best = cand;
                        break;
                    }
            if (best >= 0)
            {
                // Sub-sample crossing.
                const float a = at (src, best - 1), b = at (src, best);
                st = (double) (best - 1) + (b != a ? (double) (-a / (b - a)) : 0.0);
            }
        }
    }
    return starts;
}

std::vector<Frame> sliceToFrames (const AudioSource& src, const SliceSettings& s)
{
    std::vector<Frame> frames;
    if (src.length() == 0)
        return frames;
    const double len = sliceLength (s);
    for (double st : sliceStarts (src, s))
    {
        Frame f ((size_t) kFrameSize);
        if (std::abs (len - kFrameSize) < 1.0e-9)
            for (int i = 0; i < kFrameSize; ++i)
                f[(size_t) i] = at (src, (int) st + i);
        else
            for (int i = 0; i < kFrameSize; ++i)
                f[(size_t) i] = readCubic (src, st + (double) i * len / kFrameSize);
        if (s.fixSeam)
        {
            removeDc (f);
            fixLoopSeam (f, s.slicing == Slicing::FixedSize ? 256 : 32);
        }
        if (s.normalizeEach)
            normalize (f);
        frames.push_back (std::move (f));
    }
    if (! s.normalizeEach)
    {
        std::vector<Frame*> all;
        for (auto& f : frames)
            all.push_back (&f);
        normalizeTogether (all);  // one gain for the table, loudest frame at full scale
    }
    return frames;
}

} // namespace autosynth::wt
