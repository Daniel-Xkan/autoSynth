#include "ai/WavetableDescriber.h"

#include "wavetable/FrameDsp.h"

#include <cmath>

namespace autosynth::ai
{

juce::String summariseWavetable (const WavetableData& table)
{
    if (! table.isValid())
        return "empty table";
    const int n = table.numFrames;
    const int picks = std::min (n, 5);
    juce::StringArray rows;
    for (int k = 0; k < picks; ++k)
    {
        const int f = picks > 1 ? (int) std::lround ((double) k * (n - 1) / (picks - 1)) : 0;
        const auto p = wt::analyse (table.samples.data() + (size_t) f * wt::kFrameSize);
        double sum = 0, weighted = 0, odd = 0, even = 0, peak = 0;
        for (int h = 1; h <= wt::kNumPartials; ++h)
            peak = std::max (peak, (double) p.level[(size_t) h - 1]);
        int audible = 0;
        for (int h = 1; h <= wt::kNumPartials; ++h)
        {
            const double a = p.level[(size_t) h - 1];
            const double e = a * a;
            sum += e;
            weighted += e * h;
            (h % 2 ? odd : even) += e;
            if (a > peak * 0.01)  // within 40 dB of the strongest partial
                ++audible;
        }
        const double centroid = sum > 0 ? weighted / sum : 0.0;
        const double oddShare = sum > 0 ? odd / sum : 0.0;
        rows.add ("frame " + juce::String (f + 1) + ": centroid " + juce::String (centroid, 1) + ", odd " + juce::String ((int) std::lround (oddShare * 100))
                  + "%, partials " + juce::String (audible));
    }
    static const char* modes[] = { "crossfade", "step", "spectral" };
    return juce::String (n) + " frames, " + modes[std::clamp (table.betweenFrames, 0, 2)] + " between frames. " + rows.joinIntoString ("; ");
}

DescribeResult describeWavetable (LlmProvider& provider, const WavetableData& table, CancellationToken& cancel)
{
    ChatRequest req;
    req.system = "You describe synthesizer wavetables for a sound designer. Reply with one plain-English sentence "
                 "(at most 25 words) about how the table sounds and how it changes as the position knob moves from the "
                 "first to the last frame. Centroid is the brightness in partials (1 = pure sine); odd is the share of "
                 "energy in odd partials (100% = hollow, square-like). No numbers, no preamble.";
    req.maxTokens = 200;
    Message m;
    m.role = Role::User;
    m.content.push_back (ContentBlock::makeText ("Table \"" + table.name + "\": " + summariseWavetable (table)));
    req.messages.push_back (m);

    DescribeResult r;
    const auto resp = provider.send (req, cancel);
    if (! resp.ok())
    {
        r.error = resp.errorMessage.isNotEmpty() ? resp.errorMessage : juce::String (toString (resp.error));
        return r;
    }
    r.text = resp.message.allText().trim().replaceCharacters ("\n", " ");
    if (r.text.isEmpty())
    {
        r.error = "empty reply";
        return r;
    }
    if (r.text.length() > 300)
        r.text = r.text.substring (0, 300).upToLastOccurrenceOf (" ", false, false) + "...";
    r.ok = true;
    return r;
}

} // namespace autosynth::ai
