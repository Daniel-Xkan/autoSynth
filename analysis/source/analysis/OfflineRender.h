#pragma once

// Headless, offline render of a preset through the real SynthEngine (no plugin wrapper,
// no audio device, no GUI). Deterministic: the same preset and settings give the same audio.
// Renders match the plugin's offline (non-realtime) render: the engine runs at its highest
// oversampling factor whatever the patch's oversampling parameter says, and oscillators set
// to the User wavetable play the preset's embedded tables.

#include "analysis/AudioClip.h"
#include "preset/Preset.h"

#include <array>
#include <vector>

namespace autosynth::analysis
{

struct NoteEvent
{
    int note = 60;          // MIDI note number
    int velocity = 100;     // 1..127
    double start = 0.0;     // seconds from the start of the render
    double length = 1.5;    // seconds until note-off
};

struct RenderSettings
{
    std::vector<NoteEvent> notes { NoteEvent{} };  // one note (C4, velocity 100, 1.5 s) by default
    double tailSeconds = 1.5;   // rendered after the last note-off
    double sampleRate = 48000.0;
    int blockSize = 512;
    double tempo = 120.0;       // for tempo-synced LFOs and delays
    TuningData tuning;          // microtuning (empty = 12-tone equal temperament)
    std::array<LfoShapeData, kNumLfos> lfoShapes {};  // drawn LFO shapes (invalid = default)

    // A single held note.
    static RenderSettings singleNote (int note, int velocity, double holdSeconds, double tailSeconds, double sampleRate = 48000.0);

    // Parses a phrase like "60@0+0.5, 64@0.5+0.5/90": note@start+length[/velocity], seconds.
    // Returns false and fills `error` if malformed.
    static bool parsePhrase (const juce::String& text, std::vector<NoteEvent>& out, juce::String& error);

    double lastNoteOff() const noexcept;
    double totalSeconds() const noexcept { return lastNoteOff() + tailSeconds; }
};

// Imported user wavetables, one per oscillator (an invalid entry = none), as presets store them.
using UserWavetables = std::array<WavetableData, kNumOscillators>;

// Facts about a finished render (for tests and diagnostics).
struct RenderInfo
{
    int oversamplingFactor = 0;  // engine oversampling used for the render (always the highest)
};

// Renders `values` (plain parameter values, indexed like parameterList()) with the given user
// wavetables. Mip-mapping the tables allocates; it happens on the calling thread, before
// rendering starts (never call this from the audio thread).
AudioClip renderValues (const std::vector<float>& values, const UserWavetables& wavetables,
                        const RenderSettings& settings, RenderInfo* info = nullptr);
// Same, without user wavetables (an oscillator set to User plays Basic Shapes).
AudioClip renderValues (const std::vector<float>& values, const RenderSettings& settings, RenderInfo* info = nullptr);
// Renders the preset's values and its embedded wavetables.
AudioClip renderPreset (const preset::Preset& preset, const RenderSettings& settings, RenderInfo* info = nullptr);

// Loads a preset JSON file and renders it. Returns false and fills `error` on failure.
bool renderPresetFile (const juce::File& presetFile, const RenderSettings& settings,
                       AudioClip& out, preset::Preset& loaded, juce::String& error);

} // namespace autosynth::analysis
