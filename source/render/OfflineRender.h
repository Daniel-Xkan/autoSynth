#pragma once

// Offline rendering of a test note (used by autosynth_render, the AI harness and tests).

#include "plugin/PluginProcessor.h"

namespace autosynth::render
{

struct NoteSettings
{
    int note = 60;
    int velocity = 100;
    double holdSeconds = 1.5;
    double tailSeconds = 1.5;
    double sampleRate = 48000.0;
    int blockSize = 256;
};

struct Stats
{
    float peak = 0.0f;
    float rms = 0.0f;
    bool finite = true;
};

// Prepares the processor, plays one note and returns the stereo audio.
juce::AudioBuffer<float> renderNote (AutoSynthProcessor& proc, const NoteSettings& settings);
Stats analyse (const juce::AudioBuffer<float>& audio);
bool writeWav (const juce::AudioBuffer<float>& audio, double sampleRate, const juce::File& file, juce::String& error);

} // namespace autosynth::render
