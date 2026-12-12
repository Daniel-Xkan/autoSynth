#include "plugin/PluginProcessor.h"

#include "plugin/PluginEditor.h"
#include "ui/EditorSession.h"

namespace autosynth
{

namespace
{
// Room for the merged MIDI of one block (host events plus on-screen keyboard events).
constexpr size_t kKeyboardMidiBytes = 16384;
} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout AutoSynthProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    std::vector<std::unique_ptr<juce::AudioProcessorParameterGroup>> groups;
    std::vector<std::string> groupNames;

    auto groupFor = [&] (const std::string& name) -> juce::AudioProcessorParameterGroup&
    {
        for (size_t i = 0; i < groupNames.size(); ++i)
            if (groupNames[i] == name)
                return *groups[i];
        groupNames.push_back (name);
        auto id = juce::String (name).toLowerCase().replaceCharacter (' ', '_');
        groups.push_back (std::make_unique<juce::AudioProcessorParameterGroup> (id, name, "|"));
        return *groups.back();
    };

    for (const auto& s : parameterList())
    {
        const juce::ParameterID pid { s.id, 1 };
        std::unique_ptr<juce::RangedAudioParameter> p;
        switch (s.type)
        {
            case ParamType::Float:
            {
                juce::NormalisableRange<float> range (s.min, s.max, s.step, s.skew);
                p = std::make_unique<juce::AudioParameterFloat> (
                    pid, s.name, range, s.defaultValue, juce::AudioParameterFloatAttributes().withLabel (s.unit));
                break;
            }
            case ParamType::Int:
                p = std::make_unique<juce::AudioParameterInt> (pid, s.name, (int) s.min, (int) s.max, (int) s.defaultValue,
                                                               juce::AudioParameterIntAttributes().withLabel (s.unit));
                break;
            case ParamType::Bool:
                p = std::make_unique<juce::AudioParameterBool> (pid, s.name, s.defaultValue > 0.5f);
                break;
            case ParamType::Choice:
            {
                juce::StringArray c;
                for (const auto& text : s.choices)
                    c.add (text);
                p = std::make_unique<juce::AudioParameterChoice> (pid, s.name, c, (int) s.defaultValue);
                break;
            }
        }
        groupFor (s.group).addChild (std::move (p));
    }

    for (auto& g : groups)
        layout.add (std::move (g));
    return layout;
}

AutoSynthProcessor::AutoSynthProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "AutoSynth", createLayout())
{
    for (const auto& s : parameterList())
    {
        rawValues.push_back (apvts.getRawParameterValue (s.id));
        params.push_back (apvts.getParameter (s.id));
        jassert (rawValues.back() != nullptr && params.back() != nullptr);
    }
    keyboardMidi.ensureSize (kKeyboardMidiBytes);
}

AutoSynthProcessor::~AutoSynthProcessor()
{
    editorSession.reset();  // stops a running AI turn before the parameters go away
}

ui::EditorSession& AutoSynthProcessor::getEditorSession()
{
    JUCE_ASSERT_MESSAGE_THREAD
    if (editorSession == nullptr)
        editorSession = std::make_unique<ui::EditorSession> (*this);
    return *editorSession;
}

bool AutoSynthProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void AutoSynthProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    for (size_t i = 0; i < rawValues.size(); ++i)
        engine.setParameter ((int) i, rawValues[i]->load());
    engine.prepare (sampleRate, samplesPerBlock);
    keyboardMidi.ensureSize (kKeyboardMidiBytes);
    currentSampleRate = sampleRate;
    cpuLoad.store (0.0f);
}

void AutoSynthProcessor::pushUiMidi (const juce::MidiMessage& m) noexcept
{
    if (m.getRawDataSize() > 3)
        return;
    const auto* d = m.getRawData();
    const uint32_t packed = (uint32_t) d[0] | ((uint32_t) (m.getRawDataSize() > 1 ? d[1] : 0) << 8)
                          | ((uint32_t) (m.getRawDataSize() > 2 ? d[2] : 0) << 16);
    const auto scope = uiFifo.write (1);
    if (scope.blockSize1 > 0)
        uiEvents[(size_t) scope.startIndex1] = packed;
    else if (scope.blockSize2 > 0)
        uiEvents[(size_t) scope.startIndex2] = packed;
}

void AutoSynthProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const auto startTicks = juce::Time::getHighResolutionTicks();
    engine.setNonRealtime (isNonRealtime());

    for (size_t i = 0; i < rawValues.size(); ++i)
        engine.setParameter ((int) i, rawValues[i]->load (std::memory_order_relaxed));

    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto bpm = pos->getBpm())
                engine.setTempo (*bpm);

    // On-screen keyboard / test note.
    {
        const auto scope = uiFifo.read (uiFifo.getNumReady());
        auto handle = [this] (int start, int size)
        {
            for (int i = 0; i < size; ++i)
            {
                const uint32_t e = uiEvents[(size_t) (start + i)];
                engine.handleMidiMessage (juce::MidiMessage ((int) (e & 0xff), (int) ((e >> 8) & 0xff), (int) ((e >> 16) & 0xff)));
            }
        };
        handle (scope.startIndex1, scope.blockSize1);
        handle (scope.startIndex2, scope.blockSize2);
    }

    // On-screen keyboard: its pending notes (with their relative timing) go into the same MIDI
    // stream as the host's. The scratch buffer is preallocated, so this does not allocate; the
    // keyboard state's lock is only ever held briefly by the message thread.
    const int numSamples = buffer.getNumSamples();
    keyboardMidi.clear();
    keyboardState.processNextMidiBuffer (keyboardMidi, 0, juce::jmax (1, numSamples), true);
    if (keyboardMidi.isEmpty())
    {
        engine.process (buffer, midi);
    }
    else
    {
        keyboardMidi.addEvents (midi, 0, -1, 0);
        engine.process (buffer, keyboardMidi);
    }

    if (const int n = buffer.getNumSamples(); n > 0 && currentSampleRate > 0.0)
    {
        const double used = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - startTicks);
        const float load = (float) (used * currentSampleRate / n);
        const float prev = cpuLoad.load (std::memory_order_relaxed);
        cpuLoad.store (prev + 0.05f * (load - prev), std::memory_order_relaxed);
    }
}

//==============================================================================
preset::Preset AutoSynthProcessor::getCurrentPreset() const
{
    preset::Preset p;
    p.name = presetName;
    for (auto* v : rawValues)
        p.values.push_back (v->load());
    for (int o = 0; o < kNumOscillators; ++o)
        if (const auto* t = getUserWavetable (o))
            p.wavetables[(size_t) o] = *t;
    return p;
}

juce::String AutoSynthProcessor::getPresetJson() const
{
    return preset::toJson (getCurrentPreset());
}

void AutoSynthProcessor::applyPreset (const preset::Preset& p)
{
    for (size_t i = 0; i < params.size() && i < p.values.size(); ++i)
    {
        auto* param = params[i];
        param->setValueNotifyingHost (param->convertTo0to1 (p.values[i]));
    }
    presetName = p.name;

    for (int o = 0; o < kNumOscillators; ++o)
    {
        const auto& t = p.wavetables[(size_t) o];
        if (! t.isValid())
            clearUserWavetable (o);
        else if (const auto* current = getUserWavetable (o); current == nullptr || ! current->sameSound (t))
            setUserWavetable (o, t);  // unchanged tables are not rebuilt
        else if (! (*current == t))
            setUserWavetableInfo (o, t.name, t.description);
    }
}

bool AutoSynthProcessor::loadUserWavetableFile (int oscillator, const juce::File& file, juce::String& error)
{
    if (oscillator < 0 || oscillator >= kNumOscillators)
    {
        error = "no oscillator " + juce::String (oscillator + 1);
        return false;
    }
    auto result = wavetable_import::fromFile (file);
    if (! result.ok)
    {
        error = result.error;
        return false;
    }
    if (! setUserWavetable (oscillator, std::move (result.data)))
    {
        error = "invalid wavetable";
        return false;
    }
    const auto& specs = parameterList();
    const auto id = "osc" + std::to_string (oscillator + 1) + "_wavetable";
    setParameterValue (id, (float) (specs[(size_t) findParamIndex (id)].choices.size() - 1));  // "User"
    return true;
}

bool AutoSynthProcessor::setUserWavetable (int oscillator, WavetableData data)
{
    auto table = UserWavetable::create (std::move (data));
    if (table == nullptr)
        return false;
    engine.setUserWavetable (oscillator, std::move (table));
    return true;
}

bool AutoSynthProcessor::updateUserWavetable (int oscillator, WavetableData data, const std::vector<int>& changedFrames)
{
    auto table = UserWavetable::createIncremental (std::move (data), engine.getUserWavetable (oscillator), changedFrames);
    if (table == nullptr)
        return false;
    engine.setUserWavetable (oscillator, std::move (table));
    return true;
}

void AutoSynthProcessor::setUserWavetableInfo (int oscillator, const juce::String& name, const juce::String& description)
{
    engine.setUserWavetableInfo (oscillator, name, description);
}

void AutoSynthProcessor::clearUserWavetable (int oscillator)
{
    if (engine.getUserWavetable (oscillator) != nullptr)
        engine.setUserWavetable (oscillator, nullptr);
}

const WavetableData* AutoSynthProcessor::getUserWavetable (int oscillator) const
{
    const auto* t = engine.getUserWavetable (oscillator);
    return t != nullptr ? &t->source() : nullptr;
}

preset::LoadReport AutoSynthProcessor::loadPresetJson (const juce::String& json)
{
    preset::Preset p;
    auto report = preset::fromJson (json, p);
    if (report.ok)
        applyPreset (p);
    return report;
}

bool AutoSynthProcessor::savePresetToFile (const juce::File& file) const
{
    return file.replaceWithText (getPresetJson());
}

preset::LoadReport AutoSynthProcessor::loadPresetFromFile (const juce::File& file)
{
    if (! file.existsAsFile())
    {
        preset::LoadReport r;
        r.error = "file not found: " + file.getFullPathName();
        return r;
    }
    return loadPresetJson (file.loadFileAsString());
}

float AutoSynthProcessor::getParameterValue (const juce::String& id) const
{
    const int index = findParamIndex (id.toStdString());
    return index >= 0 ? rawValues[(size_t) index]->load() : 0.0f;
}

void AutoSynthProcessor::setParameterValue (const juce::String& id, float plainValue)
{
    setParameterValueByIndex (findParamIndex (id.toStdString()), plainValue);
}

void AutoSynthProcessor::setParameterValueByIndex (int index, float plainValue)
{
    if (index < 0 || index >= (int) params.size())
        return;
    auto* param = params[(size_t) index];
    param->beginChangeGesture();
    param->setValueNotifyingHost (param->convertTo0to1 (plainValue));
    param->endChangeGesture();
}

bool AutoSynthProcessor::isKeyboardShown() const noexcept
{
    const int v = keyboardShown.load();
    return v < 0 ? wrapperType == wrapperType_Standalone : v != 0;
}

// The plugin state is the preset JSON plus an "editor" object for window settings
// (the on-screen keyboard). Preset files never carry "editor"; preset loading ignores it.
void AutoSynthProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto root = preset::toVar (getCurrentPreset());
    if (auto* obj = root.getDynamicObject())
    {
        auto* editor = new juce::DynamicObject();
        editor->setProperty ("keyboard", isKeyboardShown());
        obj->setProperty ("editor", juce::var (editor));
    }
    const auto json = juce::JSON::toString (root, false) + "\n";
    destData.replaceAll (json.toRawUTF8(), json.getNumBytesAsUTF8());
}

void AutoSynthProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const auto json = juce::String::fromUTF8 (static_cast<const char*> (data), sizeInBytes);
    juce::var root;
    if (juce::JSON::parse (json, root).wasOk())
        if (auto* editor = root.getProperty ("editor", {}).getDynamicObject(); editor != nullptr && editor->hasProperty ("keyboard"))
            setKeyboardShown ((bool) editor->getProperty ("keyboard"));
    loadPresetJson (json);
}

juce::AudioProcessorEditor* AutoSynthProcessor::createEditor()
{
    return new AutoSynthEditor (*this);
}

} // namespace autosynth

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new autosynth::AutoSynthProcessor();
}
