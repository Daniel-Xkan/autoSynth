#include "dsp/UserWavetable.h"
#include "dsp/Wavetable.h"
#include "plugin/PluginProcessor.h"

#include "AllocTracking.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <new>

using namespace autosynth;

//==============================================================================
// Allocation tracking: counts operator new calls while `trackAllocations` is set,
// so we can check the audio callback never allocates.
namespace alloc_tracking
{
std::atomic<bool> trackAllocations { false };
std::atomic<int> allocationCount { 0 };
} // namespace alloc_tracking
using namespace alloc_tracking;

void* operator new (std::size_t size)
{
    if (trackAllocations.load (std::memory_order_relaxed))
        allocationCount.fetch_add (1, std::memory_order_relaxed);
    if (void* p = std::malloc (size == 0 ? 1 : size))
        return p;
    throw std::bad_alloc();
}
void* operator new[] (std::size_t size) { return operator new (size); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }

namespace
{
constexpr double kSampleRate = 48000.0;
constexpr int kBlock = 512;

struct Stats
{
    float peak = 0.0f;
    double rms = 0.0;
    bool finite = true;
    float maxStep = 0.0f;
};

struct Harness
{
    AutoSynthProcessor proc;
    juce::AudioBuffer<float> buffer { 2, kBlock };
    float last[2] {};

    Harness() { proc.prepareToPlay (kSampleRate, kBlock); }

    void set (const char* id, float v) { proc.setParameterValue (id, v); }
    void setChoice (const char* id, const char* text)
    {
        const auto& s = parameterList()[(size_t) findParamIndex (id)];
        for (size_t i = 0; i < s.choices.size(); ++i)
            if (s.choices[i] == text)
            {
                set (id, (float) i);
                return;
            }
        FAIL ("unknown choice " << text << " for " << id);
    }

    // Renders `seconds` of audio, sending `midi` at the start of the first block.
    Stats render (double seconds, juce::MidiBuffer midi = {})
    {
        Stats s;
        double sumSq = 0.0;
        long count = 0;
        const int blocks = (int) std::ceil (seconds * kSampleRate / kBlock);
        for (int b = 0; b < blocks; ++b)
        {
            buffer.clear();
            proc.processBlock (buffer, midi);
            midi.clear();
            for (int c = 0; c < 2; ++c)
            {
                const float* d = buffer.getReadPointer (c);
                for (int i = 0; i < kBlock; ++i)
                {
                    const float x = d[i];
                    if (! std::isfinite (x))
                        s.finite = false;
                    s.peak = std::max (s.peak, std::abs (x));
                    s.maxStep = std::max (s.maxStep, std::abs (x - last[c]));
                    last[c] = x;
                    sumSq += (double) x * x;
                    ++count;
                }
            }
        }
        s.rms = std::sqrt (sumSq / (double) std::max (1L, count));
        return s;
    }

    static juce::MidiBuffer noteOn (int note, int velocity = 100)
    {
        juce::MidiBuffer m;
        m.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) velocity), 0);
        return m;
    }
    static juce::MidiBuffer noteOff (int note)
    {
        juce::MidiBuffer m;
        m.addEvent (juce::MidiMessage::noteOff (1, note), 0);
        return m;
    }
};
} // namespace

//==============================================================================
TEST_CASE ("silence without notes", "[engine]")
{
    Harness h;
    const auto s = h.render (0.2);
    CHECK (s.finite);
    CHECK (s.peak == 0.0f);
}

TEST_CASE ("rendering a note produces non-silent, finite audio that stops after release", "[engine][smoke]")
{
    Harness h;
    const auto playing = h.render (0.5, Harness::noteOn (60));
    CHECK (playing.finite);
    CHECK (playing.rms > 0.01);
    CHECK (playing.peak < 4.0f);

    h.render (1.5, Harness::noteOff (60));  // default release is 0.3 s
    const auto after = h.render (0.2);
    CHECK (after.finite);
    CHECK (after.peak < 1.0e-4f);
}

TEST_CASE ("wavetables are band-limited and normalised", "[engine][wavetable]")
{
    const auto& bank = WavetableBank::get();
    REQUIRE (bank.numTables() == (int) choices::wavetables().size() - 1);  // the last choice is "User"
    for (int t = 0; t < bank.numTables(); ++t)
        for (int f = 0; f < WavetableBank::kNumFrames; f += 7)
        {
            const float* d = bank.frame (t, 0, f);
            float peak = 0.0f;
            for (int i = 0; i < WavetableBank::kFrameSize; ++i)
                peak = std::max (peak, std::abs (d[i]));
            INFO ("table " << t << " frame " << f);
            CHECK (peak > 0.5f);
            CHECK (peak < 1.01f);
        }
    // Top mip level keeps only the fundamental: a sine-like wave with small sample-to-sample steps.
    CHECK (WavetableBank::levelForIncrement (440.0f / 48000.0f) > 0);
    CHECK (WavetableBank::levelForIncrement (1.0f / 48000.0f) == 0);
}

TEST_CASE ("every wavetable, warp mode and filter type renders finite audio", "[engine]")
{
    const auto& specs = parameterList();
    const auto& tables = specs[(size_t) findParamIndex ("osc1_wavetable")].choices;
    const auto& warps = specs[(size_t) findParamIndex ("osc1_warp_mode")].choices;
    const auto& filters = specs[(size_t) findParamIndex ("filter1_type")].choices;

    for (size_t w = 0; w < warps.size(); ++w)
    {
        Harness h;
        h.set ("osc1_wavetable", (float) (w % tables.size()));
        h.set ("osc1_warp_mode", (float) w);
        h.set ("osc1_warp_amount", 0.7f);
        h.set ("osc1_position", 0.6f);
        h.set ("filter1_type", (float) (w % filters.size()));
        const auto s = h.render (0.25, Harness::noteOn (48 + (int) w * 5));
        INFO ("warp " << warps[w]);
        CHECK (s.finite);
        CHECK (s.rms > 1.0e-3);
    }

    for (size_t f = 0; f < filters.size(); ++f)
    {
        Harness h;
        h.set ("filter1_type", (float) f);
        h.set ("filter1_resonance", 0.9f);
        h.set ("filter1_drive", 12.0f);
        h.set ("filter1_cutoff", 800.0f);
        h.set ("noise_enable", 1.0f);
        const auto s = h.render (0.3, Harness::noteOn (60));
        INFO ("filter " << filters[f]);
        CHECK (s.finite);
        CHECK (s.rms > 1.0e-4);
        CHECK (s.peak < 20.0f);
    }

    for (size_t t = 0; t < tables.size(); ++t)
    {
        Harness h;
        h.set ("osc1_wavetable", (float) t);
        h.set ("osc1_position", 1.0f);
        const auto s = h.render (0.1, Harness::noteOn (96));
        INFO ("table " << tables[t]);
        CHECK (s.finite);
        CHECK (s.rms > 1.0e-3);
    }
}

TEST_CASE ("full patch: all oscillators, max unison, both filters in series, all effects, mod matrix", "[engine]")
{
    Harness h;
    for (int i = 1; i <= kNumOscillators; ++i)
    {
        const auto o = "osc" + std::to_string (i) + "_";
        h.set ((o + "enable").c_str(), 1.0f);
        h.set ((o + "unison_voices").c_str(), (float) kMaxUnison);
        h.set ((o + "unison_detune").c_str(), 0.5f);
    }
    h.set ("osc2_destination", 1.0f);
    h.set ("osc3_destination", 3.0f);
    h.set ("sub_enable", 1.0f);
    h.set ("noise_enable", 1.0f);
    h.set ("filter2_enable", 1.0f);
    h.setChoice ("filter_routing", "Series");
    for (const char* fx : { "dist", "comp", "chorus", "phaser", "eq", "delay", "reverb" })
        h.set ((std::string (fx) + "_enable").c_str(), 1.0f);
    h.setChoice ("mod1_source", "LFO 1");
    h.setChoice ("mod1_destination", "filter1_cutoff");
    h.set ("mod1_amount", 0.5f);
    h.setChoice ("mod2_source", "Env 2");
    h.setChoice ("mod2_destination", "osc1_position");
    h.set ("mod2_amount", 0.8f);
    h.setChoice ("mod3_source", "LFO 2");
    h.setChoice ("mod3_destination", "delay_mix");
    h.set ("mod3_amount", 0.3f);
    h.setChoice ("mod4_source", "Macro 1");
    h.setChoice ("mod4_destination", "reverb_mix");
    h.set ("mod4_amount", 1.0f);
    h.set ("macro1", 0.7f);

    juce::MidiBuffer chord;
    for (int n : { 48, 52, 55, 59, 62, 64, 67, 71 })
        chord.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100), 0);
    const auto s = h.render (1.0, chord);
    CHECK (s.finite);
    CHECK (s.rms > 0.01);
    CHECK (s.peak < 20.0f);
}

TEST_CASE ("mod matrix changes the sound", "[engine][mod]")
{
    auto rmsWith = [] (float amount)
    {
        Harness h;
        h.setChoice ("mod1_source", "Velocity");
        h.setChoice ("mod1_destination", "osc1_level");
        h.set ("mod1_amount", amount);
        h.set ("osc1_level", 0.5f);
        return h.render (0.3, Harness::noteOn (60, 127)).rms;
    };
    const double none = rmsWith (0.0f);
    const double up = rmsWith (0.5f);
    const double down = rmsWith (-0.5f);
    CHECK (up > none * 1.3);
    CHECK (down < none * 0.5);
}

TEST_CASE ("polyphony limit and mono mode", "[engine][voices]")
{
    {
        Harness h;
        h.set ("polyphony", 4.0f);
        juce::MidiBuffer chord;
        for (int n = 0; n < 8; ++n)
            chord.addEvent (juce::MidiMessage::noteOn (1, 48 + n, (juce::uint8) 100), 0);
        const auto s = h.render (0.2, chord);
        CHECK (s.finite);
        CHECK (s.rms > 0.01);
    }
    {
        Harness h;
        h.setChoice ("voice_mode", "Legato");
        h.set ("glide_time", 0.2f);
        h.render (0.2, Harness::noteOn (48));
        const auto s = h.render (0.3, Harness::noteOn (60));
        CHECK (s.finite);
        CHECK (s.rms > 0.01);
    }
}

TEST_CASE ("pitch bend, mod wheel, sustain pedal and all-notes-off", "[engine][midi]")
{
    Harness h;
    juce::MidiBuffer m;
    m.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
    m.addEvent (juce::MidiMessage::pitchWheel (1, 12000), 10);
    m.addEvent (juce::MidiMessage::controllerEvent (1, 1, 100), 20);
    m.addEvent (juce::MidiMessage::controllerEvent (1, 64, 127), 30);
    m.addEvent (juce::MidiMessage::noteOff (1, 60), 40);
    h.render (0.3, m);
    // Sustain pedal holds the note.
    CHECK (h.render (0.5).rms > 0.01);
    juce::MidiBuffer up;
    up.addEvent (juce::MidiMessage::controllerEvent (1, 64, 0), 0);
    h.render (1.5, up);
    CHECK (h.render (0.1).peak < 1.0e-4f);
}

TEST_CASE ("parameter changes are smoothed", "[engine][smoothing]")
{
    Harness h;
    h.render (0.3, Harness::noteOn (60));
    const auto before = h.render (0.05);

    // Jump many parameters at once, like the AI will. The default oscillator is a sine,
    // so an unsmoothed gain jump would show up as a step far larger than the sine's slope.
    h.set ("master_volume", 6.0f);   // +12 dB
    h.set ("filter1_cutoff", 20000.0f);
    h.set ("osc1_level", 1.0f);
    h.set ("osc1_pan", -1.0f);
    h.set ("filter1_drive", 0.0f);
    const auto after = h.render (0.05);
    CHECK (after.finite);
    CHECK (after.peak > before.peak * 2.0f);  // the change did happen
    // Steady-state slope grows ~4-6x with the gain; a click would be much larger.
    CHECK (after.maxStep < 8.0f * before.maxStep);
}

TEST_CASE ("processBlock does not allocate", "[engine][realtime]")
{
    Harness h;
    h.set ("osc1_unison_voices", 8.0f);
    h.set ("osc2_enable", 1.0f);
    for (const char* fx : { "dist", "comp", "chorus", "phaser", "eq", "delay", "reverb" })
        h.set ((std::string (fx) + "_enable").c_str(), 1.0f);
    h.setChoice ("mod1_source", "LFO 1");
    h.setChoice ("mod1_destination", "filter1_cutoff");
    h.set ("mod1_amount", 0.4f);

    juce::MidiBuffer m;
    for (int n : { 48, 55, 60, 64 })
        m.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 90), 7);
    m.addEvent (juce::MidiMessage::pitchWheel (1, 9000), 100);
    m.addEvent (juce::MidiMessage::noteOff (1, 55), 300);
    juce::MidiBuffer empty;
    h.render (0.05);  // warm up

    // Self-check that the counter works.
    allocationCount = 0;
    trackAllocations = true;
    int* volatile probe = new int (1);  // volatile: stops the compiler eliding the allocation
    delete probe;
    trackAllocations = false;
    REQUIRE (allocationCount.load() == 1);

    allocationCount = 0;
    trackAllocations = true;
    h.proc.processBlock (h.buffer, m);
    for (int i = 0; i < 20; ++i)
        h.proc.processBlock (h.buffer, empty);
    trackAllocations = false;
    CHECK (allocationCount.load() == 0);
}

TEST_CASE ("processBlock does not allocate with oversampling, per-voice modulation and user wavetables", "[engine][realtime]")
{
    Harness h;
    std::vector<float> frames;
    for (int f = 0; f < 4; ++f)
        for (int i = 0; i < 2048; ++i)
            frames.push_back (std::sin (6.2831853f * (float) i / 2048.0f * (float) (1 + f)));
    auto table = wavetable_import::fromSamples (frames.data(), (int) frames.size(), 2048, "Test").data;
    REQUIRE (h.proc.setUserWavetable (0, table));
    h.setChoice ("osc1_wavetable", "User");
    h.set ("osc1_unison_voices", 4.0f);
    h.setChoice ("oversampling", "4x");
    h.set ("dist_enable", 1.0f);
    h.setChoice ("dist_mode", "Per Voice");
    h.set ("reverb_enable", 1.0f);
    h.set ("noise_enable", 1.0f);
    h.setChoice ("noise_type", "Pink");
    h.setChoice ("lfo1_mode", "Free");
    h.setChoice ("mod1_source", "Env 2");
    h.setChoice ("mod1_destination", "dist_drive");
    h.set ("mod1_amount", 0.5f);
    h.setChoice ("mod2_source", "Velocity");
    h.setChoice ("mod2_destination", "lfo1_rate");
    h.set ("mod2_amount", 0.5f);
    h.setChoice ("mod3_source", "Env 2");
    h.setChoice ("mod3_destination", "master_volume");
    h.set ("mod3_amount", -0.2f);
    h.setChoice ("mod4_source", "Velocity");
    h.setChoice ("mod4_destination", "reverb_mix");
    h.set ("mod4_amount", 0.3f);
    h.setChoice ("mod5_source", "LFO 1");
    h.setChoice ("mod5_destination", "osc1_position");
    h.set ("mod5_amount", 0.5f);

    juce::MidiBuffer m;
    for (int n : { 48, 55, 60, 64 })
        m.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 90), 7);
    juce::MidiBuffer empty;
    h.render (0.05);  // warm up

    for (int round = 0; round < 3; ++round)
    {
        // Message thread: swap the table (allocates here, which is fine) ...
        table.name = "Swap " + juce::String (round);
        if (round == 2)
            h.proc.clearUserWavetable (0);
        else
            REQUIRE (h.proc.setUserWavetable (0, table));
        if (round == 1)
        {
            h.setChoice ("oversampling", "2x");
            h.setChoice ("dist_mode", "Global");
        }

        // ... audio thread: picking it up and rendering must not allocate.
        allocationCount = 0;
        trackAllocations = true;
        h.proc.processBlock (h.buffer, round == 0 ? m : empty);
        for (int i = 0; i < 10; ++i)
            h.proc.processBlock (h.buffer, empty);
        trackAllocations = false;
        INFO ("round " << round);
        CHECK (allocationCount.load() == 0);
    }
}

TEST_CASE ("random patches render finite audio", "[engine][fuzz]")
{
    const auto& list = parameterList();
    for (int seed = 1; seed <= 120; ++seed)
    {
        Harness h;
        juce::Random rng (seed);
        for (const auto& s : list)
            h.set (s.id.c_str(), s.fromNormalised (rng.nextFloat()));
        h.set ("master_volume", -12.0f);

        juce::MidiBuffer m;
        for (int k = 0; k < 4; ++k)
            m.addEvent (juce::MidiMessage::noteOn (1, 24 + rng.nextInt (90), (juce::uint8) (1 + rng.nextInt (126))), rng.nextInt (kBlock));
        m.addEvent (juce::MidiMessage::pitchWheel (1, rng.nextInt (16384)), rng.nextInt (kBlock));
        const auto s = h.render (0.3, m);
        INFO ("seed " << seed);
        CHECK (s.finite);
        CHECK (s.peak < 100.0f);
    }
}

TEST_CASE ("random automation of every parameter while notes play stays finite", "[engine][fuzz]")
{
    const auto& list = parameterList();
    Harness h;
    juce::Random rng (7);
    juce::MidiBuffer chord;
    for (int n : { 36, 60, 67, 84, 108 })
        chord.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100), 0);
    h.render (0.05, chord);
    for (int block = 0; block < 300; ++block)
    {
        for (int k = 0; k < 20; ++k)
        {
            const auto& s = list[(size_t) rng.nextInt ((int) list.size())];
            if (s.id != "master_volume")
                h.set (s.id.c_str(), s.fromNormalised (rng.nextFloat()));
        }
        juce::MidiBuffer m;
        if (block % 25 == 0)
            m.addEvent (juce::MidiMessage::noteOn (1, rng.nextInt (128), (juce::uint8) (1 + rng.nextInt (126))), rng.nextInt (kBlock));
        const auto s = h.render (kBlock / kSampleRate, m);
        INFO ("block " << block);
        REQUIRE (s.finite);
    }
}

TEST_CASE ("notes from the on-screen keyboard state reach the engine", "[engine][midi][keyboard]")
{
    Harness h;
    CHECK (h.render (0.1).peak == 0.0f);

    auto& keys = h.proc.getKeyboardState();
    keys.noteOn (1, 60, 0.8f);  // message thread, as MidiKeyboardComponent does
    const auto held = h.render (0.3);
    CHECK (held.finite);
    CHECK (held.peak > 0.05f);
    CHECK (held.rms > 0.005);

    keys.noteOff (1, 60, 0.0f);
    h.render (3.0);  // release tail
    CHECK (h.render (0.1).peak < 1.0e-4f);

    // Host MIDI and the keyboard in the same block both play.
    keys.noteOn (1, 48, 0.8f);
    const auto both = h.render (0.2, Harness::noteOn (67));
    CHECK (both.peak > 0.05f);
    keys.allNotesOff (1);
}

TEST_CASE ("processBlock does not allocate with on-screen keyboard notes", "[engine][realtime][keyboard]")
{
    Harness h;
    h.set ("osc1_unison_voices", 4.0f);
    h.render (0.05);  // warm up

    auto& keys = h.proc.getKeyboardState();
    juce::MidiBuffer host;
    host.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 90), 3);
    host.addEvent (juce::MidiMessage::noteOff (1, 64), 400);
    juce::MidiBuffer empty;

    for (int round = 0; round < 3; ++round)
    {
        // Message thread: the keyboard queues notes (allocation there is fine).
        for (int n : { 48, 55, 60 })
            keys.noteOn (1, n + round, 0.8f);

        allocationCount = 0;
        trackAllocations = true;
        h.proc.processBlock (h.buffer, host);
        for (int i = 0; i < 10; ++i)
            h.proc.processBlock (h.buffer, empty);
        trackAllocations = false;
        CHECK (allocationCount.load() == 0);

        keys.allNotesOff (1);
        allocationCount = 0;
        trackAllocations = true;
        h.proc.processBlock (h.buffer, empty);
        trackAllocations = false;
        CHECK (allocationCount.load() == 0);
    }
}
