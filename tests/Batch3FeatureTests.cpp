// Tests for batch 3 of the feature-gap work: FM / ring modulation / hard sync between
// oscillators, microtuning (.scl / .kbm / .tun), the multiband (OTT-style) compressor, drawn
// LFO shapes, the Perlin and Lorenz random LFOs, and reverb modulation and shelves.

#include "ai/PatchTools.h"
#include "dsp/LfoShapes.h"
#include "dsp/Tuning.h"
#include "effects/EffectsChain.h"
#include "engine/SynthEngine.h"
#include "plugin/PluginProcessor.h"
#include "preset/Preset.h"
#include "ui/ParamLayout.h"

#include "AllocTracking.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <complex>

using namespace autosynth;
using Catch::Approx;

namespace
{
constexpr double kRate = 48000.0;
constexpr int kBlock = 256;
constexpr double kPi = 3.14159265358979323846;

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
        set ("osc2_phase_random", 0.0f);
        set ("oversampling", 0.0f);
        set ("filter1_enable", 0.0f);
        set ("filter2_enable", 0.0f);
        set ("reverb_enable", 0.0f);
        set ("chorus_enable", 0.0f);
        set ("delay_enable", 0.0f);
        set ("sub_level", -60.0f);
        set ("noise_level", -60.0f);
    }
    void set (const char* id, float v)
    {
        e.setParameter (idx (id), v);
        e.snapToTargets();
    }
    void setChoice (const char* id, const char* text) { set (id, choiceIndex (id, text)); }
    void noteOn (int note) { pending.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0); }

    std::vector<float> render (int samples)
    {
        std::vector<float> out;
        for (int pos = 0; pos < samples; pos += kBlock)
        {
            const int n = std::min (kBlock, samples - pos);
            juce::AudioBuffer<float> b (buffer.getArrayOfWritePointers(), 2, n);
            e.process (b, pending);
            pending.clear();
            out.insert (out.end(), b.getReadPointer (0), b.getReadPointer (0) + n);
        }
        return out;
    }
};

double rms (const std::vector<float>& x, size_t from = 0, size_t to = 0)
{
    if (to == 0)
        to = x.size();
    double s = 0.0;
    for (size_t i = from; i < to; ++i)
        s += (double) x[i] * x[i];
    return std::sqrt (s / (double) std::max<size_t> (1, to - from));
}

bool finiteAndBounded (const std::vector<float>& x, float limit)
{
    return std::all_of (x.begin(), x.end(), [limit] (float v) { return std::isfinite (v) && std::abs (v) < limit; });
}

// Power spectrum (4-term Blackman-Harris window, sidelobes under -92 dB) of n samples from `from`: bin k = k * rate / n.
std::vector<double> powerSpectrum (const std::vector<float>& x, size_t from, int n)
{
    REQUIRE (from + (size_t) n <= x.size());
    // Plain radix-2 FFT (n must be a power of two).
    std::vector<std::complex<double>> a ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        const double t = 2.0 * kPi * i / n;
        a[(size_t) i] = x[from + (size_t) i] * (0.35875 - 0.48829 * std::cos (t) + 0.14128 * std::cos (2.0 * t) - 0.01168 * std::cos (3.0 * t));
    }
    for (int i = 1, j = 0; i < n; ++i)
    {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap (a[(size_t) i], a[(size_t) j]);
    }
    for (int len = 2; len <= n; len <<= 1)
    {
        const auto w = std::polar (1.0, -2.0 * kPi / len);
        for (int i = 0; i < n; i += len)
        {
            std::complex<double> wk (1.0);
            for (int k = 0; k < len / 2; ++k)
            {
                const auto u = a[(size_t) (i + k)], v = a[(size_t) (i + k + len / 2)] * wk;
                a[(size_t) (i + k)] = u + v;
                a[(size_t) (i + k + len / 2)] = u - v;
                wk *= w;
            }
        }
    }
    std::vector<double> p ((size_t) n / 2);
    for (size_t k = 0; k < p.size(); ++k)
        p[k] = std::norm (a[k]);
    return p;
}

// Share (dB) of the spectrum's power that is NOT near a harmonic of f0: aliasing and other
// inharmonic products of a signal that should be periodic at f0. DC and the sub-audio bins are
// left out (a synced wave has a DC offset; that is not aliasing).
double inharmonicDb (const std::vector<double>& p, double f0, int n)
{
    const double binHz = kRate / n;
    double harmonic = 0.0, other = 0.0;
    for (size_t k = 1; k < p.size(); ++k)
    {
        const double f = (double) k * binHz;
        if (f < 20.0)
            continue;
        const double h = std::round (f / f0);
        const bool near = h >= 1.0 && std::abs (f - h * f0) <= 4.0 * binHz;
        (near ? harmonic : other) += p[k];
    }
    return 10.0 * std::log10 (std::max (other, 1.0e-30) / std::max (harmonic, 1.0e-30));
}

// Power (summed over +-2 bins) near frequency f.
double powerAt (const std::vector<double>& p, double f, int n)
{
    const int c = (int) std::lround (f * n / kRate);
    double s = 0.0;
    for (int k = std::max (1, c - 2); k <= std::min ((int) p.size() - 1, c + 2); ++k)
        s += p[(size_t) k];
    return s;
}

// Frequency from rising zero crossings (linear interpolation) over x[from..].
double zeroCrossingHz (const std::vector<float>& x, size_t from)
{
    double first = -1.0, last = -1.0;
    int count = 0;
    for (size_t i = from + 1; i < x.size(); ++i)
        if (x[i - 1] <= 0.0f && x[i] > 0.0f)
        {
            const double t = (double) (i - 1) + (double) x[i - 1] / ((double) x[i - 1] - (double) x[i]);
            if (first < 0.0)
                first = t;
            else
                ++count;
            last = t;
        }
    return count > 0 ? kRate * count / (last - first) : 0.0;
}

double hzForNote (double note) { return 440.0 * std::exp2 ((note - 69.0) / 12.0); }

// A sine at f into the effects chain for `seconds`; returns the left output.
std::vector<float> runChain (EffectsChain& fx, const std::vector<float>& p, const std::vector<float>& in)
{
    std::vector<float> L (in), R (in);
    for (size_t pos = 0; pos < L.size(); pos += 16)
    {
        const int n = (int) std::min<size_t> (16, L.size() - pos);
        fx.updateOrder (p.data(), false);
        fx.process (L.data() + pos, R.data() + pos, n, p.data(), 120.0);
    }
    return L;
}

std::vector<float> sine (double f, double amp, int n)
{
    std::vector<float> x ((size_t) n);
    for (int i = 0; i < n; ++i)
        x[(size_t) i] = (float) (amp * std::sin (2.0 * kPi * f * i / kRate));
    return x;
}
} // namespace

//==============================================================================
TEST_CASE ("oscillator FM: adds sidebands, stays harmonic and band-limited", "[osc][fm]")
{
    constexpr int kN = 16384;
    auto renderFm = [] (int note, float amount)
    {
        Eng g;
        g.set ("osc1_level", -60.0f);  // modulator only feeds osc 2 (sources are taken before the level)
        g.set ("osc2_enable", 1.0f);
        g.setChoice ("osc2_fm_source", "Osc 1");
        g.set ("osc2_fm_amount", amount);
        g.noteOn (note);
        return g.render (24000 + kN);
    };
    const auto plain = renderFm (57, 0.0f);   // 220 Hz sine
    const auto fm = renderFm (57, 0.5f);
    const auto pp = powerSpectrum (plain, 24000, kN), pf = powerSpectrum (fm, 24000, kN);
    // Sidebands at 2f and 3f appear with FM (carrier and modulator at the same pitch).
    CHECK (powerAt (pf, 660.0, kN) > 100.0 * powerAt (pp, 660.0, kN));
    CHECK (inharmonicDb (pf, 220.0, kN) < -50.0);

    // Full depth on a high note: the index cap keeps the sidebands under Nyquist, so there is
    // little aliased (inharmonic) energy.
    const auto high = renderFm (96, 1.0f);  // C7, 2093 Hz
    const auto ph = powerSpectrum (high, 24000, kN);
    CHECK (finiteAndBounded (high, 4.0f));
    CHECK (inharmonicDb (ph, hzForNote (96), kN) < -40.0);
}

TEST_CASE ("oscillator ring modulation: makes sum and difference tones", "[osc][rm]")
{
    constexpr int kN = 16384;
    auto renderRm = [] (float amount)
    {
        Eng g;
        g.set ("osc1_level", -60.0f);
        g.set ("osc2_enable", 1.0f);
        g.set ("osc2_octave", 1.0f);  // 440 Hz carrier, 220 Hz modulator
        g.setChoice ("osc2_rm_source", "Osc 1");
        g.set ("osc2_rm_amount", amount);
        g.noteOn (57);
        return g.render (24000 + kN);
    };
    const auto off = powerSpectrum (renderRm (0.0f), 24000, kN);
    const auto on = powerSpectrum (renderRm (1.0f), 24000, kN);
    // 440 x 220 -> 220 and 660; the carrier itself goes away at full depth.
    CHECK (powerAt (on, 660.0, kN) > 1000.0 * powerAt (off, 660.0, kN));
    CHECK (powerAt (on, 220.0, kN) > 1000.0 * powerAt (off, 220.0, kN));
    CHECK (powerAt (on, 440.0, kN) < 0.01 * powerAt (off, 440.0, kN));
}

TEST_CASE ("oscillator hard sync: locks to the master's pitch with little aliasing", "[osc][sync]")
{
    constexpr int kN = 16384;
    Eng g;
    g.set ("osc1_level", -60.0f);
    g.set ("osc2_enable", 1.0f);
    g.set ("osc2_position", 0.33f);   // a brighter frame than the sine
    g.set ("osc2_semitone", 7.0f);
    g.set ("osc2_fine", 31.0f);       // an unrelated ratio: without sync the output is inharmonic to 440
    g.setChoice ("osc2_sync_source", "Osc 1");
    g.noteOn (81);                    // 880 Hz master: a high note, the hard case for aliasing
    const auto out = g.render (24000 + kN);
    CHECK (finiteAndBounded (out, 4.0f));
    const auto p = powerSpectrum (out, 24000, kN);
    CHECK (inharmonicDb (p, 880.0, kN) < -30.0);

    // Without sync the same oscillator is not periodic at 880 Hz.
    g.setChoice ("osc2_sync_source", "Off");
    const auto free = g.render (24000 + kN);
    CHECK (inharmonicDb (powerSpectrum (free, 24000, kN), 880.0, kN) > -10.0);
}

TEST_CASE ("cross-modulation loops render (one block late) without blowing up", "[osc][fm][sync]")
{
    Eng g;
    g.set ("osc2_enable", 1.0f);
    g.set ("osc3_enable", 1.0f);
    g.setChoice ("osc1_fm_source", "Osc 2");
    g.setChoice ("osc2_fm_source", "Osc 1");
    g.set ("osc1_fm_amount", 1.0f);
    g.set ("osc2_fm_amount", 1.0f);
    g.setChoice ("osc3_sync_source", "Osc 3");  // self-sync = no sync
    g.setChoice ("osc3_rm_source", "Noise");
    g.set ("osc3_rm_amount", 1.0f);
    g.noteOn (60);
    g.noteOn (64);
    const auto out = g.render (48000);
    CHECK (finiteAndBounded (out, 8.0f));
    CHECK (rms (out, 4800) > 1.0e-3);
}

//==============================================================================
TEST_CASE ("tuning: Scala scales and keyboard maps give the right pitches", "[tuning]")
{
    tuning::Scale scale;
    juce::String error;
    REQUIRE (tuning::parseScl ("! just.scl\n!\nJust major\n 7\n!\n9/8\n5/4\n4/3\n3/2\n5/3\n15/8\n2/1\n", scale, error));
    CHECK (scale.cents.size() == 7);
    CHECK (scale.cents[3] == Approx (701.955).margin (0.01));

    const auto linear = tuning::buildTable (scale, {});
    CHECK (linear[60] == Approx (60.0f));                                  // degree 0 at middle C
    CHECK (linear[64] == Approx (60.0 + 12.0 * std::log2 (1.5)).margin (1e-3));  // 7 notes per octave: key 64 = degree 4
    CHECK (linear[67] == Approx (72.0f).margin (1e-3));                    // key 67 = the octave

    // Cents values and a .kbm: a 12-key map with two unmapped keys, A = 432 Hz.
    REQUIRE (tuning::parseScl ("Quarter test\n2\n150.0\n1200.0\n", scale, error));
    tuning::KeyboardMap map;
    REQUIRE (tuning::parseKbm ("! map\n3\n0\n127\n60\n69\n432.0\n2\n0\n1\nx\n", map, error));
    CHECK (map.size == 3);
    CHECK (map.map[2] == -1);
    const auto mapped = tuning::buildTable (scale, map);
    CHECK (std::isnan (mapped[62]));                                     // the 'x' key is not played
    CHECK (tuning::hzForPitch (mapped[69]) == Approx (432.0f).margin (0.01));
    CHECK (mapped[61] - mapped[60] == Approx (1.5f).margin (1e-3));      // 150 cents

    CHECK (! tuning::parseScl ("bad\nnot a number\n", scale, error));
    CHECK (error.isNotEmpty());
}

TEST_CASE ("tuning: AnaMark .tun files and the built-ins", "[tuning]")
{
    std::array<double, tuning::kNumNotes> freqs {};
    juce::String name, error;
    REQUIRE (tuning::parseTun ("; test\n[Tuning]\nnote 69 = 6950\nnote 60 = 6000\n", freqs, name, error));
    CHECK (freqs[69] == Approx (hzForNote (69.5)).epsilon (1e-6));
    CHECK (freqs[60] == Approx (hzForNote (60.0)).epsilon (1e-6));
    CHECK (freqs[61] == Approx (hzForNote (61.0)).epsilon (1e-6));  // unlisted notes stay at 100 cents a key

    TuningData t;
    t.name = "tun test";
    t.tun = "[Exact Tuning]\nnote 69 = 6950\n";
    tuning::PitchTable table {};
    REQUIRE (tuning::tableFor (t, table, error));
    CHECK (table[69] == Approx (69.5f).margin (1e-4));

    for (const auto& b : tuning::builtIns())
    {
        TuningData d;
        d.name = b.name;
        d.scl = b.scl;
        INFO (b.name);
        CHECK (tuning::tableFor (d, table, error));
        CHECK (table[60] == Approx (60.0f).margin (1e-4));
    }
    CHECK (tuning::tableFor ({}, table, error));
    CHECK (table == tuning::standardTable());
}

TEST_CASE ("tuning: the processor plays tuned notes and stores the tuning in the preset", "[tuning][engine][presets]")
{
    AutoSynthProcessor proc;
    proc.prepareToPlay (kRate, kBlock);
    for (const auto& [id, v] : std::initializer_list<std::pair<const char*, float>> {
             { "filter1_enable", 0.0f }, { "filter2_enable", 0.0f }, { "reverb_enable", 0.0f }, { "chorus_enable", 0.0f },
             { "delay_enable", 0.0f }, { "osc1_phase_random", 0.0f }, { "sub_level", -60.0f }, { "noise_level", -60.0f } })
        proc.setParameterValue (id, v);

    TuningData just;
    just.name = "Just Intonation";
    for (const auto& b : tuning::builtIns())
        if (juce::String (b.name) == just.name)
            just.scl = b.scl;
    REQUIRE (just.scl.isNotEmpty());
    REQUIRE (proc.setTuning (just));

    auto play = [&proc] (int note)
    {
        juce::AudioBuffer<float> buffer (2, kBlock);
        juce::MidiBuffer on, none, off;
        on.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0);
        std::vector<float> out;
        for (int b = 0; b < 200; ++b)
        {
            proc.processBlock (buffer, b == 0 ? on : none);
            out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + kBlock);
        }
        off.addEvent (juce::MidiMessage::allNotesOff (1), 0);
        for (int b = 0; b < 100; ++b)
            proc.processBlock (buffer, b == 0 ? off : none);
        return out;
    };
    // E above middle C: a pure major third (5/4) is 13.7 cents flat of equal temperament.
    CHECK (zeroCrossingHz (play (64), 9600) == Approx (261.6256 * 1.25).epsilon (0.002));

    // Round trip through a preset (JSON) and into a new processor.
    const auto json = preset::toJson (proc.getCurrentPreset());
    preset::Preset loaded;
    const auto report = preset::fromJson (json, loaded);
    CHECK (report.ok);
    CHECK (report.invalidTuning.isEmpty());
    CHECK (loaded.tuning == just);
    AutoSynthProcessor other;
    other.applyPreset (loaded);
    CHECK (other.getTuning() == just);

    // A broken tuning in a file is reported and ignored; old presets (no key) stay standard.
    auto broken = juce::JSON::parse (json);
    broken.getProperty ("tuning", {}).getDynamicObject()->setProperty ("scl", "nonsense");
    preset::Preset bad;
    CHECK (! preset::fromJson (juce::JSON::toString (broken), bad).invalidTuning.isEmpty());
    CHECK (bad.tuning.isStandard());
    auto old = juce::JSON::parse (json);
    old.getDynamicObject()->removeProperty ("tuning");
    preset::Preset plain;
    CHECK (preset::fromJson (juce::JSON::toString (old), plain).ok);
    CHECK (plain.tuning.isStandard());
}

//==============================================================================
TEST_CASE ("multiband compressor: neutral settings pass the signal flat", "[fx][comp][multiband]")
{
    auto p = preset::defaultValues();
    p[(size_t) idx ("comp_enable")] = 1.0f;
    p[(size_t) idx ("comp_mode")] = choiceIndex ("comp_mode", "Multiband");
    p[(size_t) idx ("comp_downward")] = 0.0f;
    p[(size_t) idx ("comp_upward")] = 0.0f;
    for (const double f : { 60.0, 120.0, 400.0, 2500.0, 8000.0 })
    {
        EffectsChain fx;
        fx.prepare (kRate);
        const auto in = sine (f, 0.25, 24000);
        const auto out = runChain (fx, p, in);
        INFO ("f = " << f);
        // LR4 bands with the low band phase-matched: the sum is flat (all-pass), so the level stays.
        CHECK (rms (out, 12000) == Approx (rms (in, 12000)).epsilon (0.03));
    }
}

TEST_CASE ("multiband compressor: pushes loud bands down and lifts quiet bands up", "[fx][comp][multiband]")
{
    auto p = preset::defaultValues();
    p[(size_t) idx ("comp_enable")] = 1.0f;
    p[(size_t) idx ("comp_mode")] = choiceIndex ("comp_mode", "Multiband");

    {   // Loud low band (-6 dBFS at 60 Hz, threshold -20 dB): downward compression.
        EffectsChain fx;
        fx.prepare (kRate);
        const auto in = sine (60.0, 0.5, 48000);
        const auto out = runChain (fx, p, in);
        CHECK (fx.multibandGainDb()[0] < -3.0f);
        CHECK (rms (out, 24000) < 0.7 * rms (in, 24000));
        CHECK (finiteAndBounded (out, 2.0f));
    }
    {   // Quiet high band (-50 dBFS at 6 kHz, upward threshold -40 dB): upward compression.
        EffectsChain fx;
        fx.prepare (kRate);
        const auto in = sine (6000.0, 0.003, 48000);
        const auto out = runChain (fx, p, in);
        CHECK (fx.multibandGainDb()[2] > 3.0f);
        CHECK (fx.multibandGainDb()[2] <= 18.01f);  // the upward gain is capped
        CHECK (rms (out, 24000) > 1.4 * rms (in, 24000));
    }
    {   // Silence is not pumped up into noise (upward gain fades out at the bottom).
        EffectsChain fx;
        fx.prepare (kRate);
        const auto out = runChain (fx, p, std::vector<float> (24000, 0.0f));
        CHECK (rms (out) < 1.0e-6);
    }
    {   // The band gain trims a band.
        auto q = p;
        q[(size_t) idx ("comp_downward")] = 0.0f;
        q[(size_t) idx ("comp_upward")] = 0.0f;
        q[(size_t) idx ("comp_mid_gain")] = -12.0f;
        EffectsChain fx;
        fx.prepare (kRate);
        const auto in = sine (700.0, 0.25, 24000);
        const auto out = runChain (fx, q, in);
        CHECK (20.0 * std::log10 (rms (out, 12000) / rms (in, 12000)) == Approx (-12.0).margin (0.7));
    }
}

TEST_CASE ("compressor: single mode is unchanged by the multiband controls", "[fx][comp]")
{
    auto p = preset::defaultValues();
    p[(size_t) idx ("comp_enable")] = 1.0f;
    const auto in = sine (200.0, 0.5, 24000);
    EffectsChain a, b;
    a.prepare (kRate);
    b.prepare (kRate);
    const auto outA = runChain (a, p, in);
    auto q = p;
    q[(size_t) idx ("comp_low_gain")] = 12.0f;
    q[(size_t) idx ("comp_low_threshold")] = -50.0f;
    const auto outB = runChain (b, q, in);
    CHECK (outA == outB);
}

TEST_CASE ("compressor layout: multiband knobs only show in Multiband mode", "[ui][comp][multiband]")
{
    const auto layout = ui::buildMainLayout (parameterList());
    const ui::Section* comp = nullptr;
    for (const auto& s : layout.effects)
        for (const auto& slot : s.slots)
            if (slot.param == idx ("comp_mode"))
                comp = &s;
    REQUIRE (comp != nullptr);
    int multibandOnly = 0, singleOnly = 0;
    for (const auto& slot : comp->slots)
    {
        if (slot.showWhen == idx ("comp_mode") && slot.showWhenValue == 1)
            ++multibandOnly;
        if (slot.param == idx ("comp_threshold"))
        {
            CHECK (slot.showWhen == idx ("comp_mode"));
            CHECK (slot.showWhenValue == 0);
            ++singleOnly;
        }
    }
    CHECK (multibandOnly >= 14);
    CHECK (singleOnly == 1);
}

//==============================================================================
TEST_CASE ("drawn LFO shapes: tables follow the curve and the built-ins are bipolar", "[lfo][drawn]")
{
    LfoShapeData s;
    s.name = "Hump";
    s.curve.points = { { 0.0f, -1.0f }, { 0.5f, 1.0f }, { 1.0f, -1.0f } };
    s.curve.bends = { 0.0f, 0.0f };
    std::array<float, dsp::kLfoTableSize + 1> raw {};
    lfo::renderTable (s.curve, raw.data());
    CHECK (raw.front() == Approx (-1.0f));
    CHECK (raw[dsp::kLfoTableSize / 2] == Approx (1.0f));
    CHECK (raw[dsp::kLfoTableSize / 4] == Approx (0.0f).margin (1e-4));

    dsp::LfoTable table;
    for (size_t i = 0; i < table.size(); ++i)
        table[i].store (raw[i]);
    dsp::LfoState st;
    st.reset (0.25f, 1);
    CHECK (st.value (dsp::kLfoCustom, table.data()) == Approx (0.0f).margin (1e-3));
    st.advance (dsp::kLfoCustom, 0.25f, table.data());
    CHECK (st.value (dsp::kLfoCustom, table.data()) == Approx (1.0f).margin (1e-3));

    REQUIRE (lfo::drawnNames().size() == dsp::kLfoNumDrawn);
    for (int k = 0; k < dsp::kLfoNumDrawn; ++k)
    {
        const auto* t = dsp::LfoState::tableFor (dsp::kLfoFirstDrawn + k);
        REQUIRE (t != nullptr);
        float lo = 2.0f, hi = -2.0f;
        for (int i = 0; i <= dsp::kLfoTableSize; ++i)
        {
            lo = std::min (lo, t[i].load());
            hi = std::max (hi, t[i].load());
        }
        INFO (lfo::drawnNames()[k]);
        CHECK (lo >= -1.0f);
        CHECK (hi <= 1.0f);
        CHECK (hi - lo > 1.0f);
        CHECK (choiceIndex ("lfo1_shape", lfo::drawnNames()[k].toRawUTF8()) == (float) (dsp::kLfoFirstDrawn + k));
    }
    CHECK (choiceIndex ("lfo1_shape", "Custom") == (float) dsp::kLfoCustom);
    CHECK (dsp::LfoState::tableFor (dsp::kLfoSine) == nullptr);

    // Duck starts down and recovers (the bend makes it reach the top early).
    const auto* duck = dsp::LfoState::tableFor (dsp::kLfoFirstDrawn);
    CHECK (duck[0].load() < -0.9f);
    CHECK (duck[dsp::kLfoTableSize / 2].load() > 0.3f);
}

TEST_CASE ("drawn LFO shapes: saved in presets, sanitised on load, played by Custom", "[lfo][drawn][presets]")
{
    AutoSynthProcessor proc;
    proc.prepareToPlay (kRate, kBlock);
    LfoShapeData s;
    s.name = "Wobble";
    s.curve.points = { { 0.0f, 0.0f }, { 0.3f, 1.0f }, { 0.6f, -0.5f }, { 1.0f, 0.0f } };
    s.curve.bends = { 0.3f, -0.2f, 0.0f };
    proc.setLfoShape (1, s);
    CHECK (proc.getLfoShape (1) == s);

    const auto json = preset::toJson (proc.getCurrentPreset());
    CHECK (json.contains ("\"lfo_shapes\""));
    preset::Preset loaded;
    const auto report = preset::fromJson (json, loaded);
    CHECK (report.ok);
    CHECK (report.invalidLfoShapes.isEmpty());
    CHECK (loaded.lfoShapes[1].name == "Wobble");
    CHECK (loaded.lfoShapes[1].curve.points.size() == 4);
    CHECK (loaded.lfoShapes[1].curve.bends[0] == Approx (0.3f));
    CHECK (! loaded.lfoShapes[0].isValid());

    // Out-of-range points are put back in range; an unreadable shape is reported.
    LfoShapeData wild;
    REQUIRE (lfo::fromVar (juce::JSON::parse (R"({"name":"Wild","points":[[0.5,3],[0.2,-4],[1,0]],"bends":[5,0]})"), wild));
    CHECK (wild.curve.points.front().x == 0.0f);
    CHECK (wild.curve.points.back().x == 1.0f);
    for (const auto& pt : wild.curve.points)
        CHECK (std::abs (pt.y) <= 1.0f);
    for (const auto b : wild.curve.bends)
        CHECK (std::abs (b) <= 1.0f);
    auto broken = juce::JSON::parse (json);
    broken.getProperty ("lfo_shapes", {}).getDynamicObject()->setProperty ("lfo3", "nonsense");
    preset::Preset bad;
    CHECK (preset::fromJson (juce::JSON::toString (broken), bad).invalidLfoShapes.size() == 1);

    // In the engine: LFO 1 on Custom, routed to osc 1's level; a flat-top shape vs a flat-bottom one.
    auto level = [] (float y)
    {
        Eng g;
        g.setChoice ("lfo1_shape", "Custom");
        g.setChoice ("mod1_source", "LFO 1");
        const auto& dests = choices::modDestinations();
        g.set ("mod1_destination", (float) (std::find (dests.begin(), dests.end(), "osc1_level") - dests.begin()));
        g.set ("mod1_amount", 1.0f);
        g.set ("osc1_level", -24.0f);
        draw::Curve c;
        c.points = { { 0.0f, y }, { 1.0f, y } };
        c.bends = { 0.0f };
        g.e.setLfoShape (0, c);
        g.noteOn (60);
        return rms (g.render (24000), 9600);
    };
    CHECK (level (1.0f) > 2.0 * level (-1.0f));
}

TEST_CASE ("Perlin and Lorenz LFOs: bounded, smooth and repeatable from a seed", "[lfo][random]")
{
    for (const int shape : { (int) dsp::kLfoPerlin, (int) dsp::kLfoLorenz })
    {
        INFO ("shape " << shape);
        dsp::LfoState a, b, c;
        a.reset (0.0f, 1234);
        b.reset (0.0f, 1234);
        c.reset (0.0f, 99);
        float prev = a.value (shape), maxStep = 0.0f, lo = 2.0f, hi = -2.0f;
        double diff = 0.0;
        for (int i = 0; i < 20000; ++i)
        {
            const float va = a.advance (shape, 0.002f), vb = b.advance (shape, 0.002f), vc = c.advance (shape, 0.002f);
            REQUIRE (std::isfinite (va));
            CHECK (va == vb);
            diff += std::abs (va - vc);
            maxStep = std::max (maxStep, std::abs (va - prev));
            lo = std::min (lo, va);
            hi = std::max (hi, va);
            prev = va;
        }
        CHECK (lo >= -1.0f);
        CHECK (hi <= 1.0f);
        CHECK (hi - lo > 0.5f);          // it moves
        CHECK (maxStep < 0.1f);          // and moves smoothly (500 steps per cycle)
        CHECK (diff / 20000.0 > 0.05);   // another seed gives another path
    }
}

//==============================================================================
TEST_CASE ("reverb: modulation and shelves change the tail and stay stable", "[fx][reverb]")
{
    auto base = preset::defaultValues();
    base[(size_t) idx ("reverb_enable")] = 1.0f;
    base[(size_t) idx ("reverb_mix")] = 1.0f;
    base[(size_t) idx ("reverb_decay")] = 4.0f;
    auto tail = [] (const std::vector<float>& p, std::vector<float> in)
    {
        EffectsChain fx;
        fx.prepare (kRate);
        in.resize (96000, 0.0f);
        return runChain (fx, p, in);
    };
    const auto burst = sine (300.0, 0.5, 2400);
    const auto plain = tail (base, burst);

    auto modulated = base;
    modulated[(size_t) idx ("reverb_mod_depth")] = 1.0f;
    modulated[(size_t) idx ("reverb_mod_rate")] = 5.0f;
    const auto mod = tail (modulated, burst);
    CHECK (finiteAndBounded (mod, 4.0f));
    CHECK (rms (mod, 24000) > 1.0e-3);
    double d = 0.0;
    for (size_t i = 24000; i < mod.size(); ++i)
        d += std::abs (mod[i] - plain[i]);
    CHECK (d / (double) (mod.size() - 24000) > 0.05 * rms (plain, 24000));

    // A low burst through a -18 dB low shelf (at 800 Hz) comes out much quieter; the high shelf
    // leaves it alone.
    const auto low = sine (100.0, 0.5, 4800);
    auto lowCut = base;
    lowCut[(size_t) idx ("reverb_low_shelf_freq")] = 800.0f;
    lowCut[(size_t) idx ("reverb_low_shelf_gain")] = -18.0f;
    auto highCut = base;
    highCut[(size_t) idx ("reverb_high_shelf_gain")] = -18.0f;
    const double ref = rms (tail (base, low), 4800, 48000);
    CHECK (rms (tail (lowCut, low), 4800, 48000) < 0.3 * ref);
    CHECK (rms (tail (highCut, low), 4800, 48000) == Approx (ref).epsilon (0.15));

    // Extreme settings stay finite.
    auto extreme = modulated;
    extreme[(size_t) idx ("reverb_decay")] = parameterList()[(size_t) idx ("reverb_decay")].max;
    extreme[(size_t) idx ("reverb_low_shelf_gain")] = 12.0f;
    extreme[(size_t) idx ("reverb_high_shelf_gain")] = 12.0f;
    CHECK (finiteAndBounded (tail (extreme, burst), 50.0f));
}

//==============================================================================
TEST_CASE ("the AI reads the tuning name and drawn shape names", "[ai][tuning][lfo]")
{
    auto values = preset::defaultValues();
    values[(size_t) idx ("lfo2_shape")] = (float) dsp::kLfoCustom;
    ai::PatchToolbox box (values);
    auto r = juce::JSON::parse (box.execute ("get_patch", juce::var()).result);
    CHECK (r.getProperty ("tuning", {}).isVoid());
    ai::PatchExtras extras;
    extras.tuningName = "Werckmeister III";
    extras.customShapeNames[1] = "Wobble";
    box.setExtras (extras);
    r = juce::JSON::parse (box.execute ("get_patch", juce::var()).result);
    CHECK (r.getProperty ("tuning", {}).toString() == "Werckmeister III");
    const auto* shapes = r.getProperty ("lfo_custom_shapes", {}).getArray();
    REQUIRE (shapes != nullptr);
    REQUIRE (shapes->size() == 1);
    CHECK ((int) (*shapes)[0].getProperty ("lfo", 0) == 2);
    CHECK ((*shapes)[0].getProperty ("custom_shape", {}).toString() == "Wobble");

    // The AI can pick the built-in drawn shapes and the new random LFOs by name.
    const auto set = box.execute ("set_parameters", juce::JSON::parse (R"({"values":{"lfo1_shape":"Bounce","lfo3_shape":"Lorenz","osc2_sync_source":"Osc 1"}})"));
    CHECK (! set.isError);
    const auto prompt = ai::buildSystemPrompt();
    CHECK (prompt.contains ("Perlin"));
    CHECK (prompt.contains ("Bounce"));
    CHECK (prompt.contains ("comp_{low,mid,high}_"));
    CHECK (prompt.contains ("osc1_fm_source"));
    CHECK (prompt.length() < 30000);
}

TEST_CASE ("batch 3 features do not allocate on the audio thread", "[engine][realtime]")
{
    using namespace alloc_tracking;
    AutoSynthProcessor proc;
    proc.prepareToPlay (kRate, kBlock);
    for (const auto& [id, v] : std::initializer_list<std::pair<const char*, float>> {
             { "osc2_enable", 1.0f }, { "osc3_enable", 1.0f }, { "osc2_fm_amount", 0.6f }, { "osc3_rm_amount", 0.5f },
             { "comp_enable", 1.0f }, { "reverb_enable", 1.0f }, { "reverb_mod_depth", 0.7f },
             { "reverb_low_shelf_gain", -6.0f }, { "reverb_high_shelf_gain", 3.0f }, { "oversampling", 1.0f } })
        proc.setParameterValue (id, v);
    proc.setParameterValue ("osc2_fm_source", choiceIndex ("osc2_fm_source", "Osc 1"));
    proc.setParameterValue ("osc3_rm_source", choiceIndex ("osc3_rm_source", "Osc 2"));
    proc.setParameterValue ("osc3_sync_source", choiceIndex ("osc3_sync_source", "Osc 1"));
    proc.setParameterValue ("comp_mode", choiceIndex ("comp_mode", "Multiband"));
    proc.setParameterValue ("lfo1_shape", choiceIndex ("lfo1_shape", "Lorenz"));
    proc.setParameterValue ("lfo2_shape", choiceIndex ("lfo2_shape", "Perlin"));
    proc.setParameterValue ("lfo3_shape", choiceIndex ("lfo3_shape", "Bounce"));
    proc.setParameterValue ("lfo4_shape", choiceIndex ("lfo4_shape", "Custom"));
    TuningData t;
    t.name = "19-EDO";
    for (const auto& b : tuning::builtIns())
        if (juce::String (b.name) == t.name)
            t.scl = b.scl;
    REQUIRE (proc.setTuning (t));

    juce::AudioBuffer<float> buffer (2, kBlock);
    juce::MidiBuffer start, none;
    start.addEvent (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100), 0);
    start.addEvent (juce::MidiMessage::noteOn (1, 55, (juce::uint8) 100), 3);
    proc.processBlock (buffer, start);

    allocationCount = 0;
    trackAllocations = true;
    for (int b = 0; b < 40; ++b)
    {
        proc.processBlock (buffer, none);
        if (b == 10)
            *proc.getState().getRawParameterValue ("comp_mode") = 0.0f;  // switch modes while playing
    }
    trackAllocations = false;
    CHECK (allocationCount.load() == 0);
    CHECK (buffer.getMagnitude (0, 0, kBlock) > 0.0f);
}
