// Tests for batch 2 of the feature-gap work: the flanger and Filter FX effects, the user-set
// effect order, the Blend (LP -> BP -> HP) and Notch Spread filter styles, preset favourites
// and authors, MIDI learn, and the output scope FIFO.

#include "ai/PatchTools.h"
#include "dsp/MultiFilter.h"
#include "effects/EffectsChain.h"
#include "engine/SynthEngine.h"
#include "plugin/PluginProcessor.h"
#include "preset/Preset.h"
#include "ui/ParamLayout.h"
#include "ui/PresetStore.h"

#include "AllocTracking.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

using namespace autosynth;
using Catch::Approx;

namespace
{
constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

int idx (const char* id)
{
    const int i = findParamIndex (id);
    REQUIRE (i >= 0);
    return i;
}

float choiceIndex (const char* id, const char* text)
{
    const auto& c = parameterList()[(size_t) idx (id)].choices;
    const auto it = std::find (c.begin(), c.end(), text);
    REQUIRE (it != c.end());
    return (float) (it - c.begin());
}

struct Eng
{
    SynthEngine e;
    juce::AudioBuffer<float> buffer { 2, kBlock };
    juce::MidiBuffer pending;

    Eng()
    {
        e.prepare (kRate, kBlock);
        set ("osc1_phase_random", 0.0f);
        set ("oversampling", 0.0f);
    }
    void set (const char* id, float v)
    {
        e.setParameter (idx (id), v);
        e.snapToTargets();
    }
    void setChoice (const char* id, const char* text) { set (id, choiceIndex (id, text)); }
    void noteOn (int note) { pending.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0); }

    void run (int samples)
    {
        for (int pos = 0; pos < samples; pos += kBlock)
        {
            e.process (buffer, pending);
            pending.clear();
        }
    }

    std::vector<float> render (int samples, std::vector<float>* right = nullptr)
    {
        std::vector<float> out;
        for (int pos = 0; pos < samples; pos += kBlock)
        {
            const int n = std::min (kBlock, samples - pos);
            juce::AudioBuffer<float> b (buffer.getArrayOfWritePointers(), 2, n);
            e.process (b, pending);
            pending.clear();
            out.insert (out.end(), b.getReadPointer (0), b.getReadPointer (0) + n);
            if (right != nullptr)
                right->insert (right->end(), b.getReadPointer (1), b.getReadPointer (1) + n);
        }
        return out;
    }
};

double rms (const std::vector<float>& x, size_t from = 0)
{
    double s = 0.0;
    for (size_t i = from; i < x.size(); ++i)
        s += (double) x[i] * x[i];
    return std::sqrt (s / (double) std::max<size_t> (1, x.size() - from));
}

bool finiteAndBounded (const std::vector<float>& x, float limit)
{
    return std::all_of (x.begin(), x.end(), [limit] (float v) { return std::isfinite (v) && std::abs (v) < limit; });
}

double difference (const std::vector<float>& a, const std::vector<float>& b)
{
    double s = 0.0;
    for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
        s += std::abs ((double) a[i] - b[i]);
    return s / (double) std::max<size_t> (1, a.size());
}

// Steady-state gain of a filter for a sine at f (dB).
double filterGainDb (const dsp::StereoMultiFilter::Settings& s, double f)
{
    dsp::StereoMultiFilter filter;
    filter.prepare ((float) kRate);
    filter.update (-1, s);
    const int n = (int) kRate / 2;
    std::vector<float> L ((size_t) n), R ((size_t) n);
    for (int i = 0; i < n; ++i)
        L[(size_t) i] = R[(size_t) i] = (float) std::sin (2.0 * juce::MathConstants<double>::pi * f * i / kRate);
    for (int pos = 0; pos < n; pos += 64)
        filter.process (L.data() + pos, R.data() + pos, std::min (64, n - pos), 1.0f, 1.0f);
    double peak = 0.0;
    for (int i = n / 2; i < n; ++i)
        peak = std::max (peak, (double) std::abs (L[(size_t) i]));
    return 20.0 * std::log10 (std::max (peak, 1.0e-9));
}
} // namespace

//==============================================================================
TEST_CASE ("flanger: non-silent, changes the sound and stays stable at extreme feedback", "[fx][flanger]")
{
    auto renderWith = [] (bool on, float feedback, float rate, bool sync)
    {
        Eng e;
        e.set ("flanger_enable", on ? 1.0f : 0.0f);
        e.set ("flanger_feedback", feedback);
        e.set ("flanger_rate", rate);
        e.set ("flanger_sync", sync ? 1.0f : 0.0f);
        e.set ("flanger_depth", 1.0f);
        e.set ("flanger_delay", 0.3f);
        e.noteOn (48);
        std::vector<float> right;
        auto left = e.render ((int) kRate * 3, &right);
        left.insert (left.end(), right.begin(), right.end());
        return left;
    };
    const auto dry = renderWith (false, 0.0f, 1.0f, false);
    for (float fb : { 0.95f, -0.95f, 0.0f })
    {
        const auto wet = renderWith (true, fb, 2.0f, false);
        CHECK (finiteAndBounded (wet, 8.0f));
        CHECK (rms (wet) > 0.01);
        CHECK (difference (dry, wet) > 0.005);
    }
    const auto synced = renderWith (true, 0.5f, 2.0f, true);
    CHECK (finiteAndBounded (synced, 8.0f));
    CHECK (rms (synced) > 0.01);

    // Stereo phase: with an offset the channels differ, with none they match.
    auto channels = [] (float phaseDeg)
    {
        Eng e;
        e.set ("flanger_enable", 1.0f);
        e.set ("flanger_stereo_phase", phaseDeg);
        e.set ("osc1_unison_voices", 1.0f);
        e.noteOn (48);
        std::vector<float> right;
        auto left = e.render ((int) kRate, &right);
        return difference (left, right);
    };
    CHECK (channels (0.0f) < 1.0e-6);
    CHECK (channels (180.0f) > 1.0e-3);
}

TEST_CASE ("Filter FX: filters the whole mix, stays stable with every type", "[fx][filterfx]")
{
    auto level = [] (bool on, const char* type, float cutoff)
    {
        Eng e;
        e.set ("filter1_enable", 0.0f);
        e.set ("filterfx_enable", on ? 1.0f : 0.0f);
        e.setChoice ("filterfx_type", type);
        e.set ("filterfx_cutoff", cutoff);
        e.set ("filterfx_resonance", 0.3f);
        e.noteOn (60);
        auto x = e.render ((int) kRate);
        REQUIRE (finiteAndBounded (x, 8.0f));
        return rms (x, x.size() / 2);
    };
    const double dry = level (false, "Low-pass 24", 100.0f);
    const double lowpassed = level (true, "Low-pass 24", 100.0f);
    CHECK (dry > 0.01);
    CHECK (lowpassed > 1.0e-5);           // non-silent
    CHECK (lowpassed < dry * 0.1);        // a 100 Hz low-pass removes most of middle C
    for (const auto& type : choices::filterTypes())
        CHECK (level (true, type.c_str(), 300.0f) > 1.0e-5);
}

TEST_CASE ("blend filter: low-pass, band-pass and high-pass at the ends and middle of the knob", "[filter][blend]")
{
    for (int type : { (int) dsp::kFilterBlend12, (int) dsp::kFilterBlend24 })
    {
        dsp::StereoMultiFilter::Settings s;
        s.type = type;
        s.cutoff = 1000.0f;
        s.resonance = 0.0f;
        const double slope = type == dsp::kFilterBlend12 ? 1.0 : 2.0;  // 12 or 24 dB per octave

        s.blend = 0.0f;  // low-pass
        CHECK (filterGainDb (s, 100.0) > -1.0);
        CHECK (filterGainDb (s, 10000.0) < -30.0 * slope);
        s.blend = 0.5f;  // band-pass
        CHECK (filterGainDb (s, 1000.0) > -3.5 * slope);
        CHECK (filterGainDb (s, 100.0) < -12.0 * slope);
        CHECK (filterGainDb (s, 10000.0) < -12.0 * slope);
        s.blend = 1.0f;  // high-pass
        CHECK (filterGainDb (s, 10000.0) > -1.0);
        CHECK (filterGainDb (s, 100.0) < -30.0 * slope);
        // In between it moves smoothly: the low end falls as the knob turns.
        double last = 10.0;
        for (float b : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f })
        {
            s.blend = b;
            const double g = filterGainDb (s, 100.0);
            CHECK (g <= last + 0.1);
            last = g;
        }
    }

    // Blend 12 at 0 is exactly the Low-pass 12 type.
    dsp::StereoMultiFilter::Settings a, b;
    a.type = dsp::kFilterBlend12;
    b.type = dsp::kFilterLp12;
    a.resonance = b.resonance = 0.5f;
    CHECK (filterGainDb (a, 700.0) == Approx (filterGainDb (b, 700.0)).margin (1.0e-6));

    // Notch Spread: notches an octave below and above the cutoff, passes far away.
    dsp::StereoMultiFilter::Settings n;
    n.type = dsp::kFilterNotchSpread;
    n.cutoff = 1000.0f;
    n.spreadOct = 1.0f;
    CHECK (filterGainDb (n, 500.0) < -20.0);
    CHECK (filterGainDb (n, 2000.0) < -20.0);
    CHECK (filterGainDb (n, 50.0) > -1.0);
    CHECK (filterGainDb (n, 15000.0) > -1.0);
}

TEST_CASE ("blend filter in a voice: Filter 1 Blend changes the sound", "[filter][blend][engine]")
{
    auto render = [] (float blend)
    {
        Eng e;
        e.set ("filter1_enable", 1.0f);
        e.setChoice ("filter1_type", "Blend 24");
        e.set ("filter1_cutoff", 300.0f);
        e.set ("filter1_blend", blend);
        e.noteOn (60);
        return e.render ((int) kRate / 2);
    };
    const auto lp = render (0.0f), hp = render (1.0f);
    CHECK (finiteAndBounded (lp, 8.0f));
    CHECK (rms (lp) > 0.01);
    CHECK (rms (hp) > 0.001);
    CHECK (difference (lp, hp) > 0.01);
}

//==============================================================================
TEST_CASE ("effect order: resolves positions, changes the output, round-trips in presets", "[fx][order]")
{
    // Resolution: ascending position, ties keep the default order.
    std::vector<float> values = preset::defaultValues();
    auto order = EffectsChain::resolveOrder (values.data());
    for (int e = 0; e < kNumEffects; ++e)
        CHECK (order[(size_t) e] == e);
    values[(size_t) idx ("fxorder_reverb")] = 1.0f;  // reverb ties with the distortion: default order wins
    order = EffectsChain::resolveOrder (values.data());
    CHECK (order[0] == EffectsChain::kDist);
    CHECK (order[1] == EffectsChain::kReverb);
    CHECK (ai::effectOrder (values) == std::vector<int> (order.begin(), order.end()));

    // Distortion then reverb sounds different from reverb then distortion.
    auto render = [] (bool reverbFirst)
    {
        Eng e;
        e.set ("dist_enable", 1.0f);
        e.set ("dist_drive", 30.0f);
        e.set ("reverb_enable", 1.0f);
        e.set ("reverb_mix", 0.6f);
        if (reverbFirst)
        {
            e.set ("fxorder_reverb", 1.0f);
            e.set ("fxorder_dist", 2.0f);
        }
        e.noteOn (48);
        auto x = e.render ((int) kRate);
        REQUIRE (finiteAndBounded (x, 8.0f));
        return x;
    };
    const auto distFirst = render (false), reverbFirst = render (true);
    CHECK (rms (distFirst) > 0.01);
    CHECK (rms (reverbFirst) > 0.01);
    CHECK (difference (distFirst, reverbFirst) > 0.01);

    // Changing the order while playing ducks briefly and switches without blowing up.
    {
        Eng e;
        e.set ("dist_enable", 1.0f);
        e.set ("delay_enable", 1.0f);
        e.noteOn (55);
        e.render ((int) kRate / 4);
        CHECK (e.e.getSmoothedValue (idx ("fxorder_delay")) == 8.0f);
        e.e.setParameter (idx ("fxorder_delay"), 1.0f);
        auto x = e.render ((int) kRate / 4);
        CHECK (finiteAndBounded (x, 8.0f));
        CHECK (rms (x, x.size() / 2) > 0.01);  // back after the duck
    }

    // Presets keep the order; old presets (no fxorder_*) get the default order.
    preset::Preset p;
    p.name = "Reordered";
    p.values = preset::defaultValues();
    p.values[(size_t) idx ("fxorder_delay")] = 1.0f;
    p.values[(size_t) idx ("fxorder_dist")] = 9.0f;
    p.values[(size_t) idx ("fxorder_reverb")] = 8.0f;
    preset::Preset back;
    REQUIRE (preset::fromJson (preset::toJson (p), back).ok);
    CHECK (back.values[(size_t) idx ("fxorder_delay")] == 1.0f);
    CHECK (back.values[(size_t) idx ("fxorder_dist")] == 9.0f);
    const auto o = ai::effectOrder (back.values);
    CHECK (o.front() == EffectsChain::kDelay);
    CHECK (o.back() == EffectsChain::kDist);

    preset::Preset old;
    REQUIRE (preset::fromJson (R"({"format":"autosynth-preset","version":1,"name":"Old","parameters":{"reverb_enable":true}})", old).ok);
    CHECK (ai::effectOrder (old.values) == std::vector<int> { 0, 1, 2, 3, 4, 5, 6, 7, 8 });
}

TEST_CASE ("effect order: the AI reads it and can change it", "[fx][order][ai]")
{
    ai::PatchToolbox box (preset::defaultValues());
    auto r = juce::JSON::parse (box.execute ("get_patch", juce::var()).result);
    CHECK (r.getProperty ("effect_order", {}).isVoid());  // default order: not listed

    const auto set = box.execute ("set_parameters", juce::JSON::parse (R"({"values":{"fxorder_reverb":1,"fxorder_dist":2}})"));
    CHECK (! set.isError);
    r = juce::JSON::parse (box.execute ("get_patch", juce::var()).result);
    CHECK (r.getProperty ("effect_order", {}).toString().startsWith ("Reverb > Distortion > Compressor"));

    const auto prompt = ai::buildSystemPrompt();
    CHECK (prompt.contains ("## Effect Order"));
    CHECK (prompt.contains ("fxorder_reverb: def 9"));
    CHECK (prompt.contains ("flanger_feedback: "));
    CHECK (prompt.contains ("Blend 12"));
    CHECK (prompt.length() < 30000);
}

TEST_CASE ("the FX strip lists every effect with its order parameter", "[ui][fx][order]")
{
    const auto layout = ui::buildMainLayout();
    REQUIRE (layout.effects.size() == (size_t) kNumEffects);
    for (size_t e = 0; e < layout.effects.size(); ++e)
    {
        CHECK (layout.effects[e].orderParam == idx (("fxorder_" + choices::effects()[e].id).c_str()));
        CHECK (layout.effects[e].enableParam >= 0);
    }
    // Filter panels carry Blend, with Spread shown for the Notch Spread type.
    bool found = false;
    for (const auto& slot : layout.filters[0].slots)
        if (slot.param == idx ("filter1_blend"))
        {
            found = true;
            CHECK (slot.altParam == idx ("filter1_spread"));
            CHECK (slot.altWhenValue == (int) choiceIndex ("filter1_type", "Notch Spread"));
        }
    CHECK (found);
    // Flanger rate switches to the division while synced.
    for (const auto& slot : layout.effects[(size_t) EffectsChain::kFlanger].slots)
        if (slot.param == idx ("flanger_rate"))
            CHECK (slot.altParam == idx ("flanger_division"));
}

//==============================================================================
TEST_CASE ("preset favourites and authors round-trip", "[ui][presets][favourites]")
{
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("autosynth-batch2-favourites");
    dir.deleteRecursively();
    {
        ui::PresetStore store (dir);
        REQUIRE (! store.all().empty());
        const auto factoryName = store.all().front().name;
        CHECK (store.all().front().author == "autoSynth");

        juce::String error;
        auto values = preset::defaultValues();
        REQUIRE (store.save ("Mine", values, ui::PresetSource::User, {}, error, "Zeta Quill") >= 0);
        REQUIRE (store.save ("Theirs", values, ui::PresetSource::Claude, "Made by the AI.", error) >= 0);
        CHECK (store.all()[(size_t) store.indexOf ("Mine")].author == "Zeta Quill");
        CHECK (store.all()[(size_t) store.indexOf ("Theirs")].author == "Claude");

        store.setFavourite (factoryName, true);
        store.setFavourite ("Mine", true);
        store.setFavourite ("Mine", false);
        store.setFavourite ("Theirs", true);
        CHECK (store.numFavourites() == 2);

        ui::PresetStore::Filter f;
        f.favouritesOnly = true;
        CHECK (store.filter (f).size() == 2);
        f.query = "zeta";  // authors are searchable
        CHECK (store.filter (f).empty());
        f.favouritesOnly = false;
        CHECK (store.filter (f).size() == 1);
    }
    {
        ui::PresetStore again (dir);  // a new session sees the same favourites and authors
        CHECK (again.numFavourites() == 2);
        CHECK (again.isFavourite ("Theirs"));
        CHECK (! again.isFavourite ("Mine"));
        CHECK (again.all()[(size_t) again.indexOf ("Mine")].author == "Zeta Quill");
        const auto json = again.all()[(size_t) again.indexOf ("Theirs")].json;
        CHECK (juce::JSON::parse (json)["meta"]["author"].toString() == "Claude");
        // The preset still loads as a normal preset.
        preset::Preset p;
        CHECK (preset::fromJson (json, p).ok);
    }
    dir.deleteRecursively();
}

//==============================================================================
TEST_CASE ("MIDI learn maps a controller, forgets it and survives the plugin state", "[midi][learn]")
{
    juce::ScopedJuceInitialiser_GUI gui;
    AutoSynthProcessor proc;
    proc.prepareToPlay (kRate, kBlock);
    juce::AudioBuffer<float> buffer (2, kBlock);
    auto send = [&] (int cc, int value)
    {
        juce::MidiBuffer m;
        m.addEvent (juce::MidiMessage::controllerEvent (1, cc, value), 0);
        proc.processBlock (buffer, m);
    };
    const int cutoff = idx ("filter1_cutoff");
    const auto& spec = parameterList()[(size_t) cutoff];

    // A CC with nothing learned changes nothing.
    const float before = proc.getParameterValue ("filter1_cutoff");
    send (21, 0);
    CHECK (proc.getParameterValue ("filter1_cutoff") == before);

    // The on-screen keyboard's notes do not end learning.
    proc.startMidiLearn (cutoff);
    proc.getKeyboardState().noteOn (1, 60, 0.8f);
    juce::MidiBuffer none;
    proc.processBlock (buffer, none);
    CHECK (proc.getMidiLearnTarget() == cutoff);
    proc.getKeyboardState().noteOff (1, 60, 0.0f);

    // The next CC is learned and moves the parameter over its range.
    send (21, 127);
    CHECK (proc.getMidiLearnTarget() == -1);
    CHECK (proc.getMidiCcFor (cutoff) == 21);
    CHECK (proc.getParameterValue ("filter1_cutoff") == Approx (spec.max));
    send (21, 0);
    CHECK (proc.getParameterValue ("filter1_cutoff") == Approx (spec.min));
    send (21, 64);
    CHECK (proc.getParameterValue ("filter1_cutoff") == Approx (spec.fromNormalised (64.0f / 127.0f)).epsilon (1.0e-4));
    proc.flushMidiLearnUpdates();  // tells the host; the value stays
    CHECK (proc.getParameterValue ("filter1_cutoff") == Approx (spec.fromNormalised (64.0f / 127.0f)).epsilon (1.0e-4));

    // Learning another CC for the same parameter replaces the old one; a CC drives one parameter.
    proc.startMidiLearn (cutoff);
    send (22, 10);
    CHECK (proc.getMidiCcFor (cutoff) == 22);
    CHECK (proc.getMidiMappedParam (21) == -1);
    const int mix = idx ("filter1_mix");
    proc.startMidiLearn (mix);
    send (22, 127);
    CHECK (proc.getMidiMappedParam (22) == mix);
    CHECK (proc.getMidiCcFor (cutoff) == -1);
    CHECK (proc.getParameterValue ("filter1_mix") == Approx (1.0f));

    // Toggles and menus are learnable too.
    proc.startMidiLearn (idx ("reverb_enable"));
    send (23, 127);
    CHECK (proc.getParameterValue ("reverb_enable") == 1.0f);
    send (23, 0);
    CHECK (proc.getParameterValue ("reverb_enable") == 0.0f);

    // Channel mode messages (CC 120+) are never learned.
    proc.startMidiLearn (cutoff);
    send (123, 0);
    CHECK (proc.getMidiLearnTarget() == cutoff);
    proc.cancelMidiLearn();

    // State round-trip.
    juce::MemoryBlock state;
    proc.getStateInformation (state);
    AutoSynthProcessor other;
    other.setStateInformation (state.getData(), (int) state.getSize());
    CHECK (other.getMidiMappedParam (22) == mix);
    CHECK (other.getMidiMappedParam (23) == idx ("reverb_enable"));
    CHECK (other.getMidiCcFor (cutoff) == -1);

    // Forget.
    proc.forgetMidi (mix);
    CHECK (proc.getMidiMappedParam (22) == -1);
    const float mixNow = proc.getParameterValue ("filter1_mix");
    send (22, 0);
    CHECK (proc.getParameterValue ("filter1_mix") == mixNow);

    // Presets do not carry the map.
    CHECK (! proc.getPresetJson().contains ("midi_map"));
}

//==============================================================================
TEST_CASE ("scope FIFO: the audio thread copies the output without allocating", "[scope][realtime]")
{
    using namespace alloc_tracking;
    AutoSynthProcessor proc;
    proc.prepareToPlay (kRate, kBlock);
    juce::AudioBuffer<float> buffer (2, kBlock);
    juce::MidiBuffer midi;
    midi.ensureSize (1024);

    // Off: nothing is written.
    proc.processBlock (buffer, midi);
    static float out[AutoSynthProcessor::kScopeFifoSize];
    CHECK (proc.readScope (out, AutoSynthProcessor::kScopeFifoSize) == 0);

    proc.setScopeEnabled (true);
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
    proc.processBlock (buffer, midi);  // warm up
    midi.clear();
    proc.readScope (out, AutoSynthProcessor::kScopeFifoSize);

    allocationCount = 0;
    trackAllocations = true;
    for (int b = 0; b < 64; ++b)  // 16384 samples: more than the FIFO holds, so it also overflows
        proc.processBlock (buffer, midi);
    trackAllocations = false;
    CHECK (allocationCount.load() == 0);

    // The FIFO holds the oldest samples up to its size, then drops; what it holds is the mono sum.
    const int got = proc.readScope (out, AutoSynthProcessor::kScopeFifoSize);
    CHECK (got == AutoSynthProcessor::kScopeFifoSize - 1);
    double energy = 0.0;
    for (int i = 0; i < got; ++i)
        energy += (double) out[i] * out[i];
    CHECK (energy > 0.0);
    // The last block written equals the mono sum of the output (checked on a fresh block).
    proc.processBlock (buffer, midi);
    const int n = proc.readScope (out, kBlock);
    REQUIRE (n == kBlock);
    for (int i = 0; i < n; ++i)
        CHECK (out[i] == Approx (0.5f * (buffer.getSample (0, i) + buffer.getSample (1, i))).margin (1.0e-6));
}

//==============================================================================
TEST_CASE ("batch 2 features do not allocate on the audio thread", "[engine][realtime]")
{
    using namespace alloc_tracking;
    AutoSynthProcessor proc;
    proc.prepareToPlay (kRate, kBlock);
    for (const auto& [id, v] : std::initializer_list<std::pair<const char*, float>> {
             { "flanger_enable", 1.0f }, { "flanger_sync", 1.0f }, { "filterfx_enable", 1.0f }, { "dist_enable", 1.0f },
             { "fxorder_dist", 5.0f }, { "filter1_enable", 1.0f }, { "filter1_blend", 0.3f }, { "filter2_enable", 1.0f } })
        proc.setParameterValue (id, v);
    proc.setParameterValue ("filter1_type", choiceIndex ("filter1_type", "Blend 24"));
    proc.setParameterValue ("filter2_type", choiceIndex ("filter2_type", "Notch Spread"));
    proc.setParameterValue ("filterfx_type", choiceIndex ("filterfx_type", "Blend 12"));
    proc.setScopeEnabled (true);
    proc.setMidiMapping (30, idx ("filterfx_cutoff"));

    juce::AudioBuffer<float> buffer (2, kBlock);
    juce::MidiBuffer start, mapped, learn;
    start.addEvent (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100), 0);
    proc.processBlock (buffer, start);
    mapped.addEvent (juce::MidiMessage::controllerEvent (1, 30, 40), 10);
    learn.addEvent (juce::MidiMessage::controllerEvent (1, 31, 40), 20);

    static float scratch[AutoSynthProcessor::kScopeFifoSize];
    allocationCount = 0;
    trackAllocations = true;
    for (int b = 0; b < 40; ++b)
    {
        if (b == 20)
            proc.startMidiLearn (idx ("flanger_depth"));
        proc.processBlock (buffer, b < 20 ? mapped : learn);
        if (b == 10)
            *proc.getState().getRawParameterValue ("fxorder_reverb") = 1.0f;  // reorder while playing
        proc.readScope (scratch, AutoSynthProcessor::kScopeFifoSize);
    }
    trackAllocations = false;
    CHECK (allocationCount.load() == 0);
    CHECK (proc.getMidiMappedParam (31) == idx ("flanger_depth"));
}
