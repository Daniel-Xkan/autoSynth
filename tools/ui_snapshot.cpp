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
#include "ui/Header.h"
#include "wavetable/FrameDsp.h"

#include <algorithm>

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
    std::cout << (ok ? "wrote " : "FAILED ") << file.getFullPathName() << std::endl;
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

        root.main().selectEffect (8);  // Reverb, as in the mockup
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

        // Synth features (batch 1): OSC 1 with a unison chord stack and frame spread, ENV 2 as a
        // DAHDSR with stage curves, the EQ with its band modes; then LFO 1 as a delayed one-shot
        // with the distortion filter; the mod matrix with Scaled by, Curve, Bipolar and Stereo;
        // the header's voice settings.
        proc.applyPreset ({ "Init", preset::defaultValues() });
        auto set = [&] (const char* id, float v) { proc.setParameterValue (id, v); };
        auto setChoice = [&] (const char* id, const char* text)
        {
            const auto& c = parameterList()[(size_t) findParamIndex (id)].choices;
            set (id, (float) (std::find (c.begin(), c.end(), std::string (text)) - c.begin()));
        };
        set ("osc1_unison_voices", 5.0f);
        setChoice ("osc1_unison_stack", "Major Chord");
        set ("osc1_unison_frame_spread", 0.4f);
        set ("env2_delay", 0.3f);
        set ("env2_attack", 0.4f);
        set ("env2_hold", 0.5f);
        set ("env2_sustain", 0.5f);
        set ("env2_attack_curve", -0.6f);
        set ("env2_decay_curve", 0.7f);
        set ("env2_release_curve", 0.5f);
        set ("eq_enable", 1.0f);
        setChoice ("eq_low_mode", "High-pass");
        set ("eq_low_resonance", 0.5f);
        setChoice ("eq_mid_mode", "Notch");
        set ("eq_high_gain", 4.0f);
        root.main().selectSource (1);
        root.main().selectEffect (6);  // EQ
        snap ("main-synth-features");

        setChoice ("lfo1_mode", "One-shot");
        setChoice ("lfo1_shape", "Saw Down");
        set ("lfo1_delay", 0.4f);
        set ("lfo1_smooth", 0.1f);
        set ("dist_enable", 1.0f);
        setChoice ("dist_type", "Linear Fold");
        setChoice ("dist_filter_mode", "Pre");
        setChoice ("dist_filter_type", "Band-pass");
        root.main().selectSource (4);
        root.main().selectEffect (0);
        snap ("main-lfo-distortion");

        auto route = [&] (int n, const char* src, const char* dst, float amount)
        {
            const auto m = "mod" + juce::String (n) + "_";
            setChoice ((m + "source").toRawUTF8(), src);
            setChoice ((m + "destination").toRawUTF8(), dst);
            set ((m + "amount").toRawUTF8(), amount);
        };
        route (1, "LFO 1", "osc1_fine", 0.3f);
        setChoice ("mod1_scale_source", "Mod Wheel");
        route (2, "Env 2", "filter1_cutoff", 0.45f);
        set ("mod2_curve", 0.5f);
        set ("mod2_bipolar", 1.0f);
        route (3, "Stereo", "osc1_fine", 0.15f);
        route (4, "Velocity", "dist_drive", -0.3f);
        set ("mod4_curve", -0.5f);
        setChoice ("mod4_scale_source", "Macro 1");
        route (64, "Note in Octave", "osc2_position", 0.6f);
        root.show (ui::EditorRoot::Overlay::ModMatrix);
        snap ("mod-matrix-features");
        root.show (ui::EditorRoot::Overlay::None);

        setChoice ("voice_priority", "Highest");
        set ("glide_time", 0.12f);
        set ("glide_slope", 0.4f);
        set ("glide_octave_scale", 1.0f);
        snap ("main");  // refresh, then the pop-over over the whole editor
        {
            // The pop-over's content where the call-out puts it (a call-out closes at once when headless).
            auto& header = root.headerBar();
            auto content = header.makeVoiceSettings();
            const auto anchor = ed->getLocalArea (&header, header.voiceSettingsAnchor());
            content->setTopLeftPosition (juce::jmin (anchor.getCentreX() - content->getWidth() / 2, ed->getWidth() - content->getWidth() - 8),
                                         anchor.getBottom() + 2);
            ed->addAndMakeVisible (*content);
            pump ([] { return false; }, 150);
            ok = write (*ed, outDir.getChildFile (prefix + "voice-settings.png"), scale) && ok;
            ed->removeChildComponent (content.get());
        }
        // Batch 2: Blend and Notch Spread filters, the flanger, a reordered chain (Reverb first,
        // Flanger before the Distortion), the output scope and spectrum, MIDI learn on a knob;
        // then Filter FX; then the preset browser with favourites and authors.
        proc.applyPreset ({ "Init", preset::defaultValues() });
        setChoice ("filter1_type", "Blend 24");
        set ("filter1_blend", 0.35f);
        set ("filter1_cutoff", 1200.0f);
        set ("filter1_resonance", 0.45f);
        set ("filter2_enable", 1.0f);
        setChoice ("filter2_type", "Notch Spread");
        set ("filter2_cutoff", 1500.0f);
        set ("filter2_spread", 1.2f);
        set ("osc1_position", 0.4f);
        set ("flanger_enable", 1.0f);
        set ("reverb_enable", 1.0f);
        set ("dist_enable", 1.0f);
        set ("fxorder_reverb", 1.0f);
        set ("fxorder_flanger", 2.0f);
        set ("fxorder_dist", 3.0f);
        set ("fxorder_comp", 4.0f);
        set ("fxorder_chorus", 5.0f);
        proc.setScopeEnabled (true);
        {
            // Play a note through the processor so the scope has something to draw.
            juce::AudioBuffer<float> audio (2, 256);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100), 0);
            for (int b = 0; b < 120; ++b)
            {
                proc.processBlock (audio, midi);
                midi.clear();
                if (b % 30 == 29)
                    pump ([] { return false; }, 40);  // the scope pulls at 30 fps
            }
        }
        proc.startMidiLearn (findParamIndex ("filter2_cutoff"));
        root.main().selectSource (0);
        root.main().selectEffect (3);  // Flanger
        snap ("main-batch2");
        proc.cancelMidiLearn();

        set ("filterfx_enable", 1.0f);
        setChoice ("filterfx_type", "Blend 12");
        set ("filterfx_blend", 0.6f);
        root.main().selectEffect (5);  // Filter FX
        snap ("main-filterfx");
        proc.setScopeEnabled (false);

        {
            // Favourites and authors. The browser reads the user's preset folder: mark two factory
            // presets for the picture and restore the favourites file afterwards.
            auto& store = session.presets();
            const auto favFile = ui::PresetStore::defaultUserDir().getChildFile ("favourites.txt");
            const bool hadFile = favFile.existsAsFile();
            const auto before = favFile.loadFileAsString();
            std::vector<juce::String> marked;
            for (const auto& p : store.all())
                if (marked.size() < 2 && ! p.favourite)
                    marked.push_back (p.name);
            for (const auto& n : marked)
                store.setFavourite (n, true);
            proc.presetName = marked.empty() ? juce::String ("Init") : marked.front();
            root.show (ui::EditorRoot::Overlay::Presets);
            pump ([] { return false; }, 2500);
            snap ("preset-browser-favourites");
            root.show (ui::EditorRoot::Overlay::None);
            for (const auto& n : marked)
                store.setFavourite (n, false);
            if (hadFile)
                favFile.replaceWithText (before);
            else
                favFile.deleteFile();
            store.rescan();
        }

        // The wavetable editor (docs/design/wavetable-editor): a 64-frame table that turns from a
        // stacked saw into a hollow square, frame 12 current and 12 to 20 selected, in each mode.
        {
            WavetableData table;
            table.name = "Saw Stack, edited";
            table.description = "Bright stacked saw that thins to a hollow square as position rises.";
            table.numFrames = 64;
            for (int f = 0; f < 64; ++f)
            {
                const float m = (float) f / 63.0f;
                wt::Partials p;
                for (int k = 1; k <= 128; ++k)
                {
                    const float saw = 1.0f / (float) k, square = k % 2 ? 1.0f / (float) k : 0.0f;
                    p.level[(size_t) k - 1] = (saw * (1.0f - m) + square * m) * (k > 40 ? 0.4f : 1.0f);
                    p.phase[(size_t) k - 1] = k % 2 ? 0.0f : (k % 4 == 0 ? 0.5f : -0.5f) * (k < 20 ? 1.0f : 0.2f);
                }
                auto frame = wt::synthesise (p);
                wt::smooth (frame, 96);
                wt::normalize (frame, 0.9f);
                table.samples.insert (table.samples.end(), frame.begin(), frame.end());
            }
            proc.setUserWavetable (0, table);
            proc.setParameterValue ("osc1_wavetable", (float) (choices::wavetables().size() - 1));
            proc.setParameterValue ("osc1_position", 11.0f / 63.0f);
            root.openWavetableEditor (0);
            if (auto* we = root.wavetableEditor())
            {
                auto& doc = we->document();
                doc.setCurrent (11);
                doc.selectRange (11, 19);
                snap ("wavetable-draw");
                we->setMode (ui::WavetableEditor::Mode::Harmonics);
                snap ("wavetable-harmonics");
                // A sung "ah" at C3 (2.4 s, 48 kHz, mono), made here: three formants over a buzz.
                wt::AudioSource src;
                src.name = "vowel_ah_C3.wav";
                src.sampleRate = 48000.0;
                src.mono.resize ((size_t) (2.4 * 48000.0));
                for (size_t i = 0; i < src.mono.size(); ++i)
                {
                    const double t = (double) i / 48000.0;
                    double v = 0.0;
                    for (int k = 1; k <= 30; ++k)
                    {
                        const double fk = 130.81 * k;
                        const double env = std::exp (-std::pow ((fk - 800.0) / 200.0, 2.0)) + 0.5 * std::exp (-std::pow ((fk - 1150.0) / 200.0, 2.0))
                                           + 0.25 * std::exp (-std::pow ((fk - 2900.0) / 300.0, 2.0)) + 0.6 / k;
                        v += env * std::sin (2.0 * 3.14159265358979 * fk * t);
                    }
                    const double amp = std::min (1.0, t / 0.15) * std::min (1.0, (2.4 - t) / 0.4) * (0.8 + 0.2 * std::sin (2.0 * 3.14159 * 5.0 * t));
                    src.mono[i] = (float) (0.25 * amp * v);
                }
                we->audioView().setSource (std::move (src));
                we->setMode (ui::WavetableEditor::Mode::Audio);
                snap ("wavetable-audio");
                we->cancel();
            }
            pump ([] { return false; }, 100);
            root.show (ui::EditorRoot::Overlay::None);
        }

        // Batch 3: OSC 1 and 2 on their Mod rows (osc 2 FM from osc 1 and hard-synced to it, osc 1
        // ring-modulated by the sub), LFO 1 playing a drawn Custom shape, the multiband compressor;
        // then the reverb's modulation and shelves with LFO 2 on Lorenz; the LFO shape editor; the
        // voice settings with a tuning.
        proc.applyPreset ({ "Init", preset::defaultValues() });
        set ("osc2_enable", 1.0f);
        setChoice ("osc2_wavetable", "Basic Shapes");
        set ("osc2_position", 0.66f);
        set ("osc2_semitone", 7.0f);
        setChoice ("osc2_fm_source", "Osc 1");
        set ("osc2_fm_amount", 0.45f);
        setChoice ("osc2_sync_source", "Osc 1");
        set ("sub_enable", 1.0f);
        setChoice ("osc1_rm_source", "Sub");
        set ("osc1_rm_amount", 0.3f);
        proc.setLfoShape (0, { "Bounce, slower", lfo::drawnCurve (4) });
        setChoice ("lfo1_shape", "Custom");
        set ("comp_enable", 1.0f);
        setChoice ("comp_mode", "Multiband");
        set ("comp_low_gain", 2.0f);
        set ("comp_high_up_threshold", -36.0f);
        root.main().showOscModRow (0, true);
        root.main().showOscModRow (1, true);
        root.main().selectSource (4);
        root.main().selectEffect (1);  // Compressor
        snap ("main-batch3");

        set ("reverb_enable", 1.0f);
        set ("reverb_mod_depth", 0.6f);
        set ("reverb_mod_rate", 0.8f);
        set ("reverb_low_shelf_gain", -9.0f);
        set ("reverb_high_shelf_gain", -4.0f);
        setChoice ("lfo2_shape", "Lorenz");
        root.main().selectSource (5);
        root.main().selectEffect (8);  // Reverb
        snap ("main-reverb-lorenz");
        root.main().showOscModRow (0, false);
        root.main().showOscModRow (1, false);

        root.openLfoEditor (0);
        if (auto* le = root.lfoEditor())
        {
            juce::ignoreUnused (le);
            snap ("lfo-editor");
            le->done();
        }
        pump ([] { return false; }, 100);
        root.show (ui::EditorRoot::Overlay::None);

        proc.setTuning ({ tuning::builtIns()[0].name, tuning::builtIns()[0].scl, {}, {} });
        snap ("main");
        {
            auto& header = root.headerBar();
            auto content = header.makeVoiceSettings();
            const auto anchorArea = ed->getLocalArea (&header, header.voiceSettingsAnchor());
            content->setTopLeftPosition (juce::jmin (anchorArea.getCentreX() - content->getWidth() / 2, ed->getWidth() - content->getWidth() - 8),
                                         anchorArea.getBottom() + 2);
            ed->addAndMakeVisible (*content);
            pump ([] { return false; }, 150);
            ok = write (*ed, outDir.getChildFile (prefix + "voice-settings-tuning.png"), scale) && ok;
            ed->removeChildComponent (content.get());
        }
        proc.setTuning ({});
        proc.setLfoShape (0, {});

        root.main().selectSource (0);
        root.main().selectEffect (8);
        proc.applyPreset ({ "Init", preset::defaultValues() });
        snap ("main");

        ed.reset();
        session.setDark (userDark, false);
    }
    return ok ? 0 : 1;
}
