#include "ui/wavetable/WavetableEditSession.h"

#include "plugin/PluginProcessor.h"

namespace autosynth::ui
{

WavetableEditSession::WavetableEditSession (AutoSynthProcessor& p, int oscillator) : proc (p), osc (oscillator)
{
    const auto prefix = "osc" + std::to_string (osc + 1) + "_";
    wavetableIndex = findParamIndex (prefix + "wavetable");
    positionIndex = findParamIndex (prefix + "position");
    originalChoice = proc.getParameterValue (juce::String (prefix + "wavetable"));

    const auto& bank = WavetableBank::get();
    const int choice = (int) std::lround (originalChoice);
    if (const auto* user = proc.getUserWavetable (osc))
    {
        hadUserTable = true;
        originalTable = *user;
    }

    if (choice >= bank.numTables() && hadUserTable)
        doc.load (originalTable);
    else
    {
        // A built-in table (or "User" with nothing imported, which plays Basic Shapes):
        // start from its frames at full bandwidth.
        const int table = juce::jlimit (0, bank.numTables() - 1, choice);
        WavetableData d;
        d.name = juce::String (choices::wavetables()[(size_t) table]) + ", edited";
        d.numFrames = WavetableBank::kNumFrames;
        for (int f = 0; f < d.numFrames; ++f)
        {
            const float* s = bank.frame (table, 0, f);
            d.samples.insert (d.samples.end(), s, s + wt::kFrameSize);
        }
        doc.load (d);
    }
    doc.takeChangedFrames();  // nothing to push until the first edit
    pushedName = doc.name;
    pushedDescription = doc.description;

    // Start on the frame the Position knob points at.
    const float pos = positionIndex >= 0 ? proc.getParameterValue (juce::String (prefix + "position")) : 0.0f;
    doc.setCurrent ((int) std::lround (pos * (float) (doc.numFrames() - 1)));
    startTimerHz (30);
}

WavetableEditSession::~WavetableEditSession()
{
    if (! ended)
        done();
}

void WavetableEditSession::changed()
{
    edited = edited || doc.hasUnpushedChanges() || doc.name != pushedName || doc.description != pushedDescription;
}

void WavetableEditSession::pushNow()
{
    push (true);
}

void WavetableEditSession::timerCallback()
{
    push (false);
}

void WavetableEditSession::push (bool)
{
    if (ended)
        return;
    changed();
    if (! edited)
        return;

    const bool infoChanged = doc.name != pushedName || doc.description != pushedDescription;
    const auto changes = doc.takeChangedFrames();
    const bool selectUser = (int) std::lround (proc.getParameterValue (juce::String ("osc" + std::to_string (osc + 1) + "_wavetable")))
                            != (int) choices::wavetables().size() - 1;
    const bool needTable = changes.any() || proc.getUserWavetable (osc) == nullptr || selectUser;
    if (needTable)
    {
        std::vector<int> list;
        const bool all = changes.all || selectUser || proc.getUserWavetable (osc) == nullptr;
        if (all)
            for (int i = 0; i < doc.numFrames(); ++i)
                list.push_back (i);
        else
            list.assign (changes.frames.begin(), changes.frames.end());
        proc.updateUserWavetable (osc, doc.toData(), list);
    }
    else if (infoChanged)
        proc.setUserWavetableInfo (osc, doc.name, doc.description);

    if (selectUser && wavetableIndex >= 0)
        proc.setParameterValueByIndex (wavetableIndex, (float) (choices::wavetables().size() - 1));
    pushedName = doc.name;
    pushedDescription = doc.description;
}

void WavetableEditSession::done()
{
    if (ended)
        return;
    push (true);
    ended = true;
    stopTimer();
}

void WavetableEditSession::cancel()
{
    if (ended)
        return;
    ended = true;
    stopTimer();
    if (! edited)
        return;
    if (hadUserTable)
        proc.setUserWavetable (osc, originalTable);
    else
        proc.clearUserWavetable (osc);
    if (wavetableIndex >= 0)
        proc.setParameterValueByIndex (wavetableIndex, originalChoice);
}

//==============================================================================
bool WavetableEditSession::exportWav (const WavetableData& data, const juce::File& file)
{
    if (! data.isValid())
        return false;
    juce::MemoryOutputStream out;
    auto u32 = [&] (uint32_t v) { out.writeInt ((int) v); };  // little-endian
    auto u16 = [&] (uint16_t v) { out.writeShort ((short) v); };
    const juce::String clmText = "<!>" + juce::String (TableView::kFrameSize) + " 00000000 autoSynth";
    juce::MemoryBlock clm (clmText.toRawUTF8(), clmText.getNumBytesAsUTF8());
    if (clm.getSize() % 2 != 0)
        clm.append ("", 1);
    const uint32_t dataBytes = (uint32_t) data.samples.size() * 4;

    out.write ("RIFF", 4);
    u32 (4 + (8 + 16) + (8 + (uint32_t) clm.getSize()) + (8 + dataBytes));
    out.write ("WAVE", 4);
    out.write ("fmt ", 4);
    u32 (16);
    u16 (3);       // IEEE float
    u16 (1);       // mono
    u32 (48000);
    u32 (48000 * 4);
    u16 (4);
    u16 (32);
    out.write ("clm ", 4);
    u32 ((uint32_t) clm.getSize());
    out.write (clm.getData(), clm.getSize());
    out.write ("data", 4);
    u32 (dataBytes);
    for (float s : data.samples)
        out.writeFloat (s);
    return file.replaceWithData (out.getData(), out.getDataSize());
}

} // namespace autosynth::ui
