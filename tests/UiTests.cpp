// Headless tests for the editor's logic: every parameter has a control (also when other tracks
// add parameters), theme tokens match docs/design/DESIGN.md and the mockup, value formatting,
// mod routes, the proposal summary, the preset store, the editor session's proposal flow, the
// engine-upgrade controls, reference audio with listen-and-refine, and
// that the editor builds and paints in both themes with every overlay.

#include "ai/MockProvider.h"
#include "plugin/PluginEditor.h"
#include "preset/Preset.h"
#include "ui/EditorRoot.h"
#include "ui/EditorSession.h"
#include "ui/Format.h"
#include "ui/ModRoutes.h"
#include "ui/ParamLayout.h"
#include "ui/PresetStore.h"
#include "ui/ProposalSummary.h"
#include "ui/Theme.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <set>

using namespace autosynth;
using namespace autosynth::ui;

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

const juce::File sourceDir { AUTOSYNTH_SOURCE_DIR };

int idx (const char* id) { return paramIndex (id); }
const ParamSpec& spec (const char* id) { return parameterList()[(size_t) idx (id)]; }

std::set<int> covered (const MainLayout& layout, const std::vector<ParamSpec>& specs)
{
    auto all = layout.placed();
    for (const auto& g : fallbackGroups (layout, specs))
        for (const auto& s : g.slots)
        {
            REQUIRE (all.count (s.param) == 0);  // never placed twice
            all.insert (s.param);
        }
    return all;
}

ParamSpec extra (const std::string& id, const std::string& group, ParamType type = ParamType::Float)
{
    ParamSpec s;
    s.id = id;
    s.name = id;
    s.group = group;
    s.type = type;
    if (type == ParamType::Choice)
    {
        s.choices = { "A", "B" };
        s.max = 1.0f;
    }
    return s;
}

// Parses "| role (...) | #light | #dark |" rows of the colour table.
std::map<juce::String, std::pair<juce::String, juce::String>> designTokens()
{
    std::map<juce::String, std::pair<juce::String, juce::String>> out;
    juce::StringArray lines;
    lines.addLines (sourceDir.getChildFile ("docs/design/DESIGN.md").loadFileAsString());
    for (const auto& line : lines)
    {
        juce::StringArray cells;
        cells.addTokens (line, "|", "");
        cells.trim();
        cells.removeEmptyStrings();
        if (cells.size() == 3 && cells[1].startsWith ("#") && cells[2].startsWith ("#"))
            out[cells[0].upToFirstOccurrenceOf (" ", false, false)] = { cells[1].toUpperCase(), cells[2].toUpperCase() };
    }
    return out;
}

juce::String hex (juce::Colour c) { return "#" + c.toDisplayString (false).toUpperCase(); }

void pump (std::function<bool()> done, int timeoutMs = 10000)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
    while (! done() && juce::Time::getMillisecondCounter() < end)
        runLoopOnce();
}

std::shared_ptr<ai::LlmProvider> scripted (const juce::String& json)
{
    juce::String error;
    auto p = ai::ScriptedProvider::fromJson (json, error);
    REQUIRE (p != nullptr);
    return std::shared_ptr<ai::LlmProvider> (p.release());
}

const char* kPadScript = R"({ "responses": [
  { "content": [ { "type": "tool_use", "id": "t1", "name": "set_parameters", "input": { "values": {
      "osc1_unison_voices": 7, "osc1_unison_detune": 0.32, "filter1_cutoff": 3100, "env1_attack": 0.82,
      "env1_release": 1.6, "osc2_enable": true, "osc2_level": 0.4, "reverb_enable": true, "reverb_mix": 0.35 } } },
    { "type": "tool_use", "id": "t2", "name": "add_modulation", "input": { "source": "LFO 1", "destination": "filter1_cutoff", "amount": 0.18 } } ],
    "stop_reason": "tool_use" },
  { "content": [ { "type": "text", "text": "Two wide unison saws, filter lowered and moved by LFO 1." } ], "stop_reason": "end_turn" }
] })";
} // namespace

//==============================================================================
TEST_CASE ("every parameter has a control on the main page, header, mod matrix or More page", "[ui][layout]")
{
    const auto& specs = parameterList();
    const auto layout = buildMainLayout (specs);
    const auto all = covered (layout, specs);
    CHECK (all.size() == specs.size());
    for (size_t i = 0; i < specs.size(); ++i)
        CHECK (all.count ((int) i) == 1);

    // The designed sections are found from the list.
    CHECK (layout.oscillators.size() == (size_t) kNumOscillators);
    CHECK (layout.filters.size() == (size_t) kNumFilters);
    CHECK (layout.envelopes.size() == (size_t) kNumEnvelopes);
    CHECK (layout.lfos.size() == (size_t) kNumLfos);
    CHECK (layout.effects.size() == (size_t) kNumEffects);  // in choices::effects() order; the strip shows chain order
    CHECK (layout.oscillators[0].slots.size() == 10);  // Position, Warp, Level, Pan, Semi; Unison, Detune, Spread, Stack, Frames
    CHECK (layout.oscillators[0].slots[0].label == "Position");
    CHECK (layout.subNoise.slots.size() == 3);
    CHECK (layout.filters[0].slots.size() == 6);  // Cutoff, Reso, Blend (Spread for Notch Spread), Drive, Key, Mix
    CHECK (layout.modMatrix.size() == (size_t) kNumModSlots * 6);  // source, destination, amount, scaled by, curve, bipolar
    CHECK (layout.envelopes[0].slots.size() == 10);  // ADSR + Velocity; Delay, Hold, A/D/R curves
    CHECK (layout.lfos[0].slots.size() == 8);        // Rate, Shape, Sync, Phase, Fade; Trigger, Delay, Smooth
    CHECK (layout.voiceSettings.size() == 7);        // header pop-over
    CHECK (layout.effects[0].title == "Distortion");
    CHECK (layout.effects[3].title == "Flanger");
    CHECK (layout.effects[5].title == "Filter FX");
    CHECK (layout.effects[8].title == "Reverb");
}

TEST_CASE ("parameters added by other tracks still get controls", "[ui][layout]")
{
    auto specs = parameterList();
    specs.push_back (extra ("oversampling", "Master", ParamType::Choice));    // engine upgrades
    specs.push_back (extra ("dist_mode", "Distortion", ParamType::Choice));   // effect prefix: joins the section
    specs.push_back (extra ("osc4_level", "Oscillator 4"));                   // a new oscillator section
    specs.push_back (extra ("osc4_position", "Oscillator 4"));
    specs.push_back (extra ("granular_density", "Granular"));                 // unknown module: More page
    const auto layout = buildMainLayout (specs);
    const auto all = covered (layout, specs);
    CHECK (all.size() == specs.size());

    CHECK (layout.oscillators.size() == 4);
    const auto& dist = layout.effects[0];
    bool hasMode = false;
    for (const auto& s : dist.slots)
        hasMode = hasMode || specs[(size_t) s.param].id == "dist_mode";
    CHECK (hasMode);

    bool granularInMore = false;
    for (const auto& g : fallbackGroups (layout, specs))
        for (const auto& s : g.slots)
            granularInMore = granularInMore || specs[(size_t) s.param].id == "granular_density";
    CHECK (granularInMore);
}

TEST_CASE ("missing template ids are skipped, not invented", "[ui][layout]")
{
    std::vector<ParamSpec> specs;
    for (const auto& s : parameterList())
        if (s.id != "osc1_warp_amount" && s.id != "reverb_width")
            specs.push_back (s);
    const auto layout = buildMainLayout (specs);
    CHECK (layout.oscillators[0].slots.size() == 9);
    for (const auto& s : layout.oscillators[0].slots)
        CHECK (s.label != "Warp");
    CHECK (covered (layout, specs).size() == specs.size());
}

TEST_CASE ("slots use the right control for the parameter type", "[ui][layout]")
{
    const auto layout = buildMainLayout();
    const auto& lfo = layout.lfos[0];
    REQUIRE (! lfo.slots.empty());
    CHECK (lfo.slots[0].param == idx ("lfo1_rate"));
    CHECK (lfo.slots[0].altParam == idx ("lfo1_sync_rate"));  // rate becomes a division while synced
    CHECK (lfo.slots[0].altWhen == idx ("lfo1_sync"));
    for (const auto& s : lfo.slots)
        if (s.param == idx ("lfo1_shape"))
            CHECK (s.kind == ControlKind::Menu);
    CHECK (layout.oscillators[0].menuParam == idx ("osc1_wavetable"));
    CHECK (layout.oscillators[0].enableParam == idx ("osc1_enable"));
    CHECK (kindFor (spec ("delay_pingpong")) == ControlKind::Toggle);
}

//==============================================================================
TEST_CASE ("theme tokens match DESIGN.md", "[ui][theme]")
{
    const auto table = designTokens();
    REQUIRE (table.size() == 11);
    for (const auto& [name, colour] : Theme::light().tokens())
    {
        INFO (name);
        REQUIRE (table.count (name) == 1);
        CHECK (hex (colour) == table.at (name).first);
    }
    for (const auto& [name, colour] : Theme::darkTheme().tokens())
    {
        INFO (name);
        CHECK (hex (colour) == table.at (name).second);
    }
}

TEST_CASE ("theme tokens match the mockup's renderVals()", "[ui][theme]")
{
    const auto html = sourceDir.getChildFile ("docs/design/mockups/Main.dc.html").loadFileAsString();
    for (const auto* t : { &Theme::darkTheme(), &Theme::light() })
    {
        // "? { paper: '#161615', ... }" for dark, ": { paper: '#F2F0EB', ... }" for light.
        const auto marker = juce::String (t->dark ? "? { paper: '" : ": { paper: '");
        const auto block = html.fromFirstOccurrenceOf (marker, true, false).upToFirstOccurrenceOf ("}", false, false);
        REQUIRE (block.isNotEmpty());
        for (const auto& [name, colour] : t->tokens())
        {
            INFO (name);
            const auto value = block.fromFirstOccurrenceOf (name + ": '", false, false).upToFirstOccurrenceOf ("'", false, false);
            CHECK (hex (colour) == value.toUpperCase());
        }
    }
}

TEST_CASE ("UI preferences round-trip", "[ui][theme]")
{
    const auto f = juce::File::createTempFile ("ui-settings.json");
    UiPrefs p;
    p.dark = true;
    REQUIRE (p.save (f));
    CHECK (UiPrefs::load (f).dark);
    p.dark = false;
    REQUIRE (p.save (f));
    CHECK (! UiPrefs::load (f).dark);
    f.deleteFile();
}

//==============================================================================
TEST_CASE ("knob values read like the mockup", "[ui][format]")
{
    const auto minus = juce::String::charToString ((juce::juce_wchar) 0x2212);
    CHECK (formatValue (spec ("filter1_cutoff"), 8200.0f) == "8.2 kHz");
    CHECK (formatValue (spec ("filter1_cutoff"), 800.0f) == "800 Hz");
    CHECK (formatValue (spec ("env1_attack"), 0.005f) == "5 ms");
    CHECK (formatValue (spec ("env1_attack"), 0.82f) == "820 ms");
    CHECK (formatValue (spec ("env1_release"), 1.6f) == "1.6 s");
    CHECK (formatValue (spec ("osc1_pan"), 0.0f) == "C");
    CHECK (formatValue (spec ("osc1_unison_detune"), 0.32f) == "32%");
    CHECK (formatValue (spec ("osc1_unison_voices"), 7.0f) == "7");
    CHECK (formatValue (spec ("osc1_level"), 0.0f) == minus + juce::String::charToString ((juce::juce_wchar) 0x221E));
    CHECK (formatValue (spec ("osc1_semitone"), -12.0f) == minus + "12");
    CHECK (formatValue (spec ("filter1_type"), 1.0f) == "Low-pass 24");
    CHECK (formatValue (spec ("reverb_enable"), 1.0f) == "On");
    CHECK (fullLabel (spec ("filter1_cutoff")) == "Filter 1 cutoff");
    CHECK (fullLabel (spec ("env1_attack")) == "Amp attack");
    CHECK (shortLabel (spec ("osc1_unison_detune")) == "Unison Detune");
}

TEST_CASE ("formatting never fails for any parameter", "[ui][format]")
{
    for (const auto& s : parameterList())
        for (float v : { s.min, s.defaultValue, s.max })
        {
            INFO (s.id);
            CHECK (formatValue (s, v).isNotEmpty());
            CHECK (shortLabel (s).isNotEmpty());
        }
}

//==============================================================================
TEST_CASE ("mod routes add, deepen, edit and remove", "[ui][mod]")
{
    const ModRoutes routes;
    auto values = preset::defaultValues();
    const int cutoff = idx ("filter1_cutoff");
    CHECK (routes.slots().size() == (size_t) kNumModSlots);
    CHECK (routes.sourceIndex ("ENV 1") == routes.sourceIndex ("Env 1"));
    CHECK (routes.canModulate (cutoff));
    CHECK (! routes.canModulate (idx ("filter1_type")));

    auto apply = [&] (const Changes& c)
    {
        for (const auto& [i, v] : c)
            values[(size_t) i] = v;
    };
    apply (routes.addRoute (values, "LFO 1", cutoff, 0.25f));
    REQUIRE (routes.active (values).size() == 1);
    CHECK (routes.depthFor (values, cutoff) == 0.25f);
    // Dropping the same source again edits the existing route.
    apply (routes.addRoute (values, "LFO 1", cutoff, 0.4f));
    CHECK (routes.active (values).size() == 1);
    CHECK (routes.depthFor (values, cutoff) == 0.4f);
    apply (routes.addRoute (values, "Env 2", cutoff, -0.1f));
    CHECK (std::abs (routes.depthFor (values, cutoff) - 0.3f) < 1.0e-5f);
    const int slot = routes.lastSlotFor (values, cutoff);
    REQUIRE (slot >= 0);
    apply (routes.setAmount (slot, -2.0f));  // clamped
    CHECK (values[(size_t) routes.slots()[(size_t) slot].amount] == -1.0f);
    apply (routes.remove (slot));
    CHECK (routes.active (values).size() == 1);
    // Fill every slot: the next add is refused.
    int dest = 0;
    while (routes.freeSlot (values) >= 0)
    {
        while (! routes.canModulate (dest))
            ++dest;
        apply (routes.addRoute (values, "LFO 2", dest++, 0.1f));
    }
    CHECK (routes.addRoute (values, "LFO 3", cutoff, 0.1f).empty());
}

//==============================================================================
TEST_CASE ("proposal summary shows the biggest changes, then groups", "[ui][proposal]")
{
    auto before = preset::defaultValues();
    auto after = before;
    after[(size_t) idx ("filter1_cutoff")] = 800.0f;
    after[(size_t) idx ("env1_attack")] = 2.0f;
    after[(size_t) idx ("osc1_unison_voices")] = 7.0f;
    after[(size_t) idx ("osc1_unison_detune")] = 0.31f;
    after[(size_t) idx ("reverb_enable")] = 1.0f;
    after[(size_t) idx ("reverb_mix")] = 0.36f;
    after[(size_t) idx ("chorus_enable")] = 1.0f;
    after[(size_t) idx ("noise_level")] = 0.15f;
    const auto p = ai::makeProposal (before, after);
    const auto s = summarise (p, 3);
    CHECK (s.total == 8);
    CHECK (s.top.size() == 3);
    int rest = 0;
    for (const auto& g : s.groups)
        rest += (int) g.rows.size();
    CHECK (rest == 5);
    for (const auto& r : s.top)
        CHECK (r.before != r.after);
    // Groups come in the design's order.
    juce::StringArray order { "Oscillators", "Sub and noise", "Filter and envelopes", "Modulation", "FX", "Voice and master" };
    int last = -1;
    for (const auto& g : s.groups)
    {
        const int i = order.indexOf (g.name);
        CHECK (i > last);
        last = i;
    }
    CHECK (changeCategory (spec ("mod3_amount")) == "Modulation");

    // With live values, a new route reads as one row.
    auto withMod = after;
    withMod[(size_t) idx ("mod1_source")] = (float) ModRoutes().sourceIndex ("LFO 1");
    withMod[(size_t) idx ("mod1_destination")] = (float) ModRoutes().destinationIndex (idx ("filter1_cutoff"));
    withMod[(size_t) idx ("mod1_amount")] = 0.18f;
    const auto pm = ai::makeProposal (before, withMod);
    const auto sm = summarise (pm, 20, parameterList(), &before);
    CHECK (sm.total == 9);
    bool found = false;
    for (const auto& r : sm.top)
        if (r.label == "LFO 1 to Filter 1 cutoff")
        {
            found = true;
            CHECK (r.before == "off");
            CHECK (r.after == "+18%");
        }
    CHECK (found);
    CHECK (changeCategory (spec ("comp_ratio")) == "FX");
}

//==============================================================================
TEST_CASE ("preset store: factory presets, save, search and facets", "[ui][presets]")
{
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("autosynth-ui-test-presets");
    dir.deleteRecursively();
    PresetStore store (dir);
    const auto factory = store.all().size();
    CHECK (factory >= 3);
    for (const auto& p : store.all())
    {
        CHECK (p.source == PresetSource::Factory);
        CHECK (p.type.isNotEmpty());
        CHECK (p.description.isNotEmpty());
    }

    auto values = preset::defaultValues();
    values[(size_t) idx ("env1_attack")] = 1.5f;
    values[(size_t) idx ("reverb_enable")] = 1.0f;
    juce::String error;
    const int i = store.save ("Slow Glass Pad", values, PresetSource::Claude, "A slow glassy pad with a long hall.", error);
    REQUIRE (i >= 0);
    CHECK (store.all().size() == factory + 1);
    const auto& saved = store.all()[(size_t) i];
    CHECK (saved.source == PresetSource::Claude);
    CHECK (saved.descriptionByClaude);
    CHECK (saved.type == "Pad");
    CHECK (saved.values[(size_t) idx ("env1_attack")] == 1.5f);

    PresetStore::Filter f;
    f.query = "glassy hall";
    auto hits = store.filter (f);
    REQUIRE (hits.size() == 1);
    CHECK (store.all()[(size_t) hits[0]].name == "Slow Glass Pad");
    f = {};
    f.sources = { "Made with Claude" };
    CHECK (store.filter (f).size() == 1);

    int sum = 0;
    for (const auto& [name, n] : store.facet (PresetStore::Facet::Source))
        sum += n;
    CHECK (sum == (int) store.all().size());

    CHECK (store.save ("  ", values, PresetSource::User, {}, error) == -1);
    dir.deleteRecursively();
}

//==============================================================================
TEST_CASE ("editor session: propose, apply, A/B, undo, show again, discard", "[ui][session]")
{
    juce::ScopedJuceInitialiser_GUI gui;
    AutoSynthProcessor proc;
    proc.applyPreset ({ "Init", preset::defaultValues() });
    auto& s = proc.getEditorSession();
    s.setProviderForTesting (scripted (kPadScript), "Claude");

    const int cutoff = idx ("filter1_cutoff");
    const float before = proc.getCurrentPreset().values[(size_t) cutoff];
    REQUIRE (s.send ("warm detuned supersaw pad, slow attack, airy"));
    CHECK (s.busy());
    pump ([&] { return ! s.busy() && s.stage() == EditorSession::Stage::Proposed; });
    REQUIRE (s.stage() == EditorSession::Stage::Proposed);
    REQUIRE (s.pending().has_value());
    CHECK (s.pending()->changes.size() >= 9);
    // Nothing changes until Apply.
    CHECK (proc.getCurrentPreset().values[(size_t) cutoff] == before);
    CHECK (s.transcript().size() == 2);

    REQUIRE (s.apply());
    CHECK (s.stage() == EditorSession::Stage::Applied);
    CHECK (s.editedNotSaved());
    CHECK (s.presetSourceText() == "edited, not saved");
    CHECK (std::abs (proc.getCurrentPreset().values[(size_t) cutoff] - 3100.0f) < 0.01f);
    CHECK (s.hasAB());
    s.selectAB (false);
    CHECK (proc.getCurrentPreset().values[(size_t) cutoff] == before);
    s.selectAB (true);
    CHECK (std::abs (proc.getCurrentPreset().values[(size_t) cutoff] - 3100.0f) < 0.01f);

    // The AI-added route is labelled in the mod matrix.
    const ModRoutes routes;
    const int slot = routes.lastSlotFor (proc.getCurrentPreset().values, cutoff);
    REQUIRE (slot >= 0);
    CHECK (s.slotAddedByAi (slot));

    REQUIRE (s.canUndo());
    s.undo();
    CHECK (s.stage() == EditorSession::Stage::Reverted);
    CHECK (proc.getCurrentPreset().values[(size_t) cutoff] == before);
    s.showProposalAgain();
    CHECK (s.stage() == EditorSession::Stage::Proposed);
    s.discard();
    CHECK (s.stage() == EditorSession::Stage::Reverted);
    CHECK (! s.pending().has_value());
    CHECK (proc.getCurrentPreset().values[(size_t) cutoff] == before);
}

TEST_CASE ("engine upgrades: oversampling, distortion mode and user wavetables reach the editor", "[ui][layout][engine]")
{
    const auto& specs = parameterList();
    REQUIRE (idx ("oversampling") >= 0);
    REQUIRE (idx ("dist_mode") >= 0);
    const auto layout = buildMainLayout (specs);
    // dist_mode joins the Distortion panel; oversampling is the header's menu, not on the More page.
    bool hasMode = false;
    for (const auto& sl : layout.effects.front().slots)
        hasMode = hasMode || sl.param == idx ("dist_mode");
    CHECK (layout.effects.front().title == "Distortion");
    CHECK (hasMode);

    // An imported table switches the oscillator to "User"; the editor draws and names it.
    juce::ScopedJuceInitialiser_GUI gui;
    AutoSynthProcessor proc;
    std::vector<float> frames (2048 * 4);
    for (size_t i = 0; i < frames.size(); ++i)
        frames[i] = (float) std::sin (juce::MathConstants<double>::twoPi * (double) (i % 2048) / 2048.0 * (1 + (int) (i / 2048)));
    auto table = wavetable_import::fromSamples (frames.data(), (int) frames.size(), 2048, "Four Partials");
    REQUIRE (table.ok);
    REQUIRE (proc.setUserWavetable (0, table.data));
    proc.setParameterValue ("osc1_wavetable", (float) (spec ("osc1_wavetable").choices.size() - 1));
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto& root = dynamic_cast<AutoSynthEditor&> (*ed).root();
    root.refresh (true);
    const auto img = root.createComponentSnapshot (root.getLocalBounds(), true, 0.5f);
    CHECK (img.isValid());
    CHECK (proc.getUserWavetable (0)->name == "Four Partials");
}

TEST_CASE ("editor session: a reference clip makes requests listen, with progress", "[ui][session][listen]")
{
    juce::ScopedJuceInitialiser_GUI gui;
    AutoSynthProcessor proc;
    proc.applyPreset ({ "Init", preset::defaultValues() });
    auto& s = proc.getEditorSession();
    s.setProviderForTesting (scripted (R"({ "responses": [
      { "content": [ { "type": "tool_use", "id": "t1", "name": "set_parameters", "input": { "values": { "filter1_cutoff": 6000 } } } ], "stop_reason": "tool_use" },
      { "content": [ { "type": "text", "text": "Draft." } ], "stop_reason": "end_turn" },
      { "content": [ { "type": "tool_use", "id": "t2", "name": "set_parameters", "input": { "values": { "filter1_cutoff": 1500 } } } ], "stop_reason": "tool_use" },
      { "content": [ { "type": "text", "text": "Darker, like the clip." } ], "stop_reason": "end_turn" },
      { "content": [ { "type": "text", "text": "Close enough." } ], "stop_reason": "end_turn" } ] })"), "Claude");
    s.settings().listenRounds = 3;

    // Not audio: refused, nothing loaded.
    juce::String error;
    auto dir = juce::File::createTempFile ("autosynth-ui-ref");
    dir.createDirectory();
    auto junk = dir.getChildFile ("not audio.wav");
    junk.replaceWithText ("hello");
    CHECK (! s.setReferenceAudio (junk, error));
    CHECK (error.isNotEmpty());
    CHECK (! s.hasReference());

    // A short decaying tone at C4.
    auto clip = dir.getChildFile ("tone.wav");
    {
        juce::AudioBuffer<float> buf (1, 48000);
        for (int i = 0; i < buf.getNumSamples(); ++i)
            buf.setSample (0, i, 0.4f * (float) std::sin (juce::MathConstants<double>::twoPi * 261.63 * i / 48000.0) * (float) std::exp (-2.0 * i / 48000.0));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (clip), 48000.0, 1, 24, {}, 0));
        REQUIRE (w != nullptr);
        w->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
    }
    REQUIRE (s.setReferenceAudio (clip, error));
    CHECK (s.hasReference());
    CHECK (s.referenceName().contains ("tone"));

    REQUIRE (s.send ("make it sound like the clip"));
    CHECK (s.listenRounds() == 3);
    int maxRound = -1;
    pump ([&] { maxRound = juce::jmax (maxRound, s.listenRound()); return ! s.busy(); }, 30000);
    REQUIRE (! s.busy());
    CHECK (maxRound >= 0);           // progress reached the message thread
    CHECK (s.listenRound() == -1);  // and is cleared when the turn ends
    REQUIRE (s.stage() == EditorSession::Stage::Proposed);
    bool listenedNote = false;
    for (const auto& e : s.transcript())
        listenedNote = listenedNote || e.text.startsWith ("Listened: 1 refinement round");
    CHECK (listenedNote);
    CHECK (std::abs (s.pending()->changes.front().newValue - 1500.0f) < 1.0f);

    s.discard();
    s.clearReferenceAudio();
    CHECK (! s.hasReference());
    dir.deleteRecursively();
}

TEST_CASE ("editor session: a request can be cancelled, and a missing key is explained", "[ui][session]")
{
    juce::ScopedJuceInitialiser_GUI gui;
    AutoSynthProcessor proc;
    auto& s = proc.getEditorSession();
    // A provider that waits until cancelled.
    struct Slow final : ai::LlmProvider
    {
        juce::String name() const override { return "slow"; }
        ai::ProviderCapabilities capabilities() const override { return {}; }
        ai::ChatResponse send (const ai::ChatRequest&, ai::CancellationToken& cancel) override
        {
            while (! cancel.isCancelled())
                juce::Thread::sleep (5);
            ai::ChatResponse r;
            r.error = ai::ErrorKind::Cancelled;
            return r;
        }
    };
    s.setProviderForTesting (std::make_shared<Slow>(), "Claude");
    REQUIRE (s.send ("a bass"));
    CHECK (! s.send ("second prompt while busy"));
    s.cancel();
    pump ([&] { return ! s.busy(); });
    CHECK (! s.busy());
    CHECK (s.stage() == EditorSession::Stage::Idle);
    CHECK (s.transcript().back().text == "Stopped.");

    s.setProviderForTesting (nullptr, "Claude");
    REQUIRE (s.send ("a pad"));
    pump ([&] { return ! s.busy(); });
    CHECK (s.transcript().back().kind == EditorSession::Entry::Kind::Error);
}

//==============================================================================
TEST_CASE ("the editor builds and paints in both themes with every overlay", "[ui][editor]")
{
    juce::ScopedJuceInitialiser_GUI gui;
    AutoSynthProcessor proc;
    proc.prepareToPlay (48000.0, 256);
    const bool wasDark = proc.getEditorSession().isDark();
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
        auto* editor = dynamic_cast<AutoSynthEditor*> (ed.get());
        REQUIRE (editor != nullptr);
        CHECK (editor->getWidth() == 1440);
        CHECK (editor->getHeight() == 840);
        auto& root = editor->root();
        for (bool dark : { false, true })
        {
            proc.getEditorSession().setDark (dark, false);
            root.applyTheme();
            const auto& t = Theme::get (dark);
            for (auto o : { ui::EditorRoot::Overlay::None, ui::EditorRoot::Overlay::ModMatrix, ui::EditorRoot::Overlay::More,
                            ui::EditorRoot::Overlay::Presets, ui::EditorRoot::Overlay::Settings })
            {
                root.show (o);
                const auto img = root.createComponentSnapshot (root.getLocalBounds(), true, 1.0f);
                // The ground is the paper token; the header rule is ink.
                CHECK (img.getPixelAt (700, 200).getARGB() != 0);
                CHECK (img.getPixelAt (1430, 10) == t.paper);
            }
            root.show (ui::EditorRoot::Overlay::None);
        }
        // Resizing keeps the design's aspect ratio and scales the content.
        editor->setSize (1008, 588);
        CHECK (root.getTransform().mat00 < 0.71f);
    }
    proc.getEditorSession().setDark (wasDark, false);
}

//==============================================================================
namespace
{
juce::TextEditor* findTextEditor (juce::Component& c)
{
    if (auto* t = dynamic_cast<juce::TextEditor*> (&c))
        return t;
    for (auto* child : c.getChildren())
        if (auto* t = findTextEditor (*child))
            return t;
    return nullptr;
}

// Delivers a key press the way ComponentPeer does: to the target, then up its parents until one
// uses it. Returns the component that used it.
juce::Component* dispatchKey (juce::Component& target, const juce::KeyPress& k)
{
    for (auto* c = &target; c != nullptr; c = c->getParentComponent())
        if (c->keyPressed (k))
            return c;
    return nullptr;
}

juce::KeyPress typed (char c) { return juce::KeyPress (c, juce::ModifierKeys(), (juce::juce_wchar) c); }
} // namespace

TEST_CASE ("on-screen keyboard: shown on request, computer keys play, text fields keep their keys", "[ui][keyboard]")
{
    juce::ScopedJuceInitialiser_GUI gui;
    AutoSynthProcessor proc;  // not the standalone: the keyboard starts hidden
    proc.prepareToPlay (48000.0, 256);
    CHECK_FALSE (proc.isKeyboardShown());
    auto& state = proc.getKeyboardState();

    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto& editor = dynamic_cast<AutoSynthEditor&> (*ed);
    auto& root = editor.root();
    CHECK (editor.getHeight() == EditorRoot::designHeight);
    CHECK_FALSE (root.keysShown());
    CHECK_FALSE (root.keyPressed (typed ('a')));  // hidden: keys are left to the host
    CHECK_FALSE (state.isNoteOn (1, 60));

    // The header's Keys button: the window grows by the strip, keeping its width.
    root.setKeysShown (true);
    CHECK (proc.isKeyboardShown());
    CHECK (root.getHeight() == EditorRoot::designHeight + EditorRoot::keysHeight);
    CHECK (editor.getWidth() == EditorRoot::designWidth);
    CHECK (editor.getHeight() == EditorRoot::designHeight + EditorRoot::keysHeight);
    CHECK (root.keys().isVisible());
    CHECK (root.keys().getBottom() == root.getHeight());
    CHECK (root.main().getBottom() <= root.keys().getY());

    SECTION ("A-K row plays from middle C, W E T Y U are the black keys, Z and X shift the octave")
    {
        CHECK (root.keyPressed (typed ('a')));
        CHECK (state.isNoteOn (1, 60));
        CHECK (root.keyPressed (typed ('a')));  // auto-repeat does not retrigger
        CHECK (root.keyPressed (typed ('w')));
        CHECK (state.isNoteOn (1, 61));
        CHECK (root.keyPressed (typed ('u')));
        CHECK (state.isNoteOn (1, 70));
        CHECK (root.keyPressed (typed ('k')));
        CHECK (state.isNoteOn (1, 72));
        root.keys().releaseAll();
        CHECK_FALSE (state.isNoteOn (1, 60));
        CHECK_FALSE (state.isNoteOn (1, 72));

        CHECK (root.keyPressed (typed ('z')));
        CHECK (root.keys().baseNote() == 48);
        CHECK (root.keyPressed (typed ('a')));
        CHECK (state.isNoteOn (1, 48));
        CHECK (root.keyPressed (typed ('x')));
        CHECK (root.keyPressed (typed ('x')));
        CHECK (root.keys().baseNote() == 72);
        root.keys().releaseAll();
        CHECK_FALSE (state.isNoteOn (1, 48));  // released at the note it started, not the new octave

        // Shortcuts are not notes; other keys pass through.
        CHECK_FALSE (root.keyPressed (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0)));
        CHECK_FALSE (root.keyPressed (typed ('q')));
        CHECK_FALSE (state.isNoteOn (1, 72));
    }

    SECTION ("the chat input swallows the same keys as text")
    {
        auto* input = findTextEditor (root.chat());
        REQUIRE (input != nullptr);
        input->clear();
        for (auto c : std::string ("asdfzx wk"))
            CHECK (dispatchKey (*input, typed (c)) == input);
        CHECK (input->getText() == "asdfzx wk");
        for (int n = 0; n < 128; ++n)
            CHECK_FALSE (state.isNoteOnForChannels (0xffff, n));
        CHECK (root.keys().baseNote() == 60);  // z and x typed, octave unchanged

        // With real focus in the text field the editor does not play either, even for a key the
        // field passed on. (Focus needs a window; skipped where none can be made.)
        editor.addToDesktop (0);
        editor.setVisible (true);
        input->grabKeyboardFocus();
        if (input->hasKeyboardFocus (false))
        {
            CHECK (EditorRoot::textInputHasFocus());
            CHECK_FALSE (root.keyPressed (typed ('a')));
            CHECK_FALSE (state.isNoteOn (1, 60));
            root.grabKeyboardFocus();
            CHECK_FALSE (EditorRoot::textInputHasFocus());
            CHECK (root.keyPressed (typed ('a')));
            CHECK (state.isNoteOn (1, 60));
            root.keys().releaseAll();
        }
        editor.removeFromDesktop();
    }

    SECTION ("pressed keys are ink, in both themes")
    {
        const bool wasDark = proc.getEditorSession().isDark();
        for (bool dark : { false, true })
        {
            proc.getEditorSession().setDark (dark, false);
            root.applyTheme();
            const auto& t = Theme::get (dark);
            state.noteOn (1, 60, 0.8f);
            auto& kb = root.keys().keyboard();
            const auto down = kb.getRectangleForKey (60).toNearestInt() + kb.getPosition() + root.keys().getPosition();
            const auto up = kb.getRectangleForKey (64).toNearestInt() + kb.getPosition() + root.keys().getPosition();
            const auto img = root.createComponentSnapshot (root.getLocalBounds(), true, 1.0f);
            CHECK (img.getPixelAt (down.getCentreX(), down.getBottom() - 25) == t.ink);
            CHECK (img.getPixelAt (up.getCentreX(), up.getBottom() - 25) == t.paper);
            state.noteOff (1, 60, 0.0f);
        }
        proc.getEditorSession().setDark (wasDark, false);
    }

    // Hiding gives the height back.
    root.setKeysShown (false);
    CHECK (editor.getHeight() == EditorRoot::designHeight);
    CHECK_FALSE (proc.isKeyboardShown());
}

TEST_CASE ("on-screen keyboard choice is saved in the plugin state", "[ui][keyboard][state]")
{
    AutoSynthProcessor a;
    CHECK_FALSE (a.isKeyboardShown());  // plugin default
    a.setParameterValue ("filter1_cutoff", 1234.0f);
    a.setKeyboardShown (true);
    juce::MemoryBlock mb;
    a.getStateInformation (mb);

    AutoSynthProcessor b;
    b.setStateInformation (mb.getData(), (int) mb.getSize());
    CHECK (b.isKeyboardShown());
    CHECK (b.getParameterValue ("filter1_cutoff") == Catch::Approx (1234.0f).epsilon (0.01));

    b.setKeyboardShown (false);
    b.getStateInformation (mb);
    AutoSynthProcessor c;
    c.setKeyboardShown (true);
    c.setStateInformation (mb.getData(), (int) mb.getSize());
    CHECK_FALSE (c.isKeyboardShown());

    // A state without the editor object (older versions, plain presets) keeps the default.
    const auto json = a.getPresetJson();
    AutoSynthProcessor d;
    d.setStateInformation (json.toRawUTF8(), (int) json.getNumBytesAsUTF8());
    CHECK_FALSE (d.isKeyboardShown());
    CHECK (json.contains ("\"editor\"") == false);
}

//==============================================================================
// Control animation: after Apply / Undo / Redo / A/B the controls glide to the new values
// (display only), land exactly on them, stop when the user grabs them, never write parameters
// themselves, and jump when motion is reduced.
namespace
{
// Counts every value change each parameter reports (host-visible writes).
struct WriteCounter final : juce::AudioProcessorParameter::Listener
{
    explicit WriteCounter (juce::AudioProcessor& p) : proc (p)
    {
        for (auto* param : proc.getParameters())
            param->addListener (this);
    }
    ~WriteCounter() override
    {
        for (auto* param : proc.getParameters())
            param->removeListener (this);
    }
    void parameterValueChanged (int index, float) override { ++writes[index]; }
    void parameterGestureChanged (int, bool) override {}
    int total() const
    {
        int n = 0;
        for (const auto& [i, c] : writes)
            n += c;
        return n;
    }
    juce::AudioProcessor& proc;
    std::map<int, int> writes;
};

// A processor with a pending scripted proposal (the pad), the editor session's motion on.
struct ProposalFixture
{
    juce::ScopedJuceInitialiser_GUI gui;
    AutoSynthProcessor proc;
    EditorSession* session = nullptr;
    const bool wasReduced;

    ProposalFixture() : wasReduced (proc.getEditorSession().reduceMotion())
    {
        proc.applyPreset ({ "Init", preset::defaultValues() });
        session = &proc.getEditorSession();
        session->setReduceMotion (false, false);
        session->setProviderForTesting (scripted (kPadScript), "Claude");
        REQUIRE (session->send ("warm detuned supersaw pad, slow attack, airy"));
        pump ([&] { return ! session->busy() && session->stage() == EditorSession::Stage::Proposed; });
        REQUIRE (session->stage() == EditorSession::Stage::Proposed);
    }
    ~ProposalFixture() { session->setReduceMotion (wasReduced, false); }
};

Knob* findKnob (juce::Component& c, int param)
{
    if (auto* k = dynamic_cast<Knob*> (&c); k != nullptr && k->paramIndex() == param && k->isVisible())
        return k;
    for (auto* child : c.getChildren())
        if (auto* k = findKnob (*child, param))
            return k;
    return nullptr;
}

juce::MouseEvent mouseAt (juce::Component& c, juce::Point<float> p, juce::Point<float> down, bool dragged)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
             &c, &c, now, down, now, 1, dragged };
}
} // namespace

TEST_CASE ("control animator: eases out, lands exactly, discrete values switch at the midpoint", "[ui][animation]")
{
    constexpr double d = ControlAnimator::kDurationMs;
    STATIC_REQUIRE (d >= 150.0);
    STATIC_REQUIRE (d <= 400.0);
    CHECK (ControlAnimator::ease (0.0f) == 0.0f);
    CHECK (ControlAnimator::ease (1.0f) == 1.0f);
    CHECK (ControlAnimator::ease (0.5f) > 0.5f);  // ease-out: past halfway at half time

    ControlAnimator a;
    a.start (3, 0.2f, 0.8f, false, true, 1000.0);
    a.start (4, 0.0f, 1.0f, true, true, 1000.0);
    REQUIRE (a.count() == 2);
    float last = 0.2f;
    for (double t = 1000.0; t < 1000.0 + d; t += 1000.0 / 60.0)
    {
        const auto v = a.value01 (3, t);
        REQUIRE (v.has_value());
        CHECK (*v >= last);  // monotonic towards the target, never past it
        CHECK (*v <= 0.8f);
        last = *v;
        CHECK (a.trail (3, t));
        CHECK (*a.value01 (4, t) == (t - 1000.0 < d * 0.5 ? 0.0f : 1.0f));
        CHECK (a.trail (4, t) == (t - 1000.0 < d * 0.5));
    }
    // Arrived: nothing more to show, the control draws the real value.
    CHECK (! a.value01 (3, 1000.0 + d).has_value());
    CHECK (! a.trail (3, 1000.0 + d));
    CHECK (! a.prune (1000.0 + d));
    CHECK (! a.any());

    // No motion for no change, and none at all with reduced motion.
    a.start (1, 0.5f, 0.5f, false, false, 0.0);
    CHECK (! a.any());
    a.start (1, 0.1f, 0.9f, false, false, 0.0);
    a.setReduceMotion (true);
    CHECK (! a.any());
    a.start (1, 0.1f, 0.9f, false, false, 0.0);
    CHECK (! a.any());
}

TEST_CASE ("apply animates the controls, writes each parameter once and lands exactly", "[ui][animation][session]")
{
    ProposalFixture f;
    auto& s = *f.session;
    UiContext ctx (f.proc, s);
    double now = 5000.0;
    ctx.clock = [&] { return now; };
    ctx.refresh();

    const int cutoff = idx ("filter1_cutoff"), osc2 = idx ("osc2_enable"), voices = idx ("osc1_unison_voices");
    const float before = ctx.view.value (cutoff);
    REQUIRE (ctx.view.hasPending (cutoff));
    const auto changes = s.pending()->changes;

    WriteCounter counter (f.proc);
    REQUIRE (s.apply());
    // The session wrote every value at once; the hook started the motion before any repaint.
    const int writesAtApply = counter.total();
    CHECK (writesAtApply > 0);
    CHECK (ctx.animating());
    CHECK (ctx.animating (cutoff));
    CHECK (ctx.view.actual (cutoff) == Catch::Approx (3100.0f));
    CHECK (ctx.view.value (cutoff) == Catch::Approx (before));
    CHECK (ctx.view.hasPending (cutoff));  // the red marker stays until the knob arrives
    CHECK (ctx.view.value (osc2) < 0.5f);  // discrete: still off before the midpoint

    // Halfway: in between, eased out (past the linear midpoint in normalised terms).
    now += ControlAnimator::kDurationMs * 0.5;
    ctx.refresh();
    const auto& cs = parameterList()[(size_t) cutoff];
    const float mid01 = cs.toNormalised (ctx.view.value (cutoff));
    const float from01 = cs.toNormalised (before), to01 = cs.toNormalised (3100.0f);
    CHECK (std::abs (mid01 - from01) > 0.5f * std::abs (to01 - from01));
    CHECK (std::abs (mid01 - to01) > 0.0f);
    CHECK (ctx.view.hasPending (cutoff));
    CHECK (ctx.view.value (osc2) > 0.5f);  // switched at the midpoint, red marker gone
    CHECK (! ctx.view.hasPending (osc2));

    // Step frames to the end: every control lands exactly on the applied value.
    for (int frame = 0; frame < 20; ++frame)
    {
        now += 1000.0 / 60.0;
        ctx.refresh();
    }
    CHECK (! ctx.animating());
    CHECK (ctx.view.display == ctx.view.values);
    CHECK (ctx.view.value (cutoff) == ctx.view.actual (cutoff));
    CHECK (ctx.view.value (voices) == ctx.view.actual (voices));
    for (const auto& c : changes)
    {
        CHECK (! ctx.view.hasPending (c.index));
        CHECK (ctx.view.value (c.index) == Catch::Approx (c.newValue).margin (1.0e-4));
    }
    // The animation wrote nothing: each changed parameter was written exactly once, by Apply.
    CHECK (counter.total() == writesAtApply);
    for (const auto& [i, n] : counter.writes)
        CHECK (n == 1);

    // One undo step for the Apply; Undo animates back, again with one write per parameter.
    counter.writes.clear();
    REQUIRE (s.canUndo());
    s.undo();
    CHECK (! s.canUndo());
    CHECK (ctx.animating (cutoff));
    CHECK (! ctx.view.hasPending (cutoff));  // no proposal marker when going back
    CHECK (ctx.view.value (cutoff) == Catch::Approx (3100.0f));
    now += ControlAnimator::kDurationMs;
    ctx.refresh();
    CHECK (! ctx.animating());
    CHECK (ctx.view.value (cutoff) == before);
    for (const auto& [i, n] : counter.writes)
        CHECK (n == 1);

    // Redo and A/B animate the same way.
    s.redo();
    CHECK (ctx.animating (cutoff));
    now += ControlAnimator::kDurationMs;
    ctx.refresh();
    CHECK (ctx.view.value (cutoff) == Catch::Approx (3100.0f));
    s.selectAB (false);
    CHECK (ctx.animating (cutoff));
    now += ControlAnimator::kDurationMs;
    ctx.refresh();
    CHECK (ctx.view.value (cutoff) == before);
}

TEST_CASE ("a value that moves mid-animation wins over the animation", "[ui][animation]")
{
    ProposalFixture f;
    UiContext ctx (f.proc, *f.session);
    double now = 0.0;
    ctx.clock = [&] { return now; };
    const int cutoff = idx ("filter1_cutoff");
    REQUIRE (f.session->apply());
    REQUIRE (ctx.animating (cutoff));
    now += 40.0;
    // Host automation (or MIDI) moves the cutoff: the knob shows it at once.
    f.proc.setParameterValueByIndex (cutoff, 500.0f);
    ctx.refresh();
    CHECK (! ctx.animating (cutoff));
    CHECK (ctx.view.value (cutoff) == Catch::Approx (500.0f));
    CHECK (ctx.animating());  // the others keep going
}

TEST_CASE ("grabbing a knob mid-animation stops it and the user's drag wins", "[ui][animation][editor]")
{
    ProposalFixture f;
    f.proc.prepareToPlay (48000.0, 256);
    std::unique_ptr<juce::AudioProcessorEditor> ed (f.proc.createEditor());
    auto& root = dynamic_cast<AutoSynthEditor&> (*ed).root();
    auto& ctx = root.context();
    double now = 0.0;
    ctx.clock = [&] { return now; };
    root.refresh (true);

    const int cutoff = idx ("filter1_cutoff");
    auto* knob = findKnob (root, cutoff);
    REQUIRE (knob != nullptr);

    WriteCounter counter (f.proc);
    REQUIRE (f.session->apply());
    now += 50.0;
    root.refresh();
    REQUIRE (ctx.animating (cutoff));
    const float target = ctx.view.actual (cutoff);
    CHECK (ctx.view.value (cutoff) != Catch::Approx (target));
    // The knob paints mid-animation (in-between value, shrinking red marker).
    CHECK (knob->createComponentSnapshot (knob->getLocalBounds()).isValid());

    const juce::Point<float> down (32.0f, 20.0f), moved (32.0f, -20.0f);
    knob->mouseDown (mouseAt (*knob, down, down, false));
    CHECK (! ctx.animating (cutoff));
    CHECK (ctx.view.value (cutoff) == ctx.view.actual (cutoff));
    CHECK (ctx.animating());  // other controls keep going
    knob->mouseDrag (mouseAt (*knob, moved, down, true));
    knob->mouseUp (mouseAt (*knob, moved, down, true));
    root.refresh();
    CHECK (ctx.view.actual (cutoff) > target);  // dragged up from the real value
    CHECK (ctx.view.value (cutoff) == ctx.view.actual (cutoff));
    CHECK (! ctx.animating (cutoff));

    // The rest land; nothing but Apply and the user's drag wrote parameters.
    now += ControlAnimator::kDurationMs;
    root.refresh();
    CHECK (! ctx.animating());
    for (const auto& [i, n] : counter.writes)
        if (i != cutoff)  // the user's drag writes the cutoff as often as it moves
            CHECK (n == 1);
}

TEST_CASE ("reduced motion: controls jump to the new values", "[ui][animation][settings]")
{
    ProposalFixture f;
    auto& s = *f.session;
    UiContext ctx (f.proc, s);
    double now = 0.0;
    ctx.clock = [&] { return now; };
    s.setReduceMotion (true, false);
    CHECK (s.reduceMotion());
    CHECK (! s.reduceMotionFollowsSystem());
    const int cutoff = idx ("filter1_cutoff");
    REQUIRE (s.apply());
    CHECK (! ctx.animating());
    CHECK (ctx.view.value (cutoff) == Catch::Approx (3100.0f));
    CHECK (! ctx.view.hasPending (cutoff));
    s.undo();
    CHECK (! ctx.animating());

    // The choice round-trips through the UI preferences; unset follows the system.
    const auto file = juce::File::createTempFile ("json");
    UiPrefs p;
    CHECK (! UiPrefs::load (file).reduceMotion.has_value());
    p.reduceMotion = true;
    REQUIRE (p.save (file));
    CHECK (UiPrefs::load (file).reduceMotion == std::optional<bool> (true));
    file.deleteFile();
}
