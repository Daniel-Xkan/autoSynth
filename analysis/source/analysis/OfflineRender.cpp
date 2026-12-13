#include "analysis/OfflineRender.h"

#include "engine/SynthEngine.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace autosynth::analysis
{

RenderSettings RenderSettings::singleNote (int note, int velocity, double holdSeconds, double tailSeconds, double sampleRate)
{
    RenderSettings s;
    s.notes = { NoteEvent { note, velocity, 0.0, holdSeconds } };
    s.tailSeconds = tailSeconds;
    s.sampleRate = sampleRate;
    return s;
}

bool RenderSettings::parsePhrase (const juce::String& text, std::vector<NoteEvent>& out, juce::String& error)
{
    out.clear();
    for (auto token : juce::StringArray::fromTokens (text, ",;", ""))
    {
        token = token.trim();
        if (token.isEmpty())
            continue;
        NoteEvent e;
        auto rest = token;
        if (rest.contains ("/"))
        {
            e.velocity = rest.fromLastOccurrenceOf ("/", false, false).trim().getIntValue();
            rest = rest.upToLastOccurrenceOf ("/", false, false);
        }
        if (! rest.contains ("@") || ! rest.contains ("+"))
        {
            error = "phrase item '" + token + "' should look like note@start+length[/velocity]";
            return false;
        }
        e.note = rest.upToFirstOccurrenceOf ("@", false, false).trim().getIntValue();
        const auto times = rest.fromFirstOccurrenceOf ("@", false, false);
        e.start = times.upToFirstOccurrenceOf ("+", false, false).trim().getDoubleValue();
        e.length = times.fromFirstOccurrenceOf ("+", false, false).trim().getDoubleValue();
        if (e.note < 0 || e.note > 127 || e.velocity < 1 || e.velocity > 127 || e.start < 0.0 || e.length <= 0.0)
        {
            error = "phrase item '" + token + "' is out of range (note 0-127, velocity 1-127, start >= 0, length > 0)";
            return false;
        }
        out.push_back (e);
    }
    if (out.empty())
    {
        error = "empty phrase";
        return false;
    }
    return true;
}

double RenderSettings::lastNoteOff() const noexcept
{
    double t = 0.0;
    for (const auto& n : notes)
        t = std::max (t, n.start + n.length);
    return t;
}

AudioClip renderValues (const std::vector<float>& values, const RenderSettings& settings, RenderInfo* info)
{
    return renderValues (values, UserWavetables {}, settings, info);
}

AudioClip renderValues (const std::vector<float>& values, const UserWavetables& wavetables,
                        const RenderSettings& settings, RenderInfo* info)
{
    const double sr = settings.sampleRate > 0.0 ? settings.sampleRate : 48000.0;
    const int block = std::max (16, settings.blockSize);

    // The engine is large (voices hold their buffers); keep it off the stack.
    auto engine = std::make_unique<SynthEngine>();
    for (size_t i = 0; i < values.size(); ++i)
        engine->setParameter ((int) i, values[i]);
    engine->setTempo (settings.tempo);
    // As the plugin's offline render (AutoSynthProcessor::setNonRealtime): highest oversampling.
    engine->setNonRealtime (true);
    // As AutoSynthProcessor::setUserWavetable: build the mip levels here, then hand the table
    // to the engine, which takes it in at prepare().
    for (int o = 0; o < kNumOscillators; ++o)
        if (const auto& t = wavetables[(size_t) o]; t.isValid())
            engine->setUserWavetable (o, UserWavetable::create (t));
    {
        tuning::PitchTable table;
        juce::String error;
        tuning::tableFor (settings.tuning, table, error);  // the standard table if it does not parse
        engine->setTuningTable (table);
        for (int k = 0; k < kNumLfos; ++k)
            if (settings.lfoShapes[(size_t) k].isValid())
                engine->setLfoShape (k, settings.lfoShapes[(size_t) k].curve);
    }
    engine->prepare (sr, block);

    struct Event { int sample; bool on; int note; int velocity; };
    std::vector<Event> events;
    for (const auto& n : settings.notes)
    {
        const int on = (int) std::lround (n.start * sr);
        const int off = std::max (on + 1, (int) std::lround ((n.start + n.length) * sr));
        events.push_back ({ on, true, n.note, std::clamp (n.velocity, 1, 127) });
        events.push_back ({ off, false, n.note, 0 });
    }
    std::stable_sort (events.begin(), events.end(), [] (const Event& a, const Event& b)
    {
        return a.sample != b.sample ? a.sample < b.sample : (! a.on && b.on);  // offs before ons
    });

    const int total = std::max (1, (int) std::lround (settings.totalSeconds() * sr));
    AudioClip clip;
    clip.sampleRate = sr;
    clip.left.resize ((size_t) total);
    clip.right.resize ((size_t) total);

    juce::AudioBuffer<float> buf (2, block);
    size_t next = 0;
    for (int pos = 0; pos < total; pos += block)
    {
        const int n = std::min (block, total - pos);
        juce::MidiBuffer midi;
        for (; next < events.size() && events[next].sample < pos + n; ++next)
        {
            const auto& e = events[next];
            const int offset = std::max (0, e.sample - pos);
            midi.addEvent (e.on ? juce::MidiMessage::noteOn (1, e.note, (juce::uint8) e.velocity)
                                : juce::MidiMessage::noteOff (1, e.note),
                           offset);
        }
        buf.setSize (2, n, false, false, true);
        buf.clear();
        engine->process (buf, midi);
        std::copy (buf.getReadPointer (0), buf.getReadPointer (0) + n, clip.left.begin() + pos);
        std::copy (buf.getReadPointer (1), buf.getReadPointer (1) + n, clip.right.begin() + pos);
    }
    if (info != nullptr)
        info->oversamplingFactor = engine->getOversamplingFactor();
    return clip;
}

AudioClip renderPreset (const preset::Preset& preset, const RenderSettings& settings, RenderInfo* info)
{
    auto s = settings;
    s.tuning = preset.tuning;
    s.lfoShapes = preset.lfoShapes;
    return renderValues (preset.values, preset.wavetables, s, info);
}

bool renderPresetFile (const juce::File& presetFile, const RenderSettings& settings,
                       AudioClip& out, preset::Preset& loaded, juce::String& error)
{
    if (! presetFile.existsAsFile())
    {
        error = "preset not found: " + presetFile.getFullPathName();
        return false;
    }
    const auto report = preset::fromJson (presetFile.loadFileAsString(), loaded);
    if (! report.ok)
    {
        error = "could not load preset " + presetFile.getFullPathName() + ": " + report.error;
        return false;
    }
    if (loaded.name.isEmpty())
        loaded.name = presetFile.getFileNameWithoutExtension();
    out = renderPreset (loaded, settings);
    return true;
}

} // namespace autosynth::analysis
