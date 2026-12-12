// Offline render of a preset to a WAV file (handy for checking sounds without a DAW).
// Usage: autosynth_render <preset.json|-> <out.wav> [midiNote=60] [holdSeconds=1.5] [tailSeconds=1.5]
//   Pass "-" as the preset to render the default (Init) patch.

#include "render/OfflineRender.h"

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
    autosynth::render::NoteSettings settings;
    settings.note = argc > 3 ? juce::String (argv[3]).getIntValue() : 60;
    settings.holdSeconds = argc > 4 ? juce::String (argv[4]).getDoubleValue() : 1.5;
    settings.tailSeconds = argc > 5 ? juce::String (argv[5]).getDoubleValue() : 1.5;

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

    const auto audio = autosynth::render::renderNote (proc, settings);
    juce::String error;
    if (! autosynth::render::writeWav (audio, settings.sampleRate, outFile, error))
    {
        std::cerr << error << "\n";
        return 1;
    }
    const auto st = autosynth::render::analyse (audio);
    std::cout << "Rendered " << proc.presetName << " to " << outFile.getFullPathName() << " (peak "
              << juce::Decibels::gainToDecibels (st.peak) << " dBFS, rms " << juce::Decibels::gainToDecibels (st.rms) << " dBFS)\n";
    return 0;
}
