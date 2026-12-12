#include "ui/OutputScope.h"

#include "plugin/PluginProcessor.h"
#include "ui/Fonts.h"

namespace autosynth::ui
{

OutputScope::OutputScope (UiContext& c) : ctx (c)
{
    fftData.assign ((size_t) kHistory * 2, 0.0f);
    for (int i = 0; i < kHistory; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) (kHistory - 1));
    spectrum.fill (-120.0f);
    setInterceptsMouseClicks (false, false);
}

OutputScope::~OutputScope()
{
    stopTimer();
}

void OutputScope::visibilityChanged()
{
    if (isVisible())
        startTimerHz (30);
    else
        stopTimer();
}

void OutputScope::push (const float* samples, int n)
{
    for (int i = 0; i < n; ++i)
    {
        history[(size_t) writePos] = samples[i];
        writePos = (writePos + 1) % kHistory;
    }
}

void OutputScope::pull()
{
    float buf[1024];
    for (int guard = 0; guard < 16; ++guard)
    {
        const int got = ctx.proc.readScope (buf, 1024);
        if (got <= 0)
            break;
        push (buf, got);
    }
    updateSpectrum();
}

void OutputScope::updateSpectrum()
{
    std::fill (fftData.begin(), fftData.end(), 0.0f);
    for (int i = 0; i < kHistory; ++i)
        fftData[(size_t) i] = history[(size_t) ((writePos + i) % kHistory)] * window[(size_t) i];
    fft.performFrequencyOnlyForwardTransform (fftData.data());
    // A full-scale sine with a Hann window peaks at N/4.
    const float norm = 4.0f / (float) kHistory;
    for (int k = 0; k < kBins; ++k)
    {
        const float db = juce::Decibels::gainToDecibels (fftData[(size_t) k] * norm, -120.0f);
        auto& s = spectrum[(size_t) k];
        s = db > s ? db : juce::jmax (db, s - 3.0f);  // rise at once, fall about 90 dB/s
    }
}

void OutputScope::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    auto r = getLocalBounds().toFloat();
    const float gap = 16.0f;
    const float w = (r.getWidth() - gap) * 0.5f;
    auto waveArea = r.removeFromLeft (w);
    r.removeFromLeft (gap);
    auto specArea = r;

    auto label = [&] (juce::Rectangle<float>& a, const juce::String& text)
    {
        g.setColour (t.muted);
        g.setFont (fonts::barlow (11.0f, fonts::Weight::SemiBold));
        g.drawText (text.toUpperCase(), a.removeFromTop (14.0f), juce::Justification::centredLeft, false);
        a.removeFromTop (4.0f);
    };
    label (waveArea, "Scope");
    label (specArea, "Spectrum");

    // Grids.
    g.setColour (t.grid);
    g.fillRect (waveArea.getX(), waveArea.getCentreY(), waveArea.getWidth(), 1.0f);
    for (int i = 1; i < 4; ++i)
        g.fillRect (waveArea.getX() + waveArea.getWidth() * (float) i / 4.0f, waveArea.getY(), 1.0f, waveArea.getHeight());
    const double sr = ctx.proc.getSampleRate() > 0.0 ? ctx.proc.getSampleRate() : 44100.0;
    auto xForHz = [&] (float hz) { return specArea.getX() + specArea.getWidth() * std::log (hz / 20.0f) / std::log (1000.0f); };
    for (float hz : { 100.0f, 1000.0f, 10000.0f })
        g.fillRect (xForHz (hz), specArea.getY(), 1.0f, specArea.getHeight());
    for (int i = 1; i < 4; ++i)
        g.fillRect (specArea.getX(), specArea.getY() + specArea.getHeight() * (float) i / 4.0f, specArea.getWidth(), 1.0f);
    g.setColour (t.rule);
    g.fillRect (waveArea.getX(), waveArea.getBottom() - 1.0f, waveArea.getWidth(), 1.0f);
    g.fillRect (specArea.getX(), specArea.getBottom() - 1.0f, specArea.getWidth(), 1.0f);

    // Waveform: about 20 ms from the last rising zero crossing that leaves room to draw it.
    const int span = juce::jlimit (64, kHistory / 2, (int) (0.02 * sr));
    auto at = [&] (int back) { return history[(size_t) (((writePos - back) % kHistory + kHistory) % kHistory)]; };
    int start = span;  // samples back from the newest
    for (int back = span; back < kHistory - 1; ++back)
        if (at (back + 1) <= 0.0f && at (back) > 0.0f)
        {
            start = back;
            break;
        }
    float peak = 0.0f;
    for (int i = 0; i < span; ++i)
        peak = juce::jmax (peak, std::abs (at (start - i)));
    const float scale = peak > 1.0e-4f ? 0.9f / juce::jmax (peak, 0.25f) : 1.0f;  // small signals are magnified up to 4x
    juce::Path wave;
    for (int i = 0; i < span; ++i)
    {
        const float x = waveArea.getX() + waveArea.getWidth() * (float) i / (float) (span - 1);
        const float y = waveArea.getCentreY() - juce::jlimit (-1.0f, 1.0f, at (start - i) * scale) * waveArea.getHeight() * 0.5f;
        if (i == 0)
            wave.startNewSubPath (x, y);
        else
            wave.lineTo (x, y);
    }
    g.setColour (t.ink);
    g.strokePath (wave, juce::PathStrokeType (1.2f));

    // Spectrum, one point per pixel column (the loudest bin in it).
    juce::Path spec;
    const int cols = juce::jmax (2, (int) specArea.getWidth());
    bool started = false;
    for (int c = 0; c < cols; ++c)
    {
        const float f0 = 20.0f * std::pow (1000.0f, (float) c / (float) cols);
        const float f1 = 20.0f * std::pow (1000.0f, (float) (c + 1) / (float) cols);
        int k0 = (int) (f0 / sr * kHistory), k1 = juce::jmax (k0 + 1, (int) (f1 / sr * kHistory));
        k0 = juce::jlimit (1, kBins - 1, k0);
        k1 = juce::jlimit (k0 + 1, kBins, k1);
        float db = -120.0f;
        for (int k = k0; k < k1; ++k)
            db = juce::jmax (db, spectrum[(size_t) k]);
        const float y = specArea.getY() + juce::jlimit (0.0f, 1.0f, -db / 84.0f) * (specArea.getHeight() - 1.0f);
        const float x = specArea.getX() + (float) c;
        if (! started)
        {
            spec.startNewSubPath (x, y);
            started = true;
        }
        else
            spec.lineTo (x, y);
    }
    g.strokePath (spec, juce::PathStrokeType (1.2f));
}

} // namespace autosynth::ui
