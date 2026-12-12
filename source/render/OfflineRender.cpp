#include "render/OfflineRender.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace autosynth::render
{

juce::AudioBuffer<float> renderNote (AutoSynthProcessor& proc, const NoteSettings& s)
{
    proc.prepareToPlay (s.sampleRate, s.blockSize);
    const int holdSamples = (int) (s.holdSeconds * s.sampleRate);
    const int total = holdSamples + (int) (s.tailSeconds * s.sampleRate);
    juce::AudioBuffer<float> out (2, total);
    juce::AudioBuffer<float> buf (2, s.blockSize);
    for (int pos = 0; pos < total; pos += s.blockSize)
    {
        const int n = std::min (s.blockSize, total - pos);
        juce::MidiBuffer midi;
        if (pos == 0)
            midi.addEvent (juce::MidiMessage::noteOn (1, s.note, (juce::uint8) s.velocity), 0);
        if (pos <= holdSamples && holdSamples < pos + n)
            midi.addEvent (juce::MidiMessage::noteOff (1, s.note), holdSamples - pos);
        buf.setSize (2, n, false, false, true);
        buf.clear();
        proc.processBlock (buf, midi);
        for (int c = 0; c < 2; ++c)
            out.copyFrom (c, pos, buf, c, 0, n);
    }
    return out;
}

Stats analyse (const juce::AudioBuffer<float>& audio)
{
    Stats st;
    const int n = audio.getNumSamples();
    if (n == 0)
        return st;
    st.peak = audio.getMagnitude (0, n);
    for (int c = 0; c < audio.getNumChannels(); ++c)
    {
        st.rms = std::max (st.rms, audio.getRMSLevel (c, 0, n));
        const float* d = audio.getReadPointer (c);
        for (int i = 0; i < n; ++i)
            if (! std::isfinite (d[i]))
                st.finite = false;
    }
    return st;
}

bool writeWav (const juce::AudioBuffer<float>& audio, double sampleRate, const juce::File& file, juce::String& error)
{
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}.withSampleRate (sampleRate).withNumChannels (2).withBitsPerSample (24));
    if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()))
    {
        error = "could not write " + file.getFullPathName();
        return false;
    }
    return true;
}

} // namespace autosynth::render
