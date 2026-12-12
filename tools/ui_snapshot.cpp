// Renders the editor headlessly to PNGs, in light and dark, for design review against
// docs/design/mockups and for CI (no window or audio device needed):
//   autosynth_ui_snapshot --out <dir> [--scale 1]
// States: main (idle), main with the on-screen keyboard (a chord held), main with an AI proposal pending, main after Apply, mod matrix,
// preset browser, settings, more controls; the engine-upgrade controls (an imported user
// wavetable, the Distortion panel with its mode, oversampling); and listen-and-refine with a
// reference clip (mid-listening, then its proposal). Proposals come from a scripted provider
// (offline, no key); the wavetable and the reference clip are generated here.

#include "ai/MockProvider.h"
#include "plugin/PluginEditor.h"
#include "preset/Preset.h"
#include "ui/EditorRoot.h"
#include "ui/EditorSession.h"

#include <iostream>

using namespace autosynth;

#if JUCE_MAC
 #include <CoreFoundation/CoreFoundation.h>
#endif

namespace
{
// Delivers pending messages (AI results arrive through MessageManager::callAsync). JUCE's
// modal loops are off in the plugin build, so run the main run loop directly.
void runLoopOnce()
{
#if JUCE_MAC
    CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.01, true);
#else
    juce::Thread::sleep (10);
#endif
}

const char* kScript = R"({ "responses": [
  { "content": [ { "type": "tool_use", "id": "t1", "name": "set_parameters", "input": { "values": {
      "osc1_position": 0.35, "osc1_warp_amount": 0.2, "osc1_unison_voices": 7, "osc1_unison_detune": 0.32, "osc1_unison_spread": 0.85,
      "osc2_enable": true, "osc2_level": 0.4, "osc2_unison_voices": 5, "osc2_semitone": -12,
      "sub_level": 0.2, "noise_enable": true, "noise_level": 0.06,
      "filter1_cutoff": 3100, "filter1_resonance": 0.28, "env1_attack": 0.82, "env1_release": 1.6,
      "chorus_enable": true, "reverb_enable": true, "reverb_size": 0.75, "reverb_decay": 4.8, "reverb_damping": 6000, "reverb_mix": 0.35 } } },
    { "type": "tool_use", "id": "t2", "name": "add_modulation", "input": { "source": "LFO 1", "destination": "filter1_cutoff", "amount": 0.18 } } ],
    "stop_reason": "tool_use" },
  { "content": [ { "type": "text", "text": "Two wide unison saws, filter lowered for warmth and moved by LFO 1, slow attack, long release, a little noise and a large hall for air." } ],
    "stop_reason": "end_turn" }
] })";

void pump (const std::function<bool()>& done, int timeoutMs)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
    while (! done() && juce::Time::getMillisecondCounter() < end)
        runLoopOnce();
}

// Holds the scripted model at its `gateAt`-th request until released, so the snapshot can catch
// the chat panel mid-listening.
class GatedProvider final : public ai::LlmProvider
{
public:
    GatedProvider (std::shared_ptr<ai::LlmProvider> p, int gate) : inner (std::move (p)), gateAt (gate) {}
    juce::String name() const override { return inner->name(); }
    ai::ProviderCapabilities capabilities() const override { return inner->capabilities(); }
    ai::ChatResponse send (const ai::ChatRequest& request, ai::CancellationToken& cancel) override
    {
        if (++calls == gateAt)
            while (! open.wait (20) && ! cancel.isCancelled()) {}
        return inner->send (request, cancel);
    }
    void release() { open.signal(); }

private:
    std::shared_ptr<ai::LlmProvider> inner;
    int gateAt;
    std::atomic<int> calls { 0 };
    juce::WaitableEvent open { true };
};

const char* kListenScript = R"({ "responses": [
  { "content": [ { "type": "tool_use", "id": "t1", "name": "set_parameters", "input": { "values": {
      "osc1_position": 0.6, "filter1_cutoff": 6000, "env1_attack": 0.005, "env1_release": 0.4 } } } ], "stop_reason": "tool_use" },
  { "content": [ { "type": "text", "text": "Draft: a bright saw pluck." } ], "stop_reason": "end_turn" },
  { "content": [ { "type": "tool_use", "id": "t2", "name": "set_parameters", "input": { "values": {
      "filter1_cutoff": 1400, "filter1_resonance": 0.2, "env1_release": 0.9 } } } ], "stop_reason": "tool_use" },
  { "content": [ { "type": "text", "text": "Darker and longer, to match the clip." } ], "stop_reason": "end_turn" },
  { "content": [ { "type": "text", "text": "Darker and longer, closer to the clip: filter 1 at 1.4 kHz with a little resonance, release 0.9 s." } ], "stop_reason": "end_turn" }
] })";

// A dark, decaying saw at C4 (2 s): the reference clip for the listening snapshots.
juce::File writeReferenceClip (const juce::File& dir)
{
    const double sr = 48000.0;
    juce::AudioBuffer<float> buf (1, (int) (sr * 2.0));
    float lp = 0.0f;
    for (int i = 0; i < buf.getNumSamples(); ++i)
    {
        const double t = i / sr;
        const float saw = (float) (2.0 * std::fmod (t * 261.63, 1.0) - 1.0);
        lp += 0.08f * (saw - lp);
        buf.setSample (0, i, lp * 0.5f * (float) std::exp (-1.6 * t) * (float) juce::jmin (1.0, t / 0.01));
    }
    auto f = dir.getChildFile ("dark pluck.wav");
    f.deleteFile();
    juce::WavAudioFormat wav;
    if (auto out = std::unique_ptr<juce::AudioFormatWriter> (wav.createWriterFor (new juce::FileOutputStream (f), sr, 1, 24, {}, 0)))
        out->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
    return f;
}

// An 8-frame table (2048 samples a frame) morphing from a sine to a narrow pulse.
juce::File writeUserWavetable (const juce::File& dir)
{
    constexpr int n = 2048, frames = 8;
    juce::AudioBuffer<float> buf (1, n * frames);
    for (int f = 0; f < frames; ++f)
        for (int i = 0; i < n; ++i)
        {
            const double ph = (double) i / n, m = (double) f / (frames - 1);
            const double sine = std::sin (juce::MathConstants<double>::twoPi * ph);
            const double pulse = ph < 0.5 - 0.4 * m ? 1.0 : -1.0;
            buf.setSample (0, f * n + i, (float) (0.8 * ((1.0 - m) * sine + m * pulse)));
        }
    auto file = dir.getChildFile ("Glass Morph.wav");
    file.deleteFile();
    juce::WavAudioFormat wav;
    if (auto out = std::unique_ptr<juce::AudioFormatWriter> (wav.createWriterFor (new juce::FileOutputStream (file), 48000.0, 1, 24, {}, 0)))
        out->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
    return file;
}

bool write (juce::Component& c, const juce::File& file, float scale)
{
    const auto img = c.createComponentSnapshot (c.getLocalBounds(), true, scale);
    juce::PNGImageFormat png;
    file.deleteFile();
    juce::FileOutputStream out (file);
    const bool ok = out.openedOk() && png.writeImageToStream (img, out);
    std::cout << (ok ? "wrote " : "FAILED ") << file.getFullPathName() << "\n";
    return ok;
}
} // namespace

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    juce::File outDir = juce::File::getCurrentWorkingDirectory().getChildFile ("ui-snapshots");
    float scale = 1.0f;
    for (int i = 1; i < argc; ++i)
    {
        const juce::String a (argv[i]);
        if (a == "--out" && i + 1 < argc)
            outDir = juce::File::getCurrentWorkingDirectory().getChildFile (argv[++i]);
        else if (a == "--scale" && i + 1 < argc)
            scale = (float) juce::String (argv[++i]).getDoubleValue();
    }
    outDir.createDirectory();

    bool ok = true;
    for (bool dark : { false, true })
    {
        AutoSynthProcessor proc;
        proc.prepareToPlay (48000.0, 256);
        proc.applyPreset ({ "Init", preset::defaultValues() });
        auto& session = proc.getEditorSession();
        const bool userDark = session.isDark();
        session.setDark (dark, false);
        juce::String error;
        std::shared_ptr<ai::LlmProvider> provider (ai::ScriptedProvider::fromJson (kScript, error).release());
        session.setProviderForTesting (provider, "Claude");

        std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
        auto& root = dynamic_cast<AutoSynthEditor&> (*ed).root();
        root.applyTheme();
        const auto prefix = juce::String (dark ? "dark-" : "light-");
        auto snap = [&] (const juce::String& name)
        {
            pump ([] { return false; }, 150);
            root.refresh (true);
            ok = write (root, outDir.getChildFile (prefix + name + ".png"), scale) && ok;
        };

        root.main().selectEffect (4);  // Reverb, as in the mockup
        snap ("main");

        // The on-screen keyboard (the standalone's default), with a chord held.
        root.setKeysShown (true);
        for (int n : { 60, 64, 67 })
            proc.getKeyboardState().noteOn (1, n, 0.8f);
        snap ("main-keys");
        proc.getKeyboardState().allNotesOff (1);
        root.setKeysShown (false);

        session.send ("warm detuned supersaw pad, slow attack, airy");
        pump ([&] { return ! session.busy(); }, 10000);
        snap ("main-proposal");

        session.apply();
        snap ("main-applied");

        root.show (ui::EditorRoot::Overlay::ModMatrix);
        snap ("mod-matrix");

        root.show (ui::EditorRoot::Overlay::Presets);
        pump ([] { return false; }, 2500);  // the browser renders a test note for the level graph
        snap ("preset-browser");

        root.show (ui::EditorRoot::Overlay::Settings);
        snap ("settings");

        root.show (ui::EditorRoot::Overlay::More);
        snap ("more-controls");
        root.show (ui::EditorRoot::Overlay::None);

        // Engine upgrades: a user wavetable in OSC 1 (drawn from its frames, named in the menu),
        // the Distortion panel with Mode, oversampling in the header.
        auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("autosynth-ui-snapshot");
        tmp.createDirectory();
        juce::String wtError;
        if (! proc.loadUserWavetableFile (0, writeUserWavetable (tmp), wtError))
            std::cout << "wavetable import failed: " << wtError << "\n";
        proc.setParameterValue ("dist_enable", 1.0f);
        proc.setParameterValue ("oversampling", 1.0f);
        root.main().selectEffect (0);
        snap ("main-engine");

        // Listen-and-refine against a reference clip: caught in round 1 of 3, then its proposal.
        session.discard();
        std::shared_ptr<ai::LlmProvider> scripted (ai::ScriptedProvider::fromJson (kListenScript, error).release());
        auto gated = std::make_shared<GatedProvider> (scripted, 3);
        session.setProviderForTesting (gated, "Claude");
        session.settings().listenRounds = 3;
        juce::String refError;
        if (! session.setReferenceAudio (writeReferenceClip (tmp), refError))
            std::cout << "reference not loaded: " << refError << "\n";
        session.send ("make it sound like the reference");
        pump ([&] { return session.listenRound() >= 0 || ! session.busy(); }, 10000);
        snap ("main-listening");
        gated->release();
        pump ([&] { return ! session.busy(); }, 20000);
        snap ("main-reference");
        session.discard();
        session.clearReferenceAudio();
        tmp.deleteRecursively();

        ed.reset();
        session.setDark (userDark, false);
    }
    return ok ? 0 : 1;
}
