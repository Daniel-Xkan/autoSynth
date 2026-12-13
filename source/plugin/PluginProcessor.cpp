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
    for (auto& m : ccMap)
        m.store (-1);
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

    // MIDI learn: controllers from the host / devices (the on-screen keyboard only sends notes).
    applyMidiLearn (midi);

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

    if (scopeShown.load (std::memory_order_relaxed) > 0 && buffer.getNumChannels() > 0)
        pushScope (buffer.getReadPointer (0), buffer.getNumChannels() > 1 ? buffer.getReadPointer (1) : nullptr, buffer.getNumSamples());

    if (const int n = buffer.getNumSamples(); n > 0 && currentSampleRate > 0.0)
    {
        const double used = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - startTicks);
        const float load = (float) (used * currentSampleRate / n);
        const float prev = cpuLoad.load (std::memory_order_relaxed);
        cpuLoad.store (prev + 0.05f * (load - prev), std::memory_order_relaxed);
    }
}

//==============================================================================
void AutoSynthProcessor::applyMidiLearn (const juce::MidiBuffer& midi) noexcept
{
    for (const auto meta : midi)
    {
        if (meta.numBytes != 3 || (meta.data[0] & 0xf0) != 0xb0)
            continue;
        const int cc = meta.data[1], value = meta.data[2];
        if (cc >= 120)
            continue;  // channel mode messages
        int target = learnTarget.load();
        if (target >= 0 && target < (int) params.size() && learnTarget.compare_exchange_strong (target, -1))
            setMidiMapping (cc, target);
        const int index = ccMap[(size_t) cc].load (std::memory_order_relaxed);
        if (index < 0 || index >= (int) rawValues.size())
            continue;
        const auto& spec = parameterList()[(size_t) index];
        const float plain = spec.snap (spec.fromNormalised ((float) value / 127.0f));
        rawValues[(size_t) index]->store (plain, std::memory_order_relaxed);
        engine.setParameter (index, plain);
        const auto scope = learnFifo.write (1);
        if (scope.blockSize1 > 0)
            learnChanged[(size_t) scope.startIndex1] = index;
        else if (scope.blockSize2 > 0)
            learnChanged[(size_t) scope.startIndex2] = index;
    }
}

int AutoSynthProcessor::getMidiCcFor (int paramIndex) const noexcept
{
    for (int cc = 0; cc < 128; ++cc)
        if (ccMap[(size_t) cc].load() == paramIndex && paramIndex >= 0)
            return cc;
    return -1;
}

int AutoSynthProcessor::getMidiMappedParam (int cc) const noexcept
{
    return cc >= 0 && cc < 128 ? ccMap[(size_t) cc].load() : -1;
}

void AutoSynthProcessor::setMidiMapping (int cc, int paramIndex) noexcept
{
    if (cc < 0 || cc >= 120)
        return;
    if (paramIndex >= 0)
        for (auto& m : ccMap)
            if (m.load() == paramIndex)
                m.store (-1);
    ccMap[(size_t) cc].store (paramIndex >= 0 && paramIndex < (int) params.size() ? paramIndex : -1);
}

void AutoSynthProcessor::forgetMidi (int paramIndex) noexcept
{
    for (auto& m : ccMap)
        if (m.load() == paramIndex)
            m.store (-1);
}

void AutoSynthProcessor::clearMidiMappings() noexcept
{
    for (auto& m : ccMap)
        m.store (-1);
}

void AutoSynthProcessor::flushMidiLearnUpdates()
{
    const auto scope = learnFifo.read (learnFifo.getNumReady());
    auto handle = [this] (int start, int size)
    {
        for (int i = 0; i < size; ++i)
        {
            const int index = learnChanged[(size_t) (start + i)];
            if (auto* p = params[(size_t) index])
                p->setValueNotifyingHost (p->convertTo0to1 (rawValues[(size_t) index]->load()));
        }
    };
    handle (scope.startIndex1, scope.blockSize1);
    handle (scope.startIndex2, scope.blockSize2);
}

void AutoSynthProcessor::pushScope (const float* L, const float* R, int n) noexcept
{
    const auto scope = scopeFifo.write (juce::jmin (n, scopeFifo.getFreeSpace()));
    auto copy = [&] (int start, int size, int offset)
    {
        for (int i = 0; i < size; ++i)
        {
            const float l = L[offset + i];
            scopeData[(size_t) (start + i)] = R != nullptr ? 0.5f * (l + R[offset + i]) : l;
        }
    };
    copy (scope.startIndex1, scope.blockSize1, 0);
    copy (scope.startIndex2, scope.blockSize2, scope.blockSize1);
}

int AutoSynthProcessor::readScope (float* dest, int maxSamples) noexcept
{
    const auto scope = scopeFifo.read (juce::jmin (maxSamples, scopeFifo.getNumReady()));
    std::copy_n (scopeData.begin() + scope.startIndex1, scope.blockSize1, dest);
    std::copy_n (scopeData.begin() + scope.startIndex2, scope.blockSize2, dest + scope.blockSize1);
    return scope.blockSize1 + scope.blockSize2;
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
    p.tuning = tuningData;
    p.lfoShapes = lfoShapes;
    return p;
}

bool AutoSynthProcessor::setTuning (const TuningData& t, juce::String* error)
{
    tuning::PitchTable table;
    juce::String e;
    if (! tuning::tableFor (t, table, e))
    {
        if (error != nullptr)
            *error = e;
        return false;
    }
    tuningData = t.isStandard() ? TuningData {} : t;
    engine.setTuningTable (table);
    return true;
}

bool AutoSynthProcessor::loadTuningFile (const juce::File& file, juce::String& error)
{
    auto t = tuningData;
    if (! tuning::loadFile (file, t, error))
        return false;
    return setTuning (t, &error);
}

void AutoSynthProcessor::setLfoShape (int lfoIndex, const LfoShapeData& shape)
{
    if (lfoIndex < 0 || lfoIndex >= kNumLfos)
        return;
    lfoShapes[(size_t) lfoIndex] = shape.isValid() ? LfoShapeData { shape.name, lfo::sanitise (shape.curve) } : LfoShapeData {};
    engine.setLfoShape (lfoIndex, shape.isValid() ? lfoShapes[(size_t) lfoIndex].curve : lfo::defaultCustom().curve);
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
    if (p.tuning != tuningData)
        setTuning (p.tuning);
    for (int k = 0; k < kNumLfos; ++k)
        if (p.lfoShapes[(size_t) k] != lfoShapes[(size_t) k])
            setLfoShape (k, p.lfoShapes[(size_t) k]);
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
        editor->setProperty ("scope", isScopeEnabled());
        obj->setProperty ("editor", juce::var (editor));
        auto* map = new juce::DynamicObject();
        for (int cc = 0; cc < 128; ++cc)
            if (const int p = ccMap[(size_t) cc].load(); p >= 0)
                map->setProperty (juce::Identifier (parameterList()[(size_t) p].id), cc);
        obj->setProperty ("midi_map", juce::var (map));
    }
    const auto json = juce::JSON::toString (root, false) + "\n";
    destData.replaceAll (json.toRawUTF8(), json.getNumBytesAsUTF8());
}

void AutoSynthProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const auto json = juce::String::fromUTF8 (static_cast<const char*> (data), sizeInBytes);
    juce::var root;
    if (juce::JSON::parse (json, root).wasOk())
    {
        if (auto* editor = root.getProperty ("editor", {}).getDynamicObject(); editor != nullptr)
        {
            if (editor->hasProperty ("keyboard"))
                setKeyboardShown ((bool) editor->getProperty ("keyboard"));
            if (editor->hasProperty ("scope"))
                setScopeEnabled ((bool) editor->getProperty ("scope"));
        }
        // MIDI learn map ("midi_map": {"<parameter id>": cc}). A state without one keeps the current map.
        if (auto* map = root.getProperty ("midi_map", {}).getDynamicObject())
        {
            clearMidiMappings();
            for (const auto& kv : map->getProperties())
                if (const int p = findParamIndex (kv.name.toString().toStdString()); p >= 0 && (kv.value.isInt() || kv.value.isDouble()))
                    setMidiMapping ((int) kv.value, p);
        }
    }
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
