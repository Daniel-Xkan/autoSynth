#pragma once

// Output oscilloscope and spectrum (FX band, toggled with "Scope"). The audio thread copies the
// output into the processor's lock-free FIFO only while the scope is shown; this component pulls
// it on the message thread at 30 frames a second, keeps the latest 4096 samples and draws:
//   - the waveform, about 20 ms starting at a rising zero crossing (so a held note stands still);
//   - the spectrum of the latest 4096 samples (Hann window), 20 Hz..20 kHz on a log axis,
//     -84..0 dB, falling back slowly so peaks stay readable.
// Ink on paper with grid hairlines, per docs/design/DESIGN.md.

#include "ui/Controls.h"

#include <juce_dsp/juce_dsp.h>

namespace autosynth::ui
{

class OutputScope final : public juce::Component, private juce::Timer
{
public:
    explicit OutputScope (UiContext& ctx);
    ~OutputScope() override;

    void paint (juce::Graphics&) override;
    void visibilityChanged() override;

    // Pulls what the audio thread wrote and updates the spectrum (the timer calls it; tests too).
    void pull();
    // Feeds samples directly (tests and snapshots).
    void push (const float* samples, int n);

    static constexpr int kHistory = 4096, kFftOrder = 12, kBins = kHistory / 2;
    const std::array<float, kBins>& spectrumDb() const noexcept { return spectrum; }

private:
    void timerCallback() override { pull(); repaint(); }
    void updateSpectrum();

    UiContext& ctx;
    std::array<float, kHistory> history {};  // ring, newest at writePos - 1
    int writePos = 0;
    std::array<float, kHistory> scratch {};
    std::vector<float> fftData;
    juce::dsp::FFT fft { kFftOrder };
    std::array<float, kHistory> window {};
    std::array<float, kBins> spectrum {};
};

} // namespace autosynth::ui
