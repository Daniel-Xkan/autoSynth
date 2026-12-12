#include "analysis/AudioClip.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace autosynth::analysis
{

AudioClip AudioClip::fromMono (std::vector<float> mono, double sampleRate)
{
    AudioClip c;
    c.sampleRate = sampleRate;
    c.right = mono;
    c.left = std::move (mono);
    return c;
}

AudioClip AudioClip::fromStereo (std::vector<float> l, std::vector<float> r, double sampleRate)
{
    AudioClip c;
    c.sampleRate = sampleRate;
    const auto n = std::min (l.size(), r.size());
    l.resize (n);
    r.resize (n);
    c.left = std::move (l);
    c.right = std::move (r);
    return c;
}

bool readAudioFile (const juce::File& file, AudioClip& out, juce::String& error)
{
    if (! file.existsAsFile())
    {
        error = "file not found: " + file.getFullPathName();
        return false;
    }
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
    {
        error = "not a readable audio file: " + file.getFullPathName();
        return false;
    }
    if (reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0 || reader->numChannels == 0)
    {
        error = "empty audio file: " + file.getFullPathName();
        return false;
    }
    constexpr juce::int64 maxSamples = (juce::int64) 1 << 28;
    if (reader->lengthInSamples > maxSamples)
    {
        error = "audio file too long: " + file.getFullPathName();
        return false;
    }
    const int n = (int) reader->lengthInSamples;
    const int ch = (int) std::min (2u, reader->numChannels);
    juce::AudioBuffer<float> buf (ch, n);
    if (! reader->read (&buf, 0, n, 0, true, ch > 1))
    {
        error = "could not read " + file.getFullPathName();
        return false;
    }
    out.sampleRate = reader->sampleRate;
    out.left.assign (buf.getReadPointer (0), buf.getReadPointer (0) + n);
    const int rc = ch > 1 ? 1 : 0;
    out.right.assign (buf.getReadPointer (rc), buf.getReadPointer (rc) + n);
    return true;
}

bool writeWav (const juce::File& file, const AudioClip& clip, juce::String& error)
{
    file.deleteFile();
    juce::AudioBuffer<float> buf (2, clip.numSamples());
    if (clip.numSamples() > 0)
    {
        buf.copyFrom (0, 0, clip.left.data(), clip.numSamples());
        buf.copyFrom (1, 0, clip.right.data(), clip.numSamples());
    }
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    if (static_cast<juce::FileOutputStream*> (stream.get())->failedToOpen())
    {
        error = "could not open " + file.getFullPathName() + " for writing";
        return false;
    }
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                   .withSampleRate (clip.sampleRate)
                                                   .withNumChannels (2)
                                                   .withBitsPerSample (24));
    if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (buf, 0, clip.numSamples()))
    {
        error = "could not write " + file.getFullPathName();
        return false;
    }
    return true;
}

} // namespace autosynth::analysis
