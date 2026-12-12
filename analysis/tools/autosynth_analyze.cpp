// Sound analysis command-line tool. Prints JSON to stdout (or --out file).
//
//   autosynth_analyze render  <preset.json|->  [render options]
//   autosynth_analyze wav     <audio.wav>
//   autosynth_analyze compare <preset.json|->  <reference.wav> [render options]
//
// Render options:
//   --note N        MIDI note (default 60). In compare, "--note auto" picks the note nearest
//                   to the reference's pitch.
//   --velocity V    1..127 (default 100)
//   --hold S        seconds until note-off (default 1.5)
//   --tail S        seconds rendered after note-off (default 1.5)
//   --rate HZ       sample rate (default 48000)
//   --phrase P      several notes instead of one: "60@0+0.5,64@0.5+0.5/90"
//                   (note@start+length[/velocity], seconds)
//   --wav FILE      also write the rendered audio
// Output options:
//   --compact       single-line JSON
//   --out FILE      write the JSON to FILE instead of stdout

#include "analysis/AnalysisJson.h"
#include "analysis/AudioClip.h"
#include "analysis/Comparison.h"
#include "analysis/OfflineRender.h"
#include "analysis/SoundFeatures.h"

#include <juce_events/juce_events.h>

#include <iostream>

using namespace autosynth;
using namespace autosynth::analysis;

namespace
{
int usage()
{
    std::cerr << "usage:\n"
                 "  autosynth_analyze render  <preset.json|->  [options]\n"
                 "  autosynth_analyze wav     <audio.wav>      [--compact] [--out file.json]\n"
                 "  autosynth_analyze compare <preset.json|->  <reference.wav> [options]\n"
                 "options: --note N|auto  --velocity V  --hold S  --tail S  --rate HZ\n"
                 "         --phrase \"60@0+0.5,64@0.5+0.5/90\"  --wav out.wav  --compact  --out file.json\n";
    return 2;
}

int fail (const juce::String& msg)
{
    std::cerr << "error: " << msg << "\n";
    return 1;
}

struct Args
{
    juce::StringArray positional;
    juce::StringPairArray options;
    bool compact = false;
};

bool parseArgs (int argc, char** argv, Args& a, juce::String& error)
{
    static const juce::StringArray valued { "--note", "--velocity", "--hold", "--tail", "--rate", "--phrase", "--wav", "--out" };
    for (int i = 2; i < argc; ++i)
    {
        const juce::String arg (argv[i]);
        if (arg == "--compact")
            a.compact = true;
        else if (valued.contains (arg))
        {
            if (i + 1 >= argc)
            {
                error = arg + " needs a value";
                return false;
            }
            a.options.set (arg, juce::String (argv[++i]));
        }
        else if (arg.startsWith ("--"))
        {
            error = "unknown option " + arg;
            return false;
        }
        else
            a.positional.add (arg);
    }
    return true;
}

bool loadPreset (const juce::String& arg, preset::Preset& out, juce::String& error)
{
    if (arg == "-")
    {
        out.name = "Init";
        out.values = preset::defaultValues();
        return true;
    }
    const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (arg);
    if (! file.existsAsFile())
    {
        error = "preset not found: " + file.getFullPathName();
        return false;
    }
    const auto report = preset::fromJson (file.loadFileAsString(), out);
    if (! report.ok)
    {
        error = "could not load preset " + file.getFullPathName() + ": " + report.error;
        return false;
    }
    if (out.name.isEmpty())
        out.name = file.getFileNameWithoutExtension();
    return true;
}

bool buildSettings (const Args& a, const SoundFeatures* reference, RenderSettings& s, juce::String& error)
{
    const auto& o = a.options;
    int note = 60;
    if (o.containsKey ("--note"))
    {
        if (o["--note"] == "auto")
        {
            if (reference == nullptr || ! std::isfinite (reference->pitchHz))
            {
                error = "--note auto needs a reference with a clear pitch";
                return false;
            }
            note = std::clamp ((int) std::lround (69.0 + 12.0 * std::log2 (reference->pitchHz / 440.0)), 0, 127);
        }
        else
            note = o["--note"].getIntValue();
    }
    const int velocity = o.containsKey ("--velocity") ? o["--velocity"].getIntValue() : 100;
    const double hold = o.containsKey ("--hold") ? o["--hold"].getDoubleValue() : 1.5;
    const double tail = o.containsKey ("--tail") ? o["--tail"].getDoubleValue() : 1.5;
    const double rate = o.containsKey ("--rate") ? o["--rate"].getDoubleValue() : 48000.0;
    if (note < 0 || note > 127 || velocity < 1 || velocity > 127 || hold <= 0.0 || hold > 60.0
        || tail < 0.0 || tail > 60.0 || rate < 8000.0 || rate > 384000.0)
    {
        error = "render option out of range (note 0-127, velocity 1-127, hold 0-60 s, tail 0-60 s, rate 8k-384k)";
        return false;
    }
    s = RenderSettings::singleNote (note, velocity, hold, tail, rate);
    if (o.containsKey ("--phrase") && ! RenderSettings::parsePhrase (o["--phrase"], s.notes, error))
        return false;
    return true;
}

bool render (const Args& a, const preset::Preset& p, const RenderSettings& s, AudioClip& clip, juce::String& error)
{
    clip = renderPreset (p, s);
    if (a.options.containsKey ("--wav"))
        return writeWav (juce::File::getCurrentWorkingDirectory().getChildFile (a.options["--wav"]), clip, error);
    return true;
}

bool loadReference (const juce::String& arg, AudioClip& clip, juce::File& file, juce::String& error)
{
    file = juce::File::getCurrentWorkingDirectory().getChildFile (arg);
    return readAudioFile (file, clip, error);
}

int emit (const Args& a, const juce::var& v)
{
    const auto text = toJsonString (v, a.compact);
    if (a.options.containsKey ("--out"))
    {
        const auto f = juce::File::getCurrentWorkingDirectory().getChildFile (a.options["--out"]);
        if (! f.replaceWithText (text))
            return fail ("could not write " + f.getFullPathName());
        return 0;
    }
    std::cout << text;
    return 0;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 3)
        return usage();
    juce::ScopedJuceInitialiser_GUI juceInit;  // audio format readers may touch the message manager

    const juce::String cmd (argv[1]);
    Args a;
    juce::String error;
    if (! parseArgs (argc, argv, a, error))
        return fail (error);

    if (cmd == "render" && a.positional.size() == 1)
    {
        preset::Preset p;
        RenderSettings s;
        AudioClip clip;
        if (! loadPreset (a.positional[0], p, error) || ! buildSettings (a, nullptr, s, error) || ! render (a, p, s, clip, error))
            return fail (error);
        return emit (a, analysisToVar (analyse (clip), describePresetRender (p.name, s)));
    }
    if (cmd == "wav" && a.positional.size() == 1)
    {
        AudioClip clip;
        juce::File file;
        if (! loadReference (a.positional[0], clip, file, error))
            return fail (error);
        return emit (a, analysisToVar (analyse (clip), describeFile (file, clip)));
    }
    if (cmd == "compare" && a.positional.size() == 2)
    {
        preset::Preset p;
        AudioClip refClip, patchClip;
        juce::File refFile;
        RenderSettings s;
        if (! loadPreset (a.positional[0], p, error) || ! loadReference (a.positional[1], refClip, refFile, error))
            return fail (error);
        const auto refFeatures = analyse (refClip);
        if (! buildSettings (a, &refFeatures, s, error) || ! render (a, p, s, patchClip, error))
            return fail (error);
        const auto result = compare (analyse (patchClip), refFeatures);
        return emit (a, comparisonToVar (result, describePresetRender (p.name, s), describeFile (refFile, refClip)));
    }
    return usage();
}
