// Offline render of a preset to a WAV file (handy for checking sounds without a DAW,
// and for the later AI loop).
// Usage: autosynth_render <preset.json|-> <out.wav> [midiNote=60] [holdSeconds=1.5] [tailSeconds=1.5]
//   Pass "-" as the preset to render the default (Init) patch.

#include "plugin/PluginProcessor.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <iostream>

int main (int argc, char** argv)
{
    if (argc < 3)
    {
        std::cerr << "usage: autosynth_render <preset.json|-> <out.wav> [note] [holdSeconds] [tailSeconds]\n";
        return 2;
    }
    juce::ScopedJuceInitialiser_GUI juceInit;  // processors may touch the message manager

    const auto cwd = juce::File::getCurrentWorkingDirectory();
    const juce::String presetArg (argv[1]);
    const auto outFile = cwd.getChildFile (juce::String (argv[2]));
    const int note = argc > 3 ? juce::String (argv[3]).getIntValue() : 60;
    const double hold = argc > 4 ? juce::String (argv[4]).getDoubleValue() : 1.5;
    const double tail = argc > 5 ? juce::String (argv[5]).getDoubleValue() : 1.5;
    constexpr double sampleRate = 48000.0;
    constexpr int block = 256;

    autosynth::AutoSynthProcessor proc;
    if (presetArg != "-")
    {
        const auto report = proc.loadPresetFromFile (cwd.getChildFile (presetArg));
        if (! report.ok)
        {
            std::cerr << "Could not load preset: " << report.error << "\n";
            return 1;
        }
    }
    proc.setNonRealtime (true);  // offline: highest oversampling
    proc.prepareToPlay (sampleRate, block);

    const int holdSamples = (int) (hold * sampleRate);
    const int total = holdSamples + (int) (tail * sampleRate);
    juce::AudioBuffer<float> out (2, total);
    juce::AudioBuffer<float> buf (2, block);
    float peak = 0.0f;
    for (int pos = 0; pos < total; pos += block)
    {
        const int n = std::min (block, total - pos);
        juce::MidiBuffer midi;
        if (pos == 0)
            midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0);
        if (pos <= holdSamples && holdSamples < pos + n)
            midi.addEvent (juce::MidiMessage::noteOff (1, note), holdSamples - pos);
        buf.setSize (2, n, false, false, true);
        buf.clear();
        proc.processBlock (buf, midi);
        for (int c = 0; c < 2; ++c)
            out.copyFrom (c, pos, buf, c, 0, n);
        peak = std::max (peak, buf.getMagnitude (0, n));
    }

    outFile.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (outFile);
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}.withSampleRate (sampleRate).withNumChannels (2).withBitsPerSample (24));
    if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (out, 0, total))
    {
        std::cerr << "Could not write " << outFile.getFullPathName() << "\n";
        return 1;
    }
    std::cout << "Rendered " << proc.presetName << " to " << outFile.getFullPathName() << " (peak "
              << juce::Decibels::gainToDecibels (peak) << " dBFS, rms "
              << juce::Decibels::gainToDecibels (std::max (out.getRMSLevel (0, 0, total), out.getRMSLevel (1, 0, total)))
              << " dBFS)\n";
    return 0;
}
