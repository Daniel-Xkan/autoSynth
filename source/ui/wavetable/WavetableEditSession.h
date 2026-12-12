#pragma once

// Links the wavetable editor to one oscillator of the running synth.
//
// Opening takes a copy of what the oscillator plays: its user table, or the frames of the
// built-in table it has selected (named "<table>, edited"). Edits are heard live: the first
// change switches the oscillator to "User", and every change is pushed to the engine at most
// about 30 times a second, rebuilding only the frames that changed; the engine swaps the new
// table in with a short crossfade on the audio thread (no clicks, no allocation there).
// Cancel puts back the table and the wavetable choice from when the editor opened; Done (or
// closing the editor any other way) keeps the edits. Message thread only.

#include "dsp/UserWavetable.h"
#include "wavetable/WavetableDocument.h"

#include <juce_events/juce_events.h>

namespace autosynth
{
class AutoSynthProcessor;
}

namespace autosynth::ui
{

class WavetableEditSession : private juce::Timer
{
public:
    WavetableEditSession (AutoSynthProcessor& proc, int oscillator);
    ~WavetableEditSession() override;  // = done() unless cancel() was called

    int oscillator() const noexcept { return osc; }
    wt::WavetableDocument& document() noexcept { return doc; }
    const wt::WavetableDocument& document() const noexcept { return doc; }

    // Call after every change to the document (frames, mode, name or description). Frame
    // changes are pushed on the next timer tick; pushNow() does it at once.
    void changed();
    void pushNow();

    void cancel();  // restore the table and the oscillator's wavetable choice; ends the session
    void done();    // keep the edits; ends the session
    bool finished() const noexcept { return ended; }
    bool hasEdited() const noexcept { return edited; }

    // The parameter index of the oscillator's morph position (the Position knob).
    int positionParam() const noexcept { return positionIndex; }
    int wavetableParam() const noexcept { return wavetableIndex; }

    // Writes the table as a 32-bit float WAV with a 'clm ' chunk (frame size 2048), so it
    // imports back as the same frames here or in other wavetable synths.
    static bool exportWav (const WavetableData& data, const juce::File& file);

private:
    void timerCallback() override;
    void push (bool force);

    AutoSynthProcessor& proc;
    int osc;
    int wavetableIndex = -1, positionIndex = -1;
    wt::WavetableDocument doc;

    // What to restore on Cancel.
    float originalChoice = 0.0f;
    bool hadUserTable = false;
    WavetableData originalTable;

    juce::String pushedName, pushedDescription;
    bool edited = false, ended = false;
};

} // namespace autosynth::ui
