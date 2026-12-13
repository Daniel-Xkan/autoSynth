// Behavioural tests for the synth features added in batch 1 of the feature-gap work:
// DAHDSR envelopes with per-stage curves, LFO trigger modes / delay / smooth, unison stack
// styles and detune power, the Formant and Pulse warps, distortion types and its filter, EQ
// band modes, glide slope and octave scaling, voice priority, and the 64-slot mod matrix with
// Scaled by, Curve, Bipolar and the new sources (Note in Octave, Stereo, Slide, Lift).

#include "ai/PatchTools.h"
#include "dsp/Distortion.h"
#include "effects/EffectsChain.h"
#include "engine/SynthEngine.h"
#include "preset/Preset.h"
#include "ui/ModRoutes.h"

#include "AllocTracking.h"

#include <juce_dsp/juce_dsp.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <set>

using namespace autosynth;
using Catch::Approx;

namespace
{
constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

// The engine on its own, with parameters set by id (choices by their text) and applied at once.
struct Eng
{
    SynthEngine e;
    juce::AudioBuffer<float> buffer { 2, kBlock };
    juce::MidiBuffer pending;

    Eng()
    {
        e.prepare (kRate, kBlock);
        set ("osc1_phase_random", 0.0f);
        set ("filter1_enable", 0.0f);
        set ("oversampling", 0.0f);  // 1x: exact sample counts for the timing tests
        e.snapToTargets();
    }

    void set (const std::string& id, float v)
    {
        const int i = findParamIndex (id);
        REQUIRE (i >= 0);
        e.setParameter (i, v);
        e.snapToTargets();
    }

    void setChoice (const std::string& id, const std::string& text)
    {
        const int i = findParamIndex (id);
        REQUIRE (i >= 0);
        const auto& c = parameterList()[(size_t) i].choices;
        const auto it = std::find (c.begin(), c.end(), text);
        REQUIRE (it != c.end());
        set (id, (float) (it - c.begin()));
    }

    void route (int slot, const std::string& source, const std::string& destination, float amount)
    {
        const auto m = "mod" + std::to_string (slot) + "_";
        setChoice (m + "source", source);
        setChoice (m + "destination", destination);
        set (m + "amount", amount);
    }

    void noteOn (int note, int velocity = 100) { pending.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) velocity), 0); }
    void noteOff (int note, int velocity = 0)
    {
        pending.addEvent (juce::MidiMessage::noteOff (1, note, (juce::uint8) velocity), 0);
    }
    void cc (int number, int value) { pending.addEvent (juce::MidiMessage::controllerEvent (1, number, value), 0); }

    // Renders without keeping the output (allocation-free, for the real-time test).
    void run (int samples)
    {
        for (int pos = 0; pos < samples; pos += kBlock)
        {
            e.process (buffer, pending);
            pending.clear();
        }
    }

    // Renders `samples` samples; returns the left channel (right into *right).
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

    const Voice* voiceFor (int note) const
    {
        for (int v = 0; v < kMaxPolyphony; ++v)
            if (e.getVoice (v).isActive() && e.getVoice (v).getNote() == note)
                return &e.getVoice (v);
        return nullptr;
    }

    std::multiset<int> soundingNotes() const
    {
        std::multiset<int> s;
        for (int v = 0; v < kMaxPolyphony; ++v)
            if (e.getVoice (v).isActive() && ! e.getVoice (v).isReleasing())
                s.insert (e.getVoice (v).getNote());
        return s;
    }
};

double rms (const std::vector<float>& x, size_t from = 0, size_t to = 0)
{
    to = to == 0 ? x.size() : to;
    double s = 0.0;
    for (size_t i = from; i < to; ++i)
        s += (double) x[i] * x[i];
    return std::sqrt (s / (double) std::max<size_t> (1, to - from));
}

// Amplitude of frequency f in x (Goertzel over a Hann window).
double toneLevel (const std::vector<float>& x, double f, size_t from = 0)
{
    const size_t n = x.size() - from;
    const double w = 2.0 * std::cos (2.0 * juce::MathConstants<double>::pi * f / kRate);
    double s1 = 0.0, s2 = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        const double hann = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * (double) i / (double) (n - 1));
        const double s = x[from + i] * hann + w * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    return std::sqrt (std::max (0.0, s1 * s1 + s2 * s2 - w * s1 * s2)) / (double) n * 4.0;
}

double hz (double note) { return 440.0 * std::pow (2.0, (note - 69.0) / 12.0); }

int destinationIndex (const char* id)
{
    const auto& d = choices::modDestinations();
    return (int) (std::find (d.begin(), d.end(), id) - d.begin());
}

// Energy outside the harmonics of f0 relative to the harmonics (dB), 20 Hz..18 kHz.
double aliasingDb (const std::vector<float>& x, double f0)
{
    constexpr int order = 14, size = 1 << order;
    REQUIRE ((int) x.size() >= size);
    juce::dsp::FFT fft (order);
    std::vector<float> data ((size_t) size * 2, 0.0f);
    for (int i = 0; i < size; ++i)
    {
        const double t = 2.0 * juce::MathConstants<double>::pi * i / (size - 1);
        const double w = 0.35875 - 0.48829 * std::cos (t) + 0.14128 * std::cos (2 * t) - 0.01168 * std::cos (3 * t);
        data[(size_t) i] = (float) (x[x.size() - (size_t) size + (size_t) i] * w);
    }
    fft.performFrequencyOnlyForwardTransform (data.data(), true);
    const double binHz = kRate / size;
    double harmonic = 0.0, other = 0.0;
    for (int b = (int) (20.0 / binHz); b < (int) (18000.0 / binHz); ++b)
    {
        const double f = b * binHz;
        const double k = std::max (1.0, std::round (f / f0));
        const double power = (double) data[(size_t) b] * data[(size_t) b];
        (std::abs (f - k * f0) <= 6.0 * binHz ? harmonic : other) += power;
    }
    return 10.0 * std::log10 ((other + 1.0e-30) / (harmonic + 1.0e-30));
}
} // namespace

//==============================================================================
TEST_CASE ("DAHDSR envelope: delay, attack, hold, decay and release take their times", "[envelope]")
{
    dsp::Envelope env;
    env.setSampleRate (1000.0f);
    dsp::Envelope::Settings s;
    s.delay = 0.1f;
    s.attack = 0.1f;
    s.hold = 0.1f;
    s.decay = 0.1f;
    s.sustain = 0.5f;
    s.release = 0.1f;
    env.noteOn();

    std::vector<float> y;
    for (int i = 0; i < 500; ++i)
        y.push_back (env.next (s));
    CHECK (y[0] == 0.0f);
    CHECK (y[98] == 0.0f);                       // still in the delay
    CHECK (y[150] == Approx (0.5f).margin (0.02)); // half way up the (linear) attack
    CHECK (y[202] == 1.0f);                      // hold
    CHECK (y[298] == 1.0f);
    CHECK (y[350] == Approx (0.75f).margin (0.02)); // half way down to sustain 0.5
    CHECK (y[450] == Approx (0.5f));             // sustain
    CHECK (env.getStage() == dsp::Envelope::Stage::Sustain);

    env.noteOff();
    int released = 0;
    while (env.isActive() && released < 1000)
    {
        env.next (s);
        ++released;
    }
    CHECK (released == Approx (100).margin (2));

    // Without delay and hold it is the plain ADSR: the attack starts on the first sample.
    dsp::Envelope adsr;
    adsr.setSampleRate (1000.0f);
    dsp::Envelope::Settings a;
    a.attack = 0.01f;
    adsr.noteOn();
    CHECK (adsr.next (a) == Approx (0.1f));
    for (int i = 0; i < 9; ++i)
        adsr.next (a);
    CHECK (adsr.getLevel() == 1.0f);
    CHECK (adsr.getStage() == dsp::Envelope::Stage::Decay);
}

TEST_CASE ("envelope stage curves shape each segment on its own", "[envelope]")
{
    auto midAttack = [] (float attackCurve, float releaseCurve, bool release)
    {
        dsp::Envelope env;
        env.setSampleRate (1000.0f);
        dsp::Envelope::Settings s;
        s.attack = 0.1f;
        s.decay = 0.0f;
        s.sustain = 1.0f;
        s.release = 0.1f;
        s.attackCurve = attackCurve;
        s.releaseCurve = releaseCurve;
        env.noteOn();
        for (int i = 0; i < 50; ++i)
            env.next (s);
        if (! release)
            return env.getLevel();
        for (int i = 0; i < 100; ++i)
            env.next (s);
        env.noteOff();
        for (int i = 0; i < 50; ++i)
            env.next (s);
        return env.getLevel();
    };
    CHECK (midAttack (0.0f, 0.0f, false) == Approx (0.5f).margin (0.02));
    CHECK (midAttack (0.8f, 0.0f, false) > 0.75f);  // fast start
    CHECK (midAttack (-0.8f, 0.0f, false) < 0.25f); // slow swell
    // The release curve does not touch the attack, and vice versa.
    CHECK (midAttack (0.0f, 0.8f, false) == Approx (0.5f).margin (0.02));
    CHECK (midAttack (0.0f, 0.8f, true) < 0.25f);   // falls fast
    CHECK (midAttack (0.0f, -0.8f, true) > 0.75f);  // stays loud
    CHECK (midAttack (0.8f, 0.0f, true) == Approx (0.5f).margin (0.02));
}

TEST_CASE ("envelope delay holds the note silent in the engine", "[envelope][engine]")
{
    Eng a;
    a.set ("env1_delay", 0.1f);
    a.noteOn (60);
    const auto x = a.render (9600);
    CHECK (rms (x, 0, 4600) == 0.0);                 // first 96 ms: nothing
    CHECK (rms (x, 5200, 9600) > 0.05);              // then the note

    Eng b;  // the default (no delay) starts at once
    b.noteOn (60);
    const auto y = b.render (480);
    CHECK (rms (y, 0, 480) > 0.01);
}

//==============================================================================
TEST_CASE ("LFO one-shot plays once and holds its end value", "[lfo]")
{
    dsp::LfoState lfo;
    lfo.reset (0.0f, 1u);
    float v = 0.0f;
    for (int i = 0; i < 30; ++i)  // three cycles' worth
        v = lfo.advanceMode (2 /* saw up */, 0.1f, dsp::kLfoOneShot, 0.0f, true);
    CHECK (v == Approx (1.0f));
    CHECK (lfo.phase == 1.0f);

    // In the engine: a one-shot saw down on LFO 1 ends at -1 and stays there.
    Eng e;
    e.setChoice ("lfo1_mode", "One-shot");
    e.setChoice ("lfo1_shape", "Saw Down");
    e.set ("lfo1_rate", 4.0f);
    e.set ("env1_sustain", 1.0f);
    e.noteOn (60);
    e.render (4800);  // 0.1 s: part way
    const float early = e.voiceFor (60)->getSource (kSrcLfo1);
    CHECK (early < 0.9f);
    CHECK (early > -0.9f);
    e.render (48000);  // 1 s = 4 cycles at 4 Hz
    CHECK (e.voiceFor (60)->getSource (kSrcLfo1) == Approx (-1.0f));
    e.render (4800);
    CHECK (e.voiceFor (60)->getSource (kSrcLfo1) == Approx (-1.0f));
}

TEST_CASE ("LFO sustain and loop modes", "[lfo]")
{
    // Sustain: rises to the hold point (Start Phase), stays while the key is down, finishes on release.
    dsp::LfoState s;
    s.reset (dsp::LfoState::startPhaseFor (dsp::kLfoSustain, 0.4f), 1u);
    CHECK (s.phase == 0.0f);
    for (int i = 0; i < 20; ++i)
        s.advanceMode (2, 0.05f, dsp::kLfoSustain, 0.4f, true);
    CHECK (s.phase == Approx (0.4f));
    for (int i = 0; i < 5; ++i)
        s.advanceMode (2, 0.05f, dsp::kLfoSustain, 0.4f, false);
    CHECK (s.phase == Approx (0.65f));
    for (int i = 0; i < 20; ++i)
        s.advanceMode (2, 0.05f, dsp::kLfoSustain, 0.4f, false);
    CHECK (s.phase == 1.0f);

    // Loop: the first cycle from 0, then only between the loop point and the end.
    dsp::LfoState l;
    l.reset (dsp::LfoState::startPhaseFor (dsp::kLfoLoop, 0.5f), 1u);
    float minPhase = 1.0f;
    for (int i = 0; i < 9; ++i)
        l.advanceMode (2, 0.1f, dsp::kLfoLoop, 0.5f, true);
    CHECK (l.phase == Approx (0.9f));
    for (int i = 0; i < 100; ++i)
    {
        l.advanceMode (2, 0.07f, dsp::kLfoLoop, 0.5f, true);
        minPhase = std::min (minPhase, l.phase);
        CHECK (l.phase < 1.0f);
    }
    CHECK (minPhase >= 0.5f);
}

TEST_CASE ("LFO delay holds the start value, smooth rounds the steps", "[lfo]")
{
    Eng e;
    e.setChoice ("lfo1_shape", "Saw Up");
    e.set ("lfo1_rate", 5.0f);
    e.set ("lfo1_delay", 0.25f);
    e.set ("env1_sustain", 1.0f);
    e.noteOn (60);
    e.render (9600);  // 0.2 s: still in the delay
    CHECK (e.voiceFor (60)->getSource (kSrcLfo1) == Approx (-1.0f));
    e.render (4800);  // 0.3 s: moving
    CHECK (e.voiceFor (60)->getSource (kSrcLfo1) > -0.9f);

    // A square LFO's largest jump between control blocks shrinks with smoothing.
    auto biggestStep = [] (float smooth)
    {
        Eng q;
        q.setChoice ("lfo1_shape", "Square");
        q.set ("lfo1_rate", 2.0f);
        q.set ("lfo1_smooth", smooth);
        q.set ("env1_sustain", 1.0f);
        q.noteOn (60);
        float last = 0.0f, biggest = 0.0f;
        q.render (16);
        last = q.voiceFor (60)->getSource (kSrcLfo1);
        for (int i = 0; i < 3000; ++i)
        {
            q.render (16);
            const float v = q.voiceFor (60)->getSource (kSrcLfo1);
            biggest = std::max (biggest, std::abs (v - last));
            last = v;
        }
        return biggest;
    };
    CHECK (biggestStep (0.0f) == Approx (2.0f));
    CHECK (biggestStep (0.05f) < 0.05f);
}

//==============================================================================
TEST_CASE ("unison stack styles put the voices at musical intervals", "[unison]")
{
    using dsp::unisonStackSemitones;
    CHECK (unisonStackSemitones (0, 1, 4, false) == 0.0f);                 // Normal
    CHECK (unisonStackSemitones (1, 0, 4, false) == 0.0f);                 // Octave
    CHECK (unisonStackSemitones (1, 1, 4, false) == 12.0f);
    CHECK (unisonStackSemitones (2, 2, 6, false) == 24.0f);                // Two Octaves
    CHECK (unisonStackSemitones (3, 1, 2, false) == 7.0f);                 // Power Chord
    CHECK (unisonStackSemitones (4, 3, 4, false) == 19.0f);                // Power Chord x2
    CHECK (unisonStackSemitones (5, 1, 3, false) == 4.0f);                 // Major
    CHECK (unisonStackSemitones (6, 1, 3, false) == 3.0f);                 // Minor
    CHECK (unisonStackSemitones (7, 2, 4, false) == Approx (12.0f * std::log2 (3.0f)));  // Harmonics: 3x
    CHECK (unisonStackSemitones (8, 2, 4, false) == Approx (12.0f * std::log2 (5.0f)));  // Odd: 5x
    CHECK (unisonStackSemitones (9, 1, 3, true) == -12.0f);                // Centre Down 1 Oct
    CHECK (unisonStackSemitones (10, 1, 3, true) == -24.0f);
    CHECK (unisonStackSemitones (9, 0, 3, false) == 0.0f);
    CHECK (unisonStackSemitones (1, 0, 1, true) == 0.0f);                  // one voice: no stack

    // Rendered: a sine (Basic Shapes, position 0) stacked as a major chord has the three pitches.
    auto levels = [] (const char* stack, int voices)
    {
        Eng e;
        e.set ("osc1_unison_voices", (float) voices);
        e.set ("osc1_unison_detune", 0.0f);
        e.set ("osc1_unison_spread", 0.0f);  // all centred: the left channel hears every voice
        e.set ("osc1_unison_blend", 0.5f);
        e.setChoice ("osc1_unison_stack", stack);
        e.set ("env1_sustain", 1.0f);
        e.noteOn (57);  // A3, 220 Hz
        const auto x = e.render (24000);
        return std::vector<double> { toneLevel (x, 220.0, 4800), toneLevel (x, 220.0 * std::pow (2.0, 4.0 / 12.0), 4800),
                                     toneLevel (x, 220.0 * std::pow (2.0, 7.0 / 12.0), 4800), toneLevel (x, 440.0, 4800),
                                     toneLevel (x, 660.0, 4800) };
    };
    const auto normal = levels ("Normal", 3);
    const auto major = levels ("Major Chord", 3);
    const auto octave = levels ("Octave", 2);
    const auto harmonics = levels ("Harmonics", 3);
    CHECK (normal[1] < 0.01 * normal[0]);
    CHECK (major[1] > 0.3 * major[0]);   // the third
    CHECK (major[2] > 0.3 * major[0]);   // the fifth
    CHECK (octave[3] > 0.5 * octave[0]); // the octave
    CHECK (octave[1] < 0.01 * octave[0]);
    CHECK (harmonics[3] > 0.3 * harmonics[0]);  // 2x
    CHECK (harmonics[4] > 0.3 * harmonics[0]);  // 3x
}

TEST_CASE ("unison detune power and frame spread", "[unison]")
{
    using dsp::unisonDetunePosition;
    // 0 = even spacing; positive pushes inner voices outwards, negative pulls them in. Edges stay put.
    CHECK (unisonDetunePosition (1, 5, 0.0f) == Approx (-0.5f));
    CHECK (unisonDetunePosition (1, 5, 1.0f) < -0.7f);
    CHECK (unisonDetunePosition (1, 5, -1.0f) > -0.1f);
    CHECK (unisonDetunePosition (0, 5, 1.0f) == Approx (-1.0f));
    CHECK (unisonDetunePosition (4, 5, -1.0f) == Approx (1.0f));
    CHECK (unisonDetunePosition (2, 5, 1.0f) == 0.0f);

    // Frame spread: two unison voices on Basic Shapes (sine at 0) - one reads further into the
    // table (towards the triangle and saw), so harmonics appear.
    auto thirdHarmonic = [] (float spread)
    {
        Eng e;
        e.set ("osc1_unison_voices", 2.0f);
        e.set ("osc1_unison_detune", 0.0f);
        e.set ("osc1_unison_spread", 0.0f);
        e.set ("osc1_unison_frame_spread", spread);
        e.set ("osc1_position", 0.0f);
        e.set ("env1_sustain", 1.0f);
        e.noteOn (57);
        const auto x = e.render (24000);
        return toneLevel (x, 660.0, 4800) / toneLevel (x, 220.0, 4800);
    };
    CHECK (thirdHarmonic (0.0f) < 0.001);
    CHECK (thirdHarmonic (1.0f) > 0.02);
}

//==============================================================================
TEST_CASE ("Formant and Pulse warps: what they do, and aliasing stays sane", "[warp]")
{
    // Pulse on a square (Basic Shapes at the end) changes its duty cycle.
    auto positiveFraction = [] (float amount)
    {
        Eng e;
        e.set ("osc1_position", 1.0f);
        e.setChoice ("osc1_warp_mode", "Pulse");
        e.set ("osc1_warp_amount", amount);
        e.set ("env1_sustain", 1.0f);
        e.noteOn (45);  // 110 Hz
        const auto x = e.render (24000);
        int pos = 0, n = 0;
        for (size_t i = 4800; i < x.size(); ++i, ++n)
            pos += x[i] > 0.0f ? 1 : 0;
        return (double) pos / n;
    };
    CHECK (positiveFraction (0.0f) == Approx (0.5).margin (0.05));
    CHECK (positiveFraction (0.8f) < 0.25);

    // Formant on a sine raises the resonance (the energy moves up) while the pitch stays.
    auto formant = [] (float amount)
    {
        Eng e;
        e.setChoice ("osc1_warp_mode", "Formant");
        e.set ("osc1_warp_amount", amount);
        e.set ("env1_sustain", 1.0f);
        e.noteOn (45);
        const auto x = e.render (24000);
        return std::make_pair (toneLevel (x, 110.0, 4800), toneLevel (x, 110.0 * 4.0, 4800) + toneLevel (x, 110.0 * 5.0, 4800));
    };
    const auto plain = formant (0.0f), warped = formant (0.5f);
    CHECK (plain.second < 0.01 * plain.first);
    CHECK (warped.second > 0.2 * warped.first);  // energy near the 4.5x formant

    // A high note: the aliased (inharmonic) energy stays well below the harmonics, at 2x
    // oversampling as played live, like the existing warps (Sync measured for reference).
    const int note = 96;
    auto alias = [&] (const char* mode)
    {
        Eng e;
        e.setChoice ("oversampling", "2x");
        e.set ("osc1_position", 2.0f / 3.0f);  // saw
        e.setChoice ("osc1_warp_mode", mode);
        e.set ("osc1_warp_amount", 0.6f);
        e.set ("env1_sustain", 1.0f);
        e.set ("master_volume", -12.0f);
        e.noteOn (note);
        return aliasingDb (e.render (24000), hz (note));
    };
    const double sync = alias ("Sync"), form = alias ("Formant"), pulse = alias ("Pulse");
    INFO ("aliased energy: Sync " << sync << " dB, Formant " << form << " dB, Pulse " << pulse << " dB");
    CHECK (form < -30.0);
    CHECK (pulse < -30.0);
    CHECK (form < sync + 6.0);
    CHECK (pulse < sync + 6.0);
}

//==============================================================================
TEST_CASE ("distortion: linear fold, downsample and the pre/post filter", "[distortion]")
{
    dsp::Distortion d;
    d.setSampleRate (48000.0f, 1);
    dsp::Distortion::Settings s;
    s.toneHz = 20000.0f;

    // Linear fold: a ramp past the clip point folds back.
    s.type = dsp::Distortion::kLinearFold;
    s.driveDb = 0.0f;
    float L[5] = { 0.0f, 0.5f, 1.0f, 1.5f, 3.0f }, R[5] = { 0.0f, 0.5f, 1.0f, 1.5f, 3.0f };
    d.process (L, R, 5, s);
    juce::ignoreUnused (L);
    {
        // Without the tone filter: check the fold maths directly through a fresh instance per value.
        auto fold = [] (float x)
        {
            dsp::Distortion f;
            f.setSampleRate (48000.0f, 1);
            dsp::Distortion::Settings st;
            st.type = dsp::Distortion::kLinearFold;
            st.driveDb = 0.0f;
            st.toneHz = 24000.0f;
            float l[64], r[64];
            std::fill (l, l + 64, x);
            std::fill (r, r + 64, x);
            f.process (l, r, 64, st);
            return l[63];
        };
        CHECK (fold (0.5f) == Approx (0.5f).margin (0.02));
        CHECK (fold (1.5f) == Approx (0.5f).margin (0.02));
        CHECK (fold (2.5f) == Approx (-0.5f).margin (0.02));
        CHECK (fold (3.0f) == Approx (-1.0f).margin (0.02));
    }

    // Downsample: the input is held for sampleRate / downsampleRate samples at a time.
    {
        dsp::Distortion ds;
        ds.setSampleRate (48000.0f, 1);
        dsp::Distortion::Settings st;
        st.type = dsp::Distortion::kDownsample;
        st.driveDb = 48.0f;  // lowest rate
        st.toneHz = 20000.0f;
        st.wet = 1.0f;
        std::vector<float> l (4800), r (4800);
        for (size_t i = 0; i < l.size(); ++i)
            l[i] = r[i] = (float) i / 4800.0f;  // a ramp, so every new sample differs
        // Measure on the raw shaper: no tone filter effect on runs (tone at 20 kHz smooths a little), so
        // count how often the output jumps by much more than a smooth ramp would.
        ds.process (l.data(), r.data(), (int) l.size(), st);
        int jumps = 0;
        for (size_t i = 1; i < l.size(); ++i)
            jumps += (l[i] - l[i - 1]) > 0.5f * (48000.0f / dsp::Distortion::downsampleRate (48.0f)) / 4800.0f ? 1 : 0;
        const double expected = 4800.0 * dsp::Distortion::downsampleRate (48.0f) / 48000.0;
        CHECK (jumps == Approx (expected).margin (expected * 0.35 + 2));
        CHECK (dsp::Distortion::downsampleRate (0.0f) > dsp::Distortion::downsampleRate (24.0f));
    }

    // Pre filter: a low-pass before the shaper removes a high tone before it is driven.
    auto level = [] (int mode, int type, float toneFreq)
    {
        dsp::Distortion f;
        f.setSampleRate (48000.0f, 1);
        dsp::Distortion::Settings st;
        st.type = dsp::Distortion::kSoftClip;
        st.driveDb = 6.0f;
        st.toneHz = 20000.0f;
        st.filterMode = mode;
        st.filterType = type;
        st.filterCutoff = 300.0f;
        st.filterResonance = 0.0f;
        std::vector<float> l (9600), r (9600);
        for (size_t i = 0; i < l.size(); ++i)
            l[i] = r[i] = 0.5f * std::sin (2.0f * 3.14159265f * toneFreq * (float) i / 48000.0f);
        f.process (l.data(), r.data(), (int) l.size(), st);
        return rms (l, 4800);
    };
    const double off = level (dsp::Distortion::kFilterOff, 0, 5000.0f);
    CHECK (level (dsp::Distortion::kFilterPre, 0, 5000.0f) < 0.05 * off);   // low-pass, pre
    CHECK (level (dsp::Distortion::kFilterPost, 0, 5000.0f) < 0.05 * off);  // low-pass, post
    CHECK (level (dsp::Distortion::kFilterPre, 2, 5000.0f) > 0.7 * off);    // high-pass keeps it
    CHECK (level (dsp::Distortion::kFilterPre, 2, 50.0f) < 0.1 * level (dsp::Distortion::kFilterOff, 0, 50.0f));
}

//==============================================================================
TEST_CASE ("EQ band modes: shelf / high-pass, peak / notch, shelf / low-pass, resonance", "[eq]")
{
    const float fs = 48000.0f;
    auto db = [&] (const dsp::Biquad& b, float f) { return 20.0f * std::log10 (b.magnitude (fs, f)); };
    dsp::Biquad hp, lp, notch, shelf, resonant;
    hp.highPass (fs, 1000.0f, eqResonanceQ (0.0f));
    lp.lowPass (fs, 1000.0f, eqResonanceQ (0.0f));
    notch.notch (fs, 1000.0f, 2.0f);
    shelf.lowShelf (fs, 200.0f, 12.0f, eqResonanceQ (0.0f));
    resonant.lowShelf (fs, 200.0f, 12.0f, eqResonanceQ (1.0f));

    CHECK (db (hp, 100.0f) < -35.0f);
    CHECK (db (hp, 1000.0f) == Approx (-3.0f).margin (0.3f));
    CHECK (std::abs (db (hp, 10000.0f)) < 0.5f);
    CHECK (db (lp, 10000.0f) < -35.0f);
    CHECK (std::abs (db (lp, 100.0f)) < 0.5f);
    CHECK (db (notch, 1000.0f) < -40.0f);
    CHECK (std::abs (db (notch, 100.0f)) < 0.5f);
    CHECK (db (shelf, 20.0f) == Approx (12.0f).margin (0.3f));
    float shelfMax = -100.0f, resonantMax = -100.0f;
    for (float f = 20.0f; f < 2000.0f; f *= 1.02f)
    {
        shelfMax = std::max (shelfMax, db (shelf, f));
        resonantMax = std::max (resonantMax, db (resonant, f));
    }
    CHECK (shelfMax < 12.3f);       // Q 0.707: no overshoot
    CHECK (resonantMax > 14.0f);    // resonance: a bump past the shelf gain
    CHECK (eqResonanceQ (0.0f) == 0.707f);  // old presets keep the old shelves

    // In the engine: the low band in High-pass mode takes out a low note.
    auto out = [] (bool highPass)
    {
        Eng e;
        e.set ("eq_enable", 1.0f);
        e.set ("eq_low_freq", 800.0f);
        e.setChoice ("eq_low_mode", highPass ? "High-pass" : "Shelf");
        e.set ("env1_sustain", 1.0f);
        e.noteOn (36);
        return rms (e.render (24000), 9600);
    };
    CHECK (out (true) < 0.05 * out (false));
}

//==============================================================================
TEST_CASE ("glide slope and octave-scaled glide time", "[glide]")
{
    auto pitchAt = [] (float slope, bool octaveScaled, int to, int samples)
    {
        Eng e;
        e.setChoice ("voice_mode", "Legato");
        e.set ("glide_time", 0.1f);
        e.set ("glide_slope", slope);
        e.set ("glide_octave_scale", octaveScaled ? 1.0f : 0.0f);
        e.set ("env1_sustain", 1.0f);
        e.noteOn (60);
        e.render (480);
        e.noteOn (to);
        e.render (samples);
        return e.e.getVoice (0).getCurrentPitch();
    };
    // Steady glide: half way after half the time.
    CHECK (pitchAt (0.0f, false, 72, 2400) == Approx (66.0f).margin (0.3f));
    // Slope: positive moves fast first, negative slow first.
    CHECK (pitchAt (0.8f, false, 72, 2400) > 68.0f);
    CHECK (pitchAt (-0.8f, false, 72, 2400) < 64.0f);
    // Octave scaled: an octave takes Glide Time, two octaves twice as long.
    CHECK (pitchAt (0.0f, true, 72, 5100) == 72.0f);
    CHECK (pitchAt (0.0f, true, 84, 5100) < 84.0f);
    CHECK (pitchAt (0.0f, true, 84, 9900) == 84.0f);
    CHECK (pitchAt (0.0f, false, 84, 5100) == 84.0f);  // not scaled: 0.1 s whatever the interval
}

//==============================================================================
TEST_CASE ("voice priority decides which notes are stolen", "[voices]")
{
    auto play = [] (const char* priority, std::vector<int> notes)
    {
        Eng e;
        e.set ("polyphony", 2.0f);
        e.setChoice ("voice_priority", priority);
        e.set ("env1_sustain", 1.0f);
        for (int n : notes)
        {
            e.noteOn (n);
            e.render (256);
        }
        return e.soundingNotes();
    };
    CHECK (play ("Newest", { 60, 64, 67 }) == std::multiset<int> { 64, 67 });   // oldest stolen
    CHECK (play ("Oldest", { 60, 64, 67 }) == std::multiset<int> { 60, 67 });   // newest stolen, held note stays
    CHECK (play ("Highest", { 60, 72, 64 }) == std::multiset<int> { 64, 72 });  // lowest stolen
    CHECK (play ("Lowest", { 60, 48, 64 }) == std::multiset<int> { 48, 64 });   // highest stolen

    // A releasing voice is always reused first.
    {
        Eng e;
        e.set ("polyphony", 2.0f);
        e.setChoice ("voice_priority", "Oldest");
        e.set ("env1_release", 2.0f);
        e.noteOn (60);
        e.noteOn (64);
        e.render (256);
        e.noteOff (60);
        e.render (256);
        e.noteOn (67);
        e.render (256);
        CHECK (e.soundingNotes() == std::multiset<int> { 64, 67 });
    }

    // Round robin hands the voices out in turn, even when earlier ones are free again.
    {
        Eng e;
        e.set ("polyphony", 4.0f);
        e.setChoice ("voice_priority", "Round Robin");
        e.set ("env1_release", 0.0f);
        std::vector<int> used;
        for (int n : { 60, 62, 64, 65, 67 })
        {
            e.noteOn (n);
            e.render (256);
            for (int v = 0; v < 4; ++v)
                if (e.e.getVoice (v).isActive() && e.e.getVoice (v).getNote() == n)
                    used.push_back (v);
            e.noteOff (n);
            e.render (512);
        }
        CHECK (used == std::vector<int> { 0, 1, 2, 3, 0 });
    }

    // Mono: which held key sounds.
    auto mono = [] (const char* priority, int first, int second, bool releaseFirst)
    {
        Eng e;
        e.setChoice ("voice_mode", "Mono");
        e.setChoice ("voice_priority", priority);
        e.set ("env1_sustain", 1.0f);
        e.noteOn (first);
        e.render (256);
        e.noteOn (second);
        e.render (256);
        if (releaseFirst)
        {
            e.noteOff (first);
            e.render (256);
        }
        return e.e.getVoice (0).getNote();
    };
    CHECK (mono ("Newest", 60, 64, false) == 64);
    CHECK (mono ("Oldest", 60, 64, false) == 60);
    CHECK (mono ("Oldest", 60, 64, true) == 64);  // falls back to the remaining key
    CHECK (mono ("Highest", 60, 55, false) == 60);
    CHECK (mono ("Highest", 60, 67, false) == 67);
    CHECK (mono ("Lowest", 60, 55, false) == 55);
    CHECK (mono ("Lowest", 60, 67, false) == 60);
}

//==============================================================================
TEST_CASE ("mod matrix maths: scaled by, curve and bipolar", "[mod]")
{
    float src[kNumModSources] {};
    src[kSrcEnv1] = 0.5f;
    src[kSrcMacro1] = 0.25f;
    src[kSrcLfo1] = -0.5f;

    ActiveModSlot slot { kSrcEnv1, 0, 0.8f };
    CHECK (slot.value (src, 0.0f) == Approx (0.4f));
    slot.scaleSource = kSrcMacro1;  // amount x macro
    CHECK (slot.value (src, 0.0f) == Approx (0.1f));
    slot.scaleSource = kSrcNone;
    slot.exponent = dsp::modCurveExponent (1.0f / 3.0f);  // x^2
    CHECK (slot.value (src, 0.0f) == Approx (0.8f * 0.25f));
    slot.exponent = dsp::modCurveExponent (-1.0f / 3.0f);  // sqrt
    CHECK (slot.value (src, 0.0f) == Approx (0.8f * std::sqrt (0.5f)));
    slot.exponent = 1.0f;
    slot.bipolar = true;  // 0..1 -> -1..1
    CHECK (slot.value (src, 0.0f) == Approx (0.0f).margin (1.0e-6));
    src[kSrcEnv1] = 0.0f;
    CHECK (slot.value (src, 0.0f) == Approx (-0.8f));

    // Bipolar sources keep their sign through the curve, and ignore the bipolar flag.
    ActiveModSlot lfo { kSrcLfo1, 0, 1.0f };
    lfo.exponent = dsp::modCurveExponent (1.0f / 3.0f);
    lfo.bipolar = true;
    CHECK (lfo.value (src, 0.0f) == Approx (-0.25f));

    // Stereo: +1 left, -1 right, 0 where there are no channels; also as the scale.
    ActiveModSlot st { kSrcStereo, 0, 0.5f };
    CHECK (st.value (src, 1.0f) == Approx (0.5f));
    CHECK (st.value (src, -1.0f) == Approx (-0.5f));
    CHECK (st.value (src, 0.0f) == 0.0f);
    ActiveModSlot scaledByStereo { kSrcMacro1, 0, 1.0f };
    scaledByStereo.scaleSource = kSrcStereo;
    CHECK (scaledByStereo.value (src, -1.0f) == Approx (-0.25f));

    CHECK (dsp::modCurveExponent (0.0f) == 1.0f);
    CHECK (dsp::modCurveExponent (1.0f) == 8.0f);
}

TEST_CASE ("Scaled by and Curve change what the engine does", "[mod][engine]")
{
    // Macro 1 -> osc1_level, scaled by Macro 2: with Macro 2 at 0 the route does nothing.
    auto level = [] (float macro2, float curve)
    {
        Eng e;
        e.set ("osc1_level", 0.2f);
        e.set ("macro1", 0.5f);
        e.set ("macro2", macro2);
        e.route (1, "Macro 1", "osc1_level", 1.0f);
        e.setChoice ("mod1_scale_source", "Macro 2");
        e.set ("mod1_curve", curve);
        e.set ("env1_sustain", 1.0f);
        e.noteOn (57);
        return rms (e.render (9600), 4800);
    };
    const double unscaled = level (0.0f, 0.0f), full = level (1.0f, 0.0f), curved = level (1.0f, 1.0f / 3.0f);
    CHECK (full > 2.0 * unscaled);                 // 0.2 + 0.5 vs 0.2
    CHECK (curved > 1.1 * unscaled);               // 0.2 + 0.25
    CHECK (curved < 0.8 * full);

    // Global destinations (effects) use the same maths.
    auto reverbOut = [] (float macro2)
    {
        Eng e;
        e.set ("reverb_enable", 1.0f);
        e.set ("reverb_mix", 0.0f);
        e.set ("macro1", 1.0f);
        e.set ("macro2", macro2);
        e.route (1, "Macro 1", "reverb_mix", 1.0f);
        e.setChoice ("mod1_scale_source", "Macro 2");
        e.noteOn (57);
        e.render (4800);
        e.noteOff (57);
        e.render (24000);
        return rms (e.render (4800));  // the tail only
    };
    CHECK (reverbOut (0.0f) < 1.0e-4);
    CHECK (reverbOut (1.0f) > 1.0e-3);
}

TEST_CASE ("new mod sources: note in octave, slide, lift", "[mod][sources]")
{
    Eng e;
    e.set ("env1_sustain", 1.0f);
    e.set ("env1_release", 1.0f);
    e.noteOn (62);  // D
    e.cc (74, 127);
    e.render (4800);
    const auto* v = e.voiceFor (62);
    REQUIRE (v != nullptr);
    CHECK (v->getSource (kSrcNoteInOctave) == Approx (2.0f / 12.0f));
    CHECK (v->getSource (kSrcSlide) == Approx (1.0f).margin (0.01));
    CHECK (v->getSource (kSrcLift) == 0.0f);  // still held
    e.noteOff (62, 96);
    e.render (512);
    CHECK (v->getSource (kSrcLift) == Approx (96.0f / 127.0f).margin (0.01));

    e.noteOn (71);  // B
    e.render (256);
    CHECK (e.voiceFor (71)->getSource (kSrcNoteInOctave) == Approx (11.0f / 12.0f));
}

TEST_CASE ("the Stereo source splits oscillator and filter destinations per channel", "[mod][stereo]")
{
    // Filter cutoff: left opens, right closes.
    {
        Eng e;
        e.set ("osc1_position", 2.0f / 3.0f);  // saw
        e.set ("filter1_enable", 1.0f);
        e.set ("filter1_cutoff", 800.0f);
        e.route (1, "Stereo", "filter1_cutoff", 0.3f);
        e.set ("env1_sustain", 1.0f);
        e.noteOn (48);
        std::vector<float> right;
        const auto left = e.render (24000, &right);
        CHECK (rms (left, 9600) > 1.5 * rms (right, 9600));
    }
    // Oscillator fine tune: the channels drift apart in phase (stereo detune).
    {
        Eng e;
        e.route (1, "Stereo", "osc1_fine", 0.2f);
        e.set ("env1_sustain", 1.0f);
        e.noteOn (57);
        std::vector<float> right;
        const auto left = e.render (48000, &right);
        double diff = 0.0;
        for (size_t i = 24000; i < left.size(); ++i)
            diff += std::abs (left[i] - right[i]);
        CHECK (diff / 24000.0 > 0.05);
        CHECK (rms (left, 24000) == Approx (rms (right, 24000)).epsilon (0.05));
    }
    // Without a Stereo route the channels are identical (centred oscillator).
    {
        Eng e;
        e.route (1, "LFO 1", "osc1_fine", 0.2f);
        e.set ("env1_sustain", 1.0f);
        e.noteOn (57);
        std::vector<float> right;
        const auto left = e.render (9600, &right);
        CHECK (left == right);
    }
    // Effect destinations have no channels: Stereo is 0 there.
    {
        Eng e;
        e.set ("reverb_enable", 1.0f);
        e.set ("reverb_mix", 0.0f);
        e.route (1, "Stereo", "reverb_mix", 1.0f);
        e.noteOn (57);
        e.render (4800);
        e.noteOff (57);
        e.render (24000);
        CHECK (rms (e.render (4800)) < 1.0e-4);
    }
}

//==============================================================================
TEST_CASE ("64 mod slots round-trip through presets; old presets still load", "[preset][mod]")
{
    REQUIRE (kNumModSlots == 64);
    preset::Preset p;
    p.name = "Slot 64";
    p.values = preset::defaultValues();
    auto set = [&] (const std::string& id, float v) { p.values[(size_t) paramIndex (id)] = v; };
    set ("mod64_source", 20.0f);  // Stereo
    set ("mod64_destination", (float) destinationIndex ("osc3_fine"));
    set ("mod64_amount", -0.35f);
    set ("mod64_scale_source", 21.0f);  // Slide
    set ("mod64_curve", 0.5f);
    set ("mod64_bipolar", 1.0f);
    set ("env2_hold", 0.25f);
    set ("lfo3_mode", 4.0f);
    set ("voice_priority", 4.0f);
    set ("osc2_unison_stack", 7.0f);

    const auto json = preset::toJson (p);
    CHECK (json.contains ("\"mod64_scale_source\": \"Slide\""));
    CHECK (json.contains ("\"mod64_source\": \"Stereo\""));
    CHECK (json.contains ("\"lfo3_mode\": \"Loop\""));
    preset::Preset back;
    const auto report = preset::fromJson (json, back);
    REQUIRE (report.ok);
    CHECK (report.missingIds.isEmpty());
    for (size_t i = 0; i < p.values.size(); ++i)
    {
        INFO (parameterList()[i].id);
        CHECK (back.values[i] == Approx (p.values[i]).margin (1.0e-5));
    }

    // A preset written before batch 1 (16 slots, none of the new ids) loads; new ids take defaults.
    const juce::String old = R"({ "format": "autosynth-preset", "version": 1, "name": "Old",
        "parameters": { "osc1_level": 0.5, "env1_curve": 0.4, "lfo1_mode": "Free", "dist_type": "Bitcrush",
                        "mod1_source": "LFO 1", "mod1_destination": "filter1_cutoff", "mod1_amount": 0.3,
                        "mod16_source": "Macro 4", "mod16_destination": "osc2_position", "mod16_amount": -0.5 } })";
    preset::Preset loaded;
    const auto r = preset::fromJson (old, loaded);
    REQUIRE (r.ok);
    CHECK (r.invalidIds.isEmpty());
    CHECK (r.unknownIds.isEmpty());
    CHECK (r.missingIds.contains ("mod64_amount"));
    CHECK (r.missingIds.contains ("env1_hold"));
    CHECK (loaded.values[(size_t) paramIndex ("env1_curve")] == Approx (0.4f));
    CHECK (loaded.values[(size_t) paramIndex ("mod16_amount")] == Approx (-0.5f));
    CHECK (loaded.values[(size_t) paramIndex ("mod16_scale_source")] == 0.0f);
    CHECK (loaded.values[(size_t) paramIndex ("env1_attack_curve")] == 0.0f);
    CHECK (loaded.values[(size_t) paramIndex ("dist_type")] == 4.0f);  // Bitcrush kept its index

    // Every factory preset in the repository still loads cleanly.
    for (const auto& f : juce::File (AUTOSYNTH_SOURCE_DIR).getChildFile ("presets").findChildFiles (juce::File::findFiles, false, "*.json"))
    {
        INFO (f.getFileName());
        preset::Preset fp;
        const auto fr = preset::fromJson (f.loadFileAsString(), fp);
        CHECK (fr.ok);
        CHECK (fr.invalidIds.isEmpty());
        CHECK (fr.unknownIds.isEmpty());
    }
}

TEST_CASE ("old presets sound as before: new parameters default to the old behaviour", "[preset]")
{
    // The defaults of the new parameters reproduce the old engine: zero delay/hold, zero stage
    // curves, Newest priority (oldest stolen), Normal stack, straight unpowered detune, no warp
    // change at amount 0, distortion filter off, EQ shelves at Q 0.707, glide unscaled and linear.
    const auto& list = parameterList();
    auto def = [&] (const char* id) { return list[(size_t) paramIndex (id)].defaultValue; };
    for (const char* id : { "env1_delay", "env1_hold", "env1_attack_curve", "env1_decay_curve", "env1_release_curve", "lfo1_delay",
                            "lfo1_smooth", "osc1_unison_detune_power", "osc1_unison_frame_spread", "glide_slope", "eq_low_resonance",
                            "eq_high_resonance", "mod1_curve" })
    {
        INFO (id);
        CHECK (def (id) == 0.0f);
    }
    for (const char* id : { "voice_priority", "osc1_unison_stack", "dist_filter_mode", "eq_low_mode", "eq_mid_mode", "eq_high_mode",
                            "glide_octave_scale", "mod1_bipolar", "mod1_scale_source" })
    {
        INFO (id);
        CHECK (def (id) == 0.0f);
    }
    CHECK (def ("lfo1_mode") == 1.0f);  // Retrigger, as before
}

//==============================================================================
TEST_CASE ("the new features do not allocate on the audio thread", "[engine][realtime]")
{
    using namespace alloc_tracking;
    Eng e;
    e.setChoice ("oversampling", "2x");
    e.set ("osc1_unison_voices", 5.0f);
    e.setChoice ("osc1_unison_stack", "Major Chord");
    e.set ("osc1_unison_detune_power", 0.5f);
    e.set ("osc1_unison_frame_spread", 0.5f);
    e.setChoice ("osc1_warp_mode", "Formant");
    e.set ("osc1_warp_amount", 0.4f);
    e.set ("osc2_enable", 1.0f);
    e.setChoice ("osc2_warp_mode", "Pulse");
    e.set ("osc2_warp_amount", 0.4f);
    e.set ("filter1_enable", 1.0f);
    e.set ("env1_delay", 0.01f);
    e.set ("env1_hold", 0.05f);
    e.set ("env1_attack_curve", 0.5f);
    e.setChoice ("lfo1_mode", "Loop");
    e.set ("lfo1_delay", 0.02f);
    e.set ("lfo1_smooth", 0.05f);
    e.setChoice ("lfo2_mode", "Sustain");
    e.set ("dist_enable", 1.0f);
    e.setChoice ("dist_type", "Downsample");
    e.setChoice ("dist_filter_mode", "Pre");
    e.set ("eq_enable", 1.0f);
    e.setChoice ("eq_low_mode", "High-pass");
    e.setChoice ("eq_mid_mode", "Notch");
    e.setChoice ("eq_high_mode", "Low-pass");
    e.setChoice ("voice_priority", "Round Robin");
    e.set ("polyphony", 3.0f);
    e.set ("glide_always", 1.0f);
    e.set ("glide_time", 0.05f);
    e.set ("glide_octave_scale", 1.0f);
    e.route (1, "Stereo", "filter1_cutoff", 0.2f);
    e.route (2, "Stereo", "osc1_fine", 0.2f);
    e.route (3, "LFO 1", "osc1_position", 0.3f);
    e.setChoice ("mod3_scale_source", "Slide");
    e.set ("mod3_curve", 0.4f);
    e.route (64, "Env 2", "dist_drive", 0.3f);
    e.set ("mod64_bipolar", 1.0f);
    e.route (63, "Note in Octave", "eq_mid_freq", 0.2f);
    e.route (62, "Lift", "master_volume", -0.2f);
    for (int n : { 48, 55, 60, 64 })
        e.noteOn (n);
    e.cc (74, 90);
    e.render (4800);  // warm up

    e.noteOff (55, 80);  // queued before tracking: adding MIDI events allocates in the test, not the engine
    e.noteOn (67);
    e.pending.ensureSize (4096);
    allocationCount = 0;
    trackAllocations = true;
    e.run (4096);
    trackAllocations = false;
    CHECK (allocationCount.load() == 0);
}

//==============================================================================
TEST_CASE ("AI tools: add_modulation takes scaled_by, curve and bipolar; 64 slots", "[ai][mod]")
{
    ai::PatchToolbox tb (preset::defaultValues());
    auto parse = [] (const char* json) { return juce::JSON::parse (juce::String (json)); };
    auto value = [&] (const char* id) { return tb.patch()[(size_t) paramIndex (id)]; };

    const auto out = tb.addModulation (parse (R"({"source":"LFO 1","destination":"osc1_fine","amount":0.3,
                                                  "scaled_by":"Mod Wheel","curve":0.5,"bipolar":true})"));
    REQUIRE_FALSE (out.isError);
    CHECK (value ("mod1_scale_source") == 11.0f);  // Mod Wheel
    CHECK (value ("mod1_curve") == Approx (0.5f));
    CHECK (value ("mod1_bipolar") == 1.0f);
    CHECK (parse (out.result.toRawUTF8())["scaled_by"].toString() == "Mod Wheel");

    // Updating the same route keeps the optional fields unless given.
    REQUIRE_FALSE (tb.addModulation (parse (R"({"source":"LFO 1","destination":"osc1_fine","amount":0.1})")).isError);
    CHECK (value ("mod1_scale_source") == 11.0f);
    CHECK (value ("mod1_amount") == Approx (0.1f));

    // get_patch lists them for this route only (empty routes and default fields stay out).
    tb.addModulation (parse (R"({"source":"Stereo","destination":"filter1_cutoff","amount":0.2})"));
    const auto patch = juce::JSON::parse (tb.getPatch ({}).result);
    const auto* mods = patch["modulation"].getArray();
    REQUIRE (mods != nullptr);
    REQUIRE (mods->size() == 2);
    CHECK ((*mods)[0]["curve"].isDouble());
    CHECK ((*mods)[1]["source"].toString() == "Stereo");
    CHECK (! (*mods)[1].hasProperty ("scaled_by"));
    CHECK (! (*mods)[1].hasProperty ("curve"));

    // Bad optional values are rejected with a reason.
    CHECK (tb.addModulation (parse (R"({"source":"LFO 2","destination":"osc1_fine","amount":0.1,"scaled_by":"Nope"})")).isError);

    // Slot 64 exists for remove_modulation; removing clears the optional fields too.
    for (int i = 0; i < 62; ++i)
        tb.addModulation (juce::JSON::parse (R"({"source":"Macro 1","destination":")" + juce::String (choices::modDestinations()[(size_t) i + 1])
                                             + R"(","amount":0.1})"));
    CHECK (value ("mod64_destination") > 0.0f);
    CHECK_FALSE (tb.removeModulation (parse (R"({"slot":64})")).isError);
    CHECK (value ("mod64_destination") == 0.0f);
    CHECK_FALSE (tb.removeModulation (parse (R"({"slot":1})")).isError);
    CHECK (value ("mod1_scale_source") == 0.0f);
    CHECK (value ("mod1_bipolar") == 0.0f);
    CHECK (tb.removeModulation (parse (R"({"slot":65})")).isError);

    // The prompt documents the new fields and sources without listing the 384 slot parameters.
    const auto prompt = ai::buildSystemPrompt();
    CHECK (prompt.contains ("scaled_by"));
    CHECK (prompt.contains ("Note in Octave"));
    CHECK (! prompt.contains ("mod64_curve:"));
    CHECK (prompt.contains ("env1_hold: "));
    CHECK (prompt.contains ("voice_priority: Newest|Oldest|Highest|Lowest|Round Robin"));
    CHECK (prompt.contains ("osc2_*: same parameters as Oscillator 1"));
    CHECK (prompt.contains ("filterfx_type: options as filter1_type"));
}

TEST_CASE ("mod routes edit Scaled by, Curve and Bipolar", "[ui][mod]")
{
    ui::ModRoutes routes;
    auto values = preset::defaultValues();
    auto apply = [&] (const ui::Changes& c)
    {
        for (const auto& [i, v] : c)
            values[(size_t) i] = v;
    };
    REQUIRE (routes.slots().size() == (size_t) kNumModSlots);
    const int cutoff = paramIndex ("filter1_cutoff");
    apply (routes.addRoute (values, "Env 2", cutoff, 0.5f));
    auto r = routes.active (values);
    REQUIRE (r.size() == 1);
    CHECK (r[0].scaledBy == "None");
    CHECK (r[0].curve == 0.0f);
    CHECK_FALSE (r[0].bipolar);

    apply (routes.setScaledBy (r[0].slot, "Velocity"));
    apply (routes.setCurve (r[0].slot, -0.5f));
    apply (routes.setBipolar (r[0].slot, true));
    r = routes.active (values);
    CHECK (r[0].scaledBy == "Velocity");
    CHECK (r[0].curve == Approx (-0.5f));
    CHECK (r[0].bipolar);
    CHECK (routes.setScaledBy (r[0].slot, "Not a source").empty());

    // A slot that is removed and reused starts plain.
    apply (routes.remove (r[0].slot));
    apply (routes.addRoute (values, "LFO 1", cutoff, 0.2f));
    r = routes.active (values);
    REQUIRE (r.size() == 1);
    CHECK (r[0].scaledBy == "None");
    CHECK (r[0].curve == 0.0f);
    CHECK_FALSE (r[0].bipolar);
}
