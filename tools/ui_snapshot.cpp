// Renders the editor headlessly to PNGs, in light and dark, for design review against
// docs/design/mockups and for CI (no window or audio device needed):
//   autosynth_ui_snapshot --out <dir> [--scale 1]
// States: main (idle), main with an AI proposal pending, main after Apply, mod matrix,
// preset browser, settings. The proposal comes from a scripted provider (offline, no key).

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

        ed.reset();
        session.setDark (userDark, false);
    }
    return ok ? 0 : 1;
}
