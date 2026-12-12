#pragma once

// Headless, offline render of a preset through the real SynthEngine (no plugin wrapper,
// no audio device, no GUI). Deterministic: the same preset and settings give the same audio.

#include "analysis/AudioClip.h"
#include "preset/Preset.h"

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

    // A single held note.
    static RenderSettings singleNote (int note, int velocity, double holdSeconds, double tailSeconds, double sampleRate = 48000.0);

    // Parses a phrase like "60@0+0.5, 64@0.5+0.5/90": note@start+length[/velocity], seconds.
    // Returns false and fills `error` if malformed.
    static bool parsePhrase (const juce::String& text, std::vector<NoteEvent>& out, juce::String& error);

    double lastNoteOff() const noexcept;
    double totalSeconds() const noexcept { return lastNoteOff() + tailSeconds; }
};

// Renders `values` (plain parameter values, indexed like parameterList()).
AudioClip renderValues (const std::vector<float>& values, const RenderSettings& settings);
AudioClip renderPreset (const preset::Preset& preset, const RenderSettings& settings);

// Loads a preset JSON file and renders it. Returns false and fills `error` on failure.
bool renderPresetFile (const juce::File& presetFile, const RenderSettings& settings,
                       AudioClip& out, preset::Preset& loaded, juce::String& error);

} // namespace autosynth::analysis
