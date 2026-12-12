// Tests for the engine upgrades: oversampling, user wavetable import, presets with embedded
// wavetables, and per-voice modulation.

#include "dsp/UserWavetable.h"
#include "engine/SynthEngine.h"
#include "plugin/PluginProcessor.h"
#include "preset/Preset.h"

#include <juce_dsp/juce_dsp.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <thread>

using namespace autosynth;

namespace
{
constexpr double kRate = 48000.0;
constexpr int kBlockSize = 256;
constexpr double kTwoPiD = 6.283185307179586;

struct Synth
{
    AutoSynthProcessor proc;
    juce::AudioBuffer<float> buffer { 2, kBlockSize };

    Synth()
    {
        proc.prepareToPlay (kRate, kBlockSize);
        set ("osc1_phase_random", 0.0f);  // deterministic waveforms
        settle();
    }

    // Jumps every parameter to its target (no smoothing glide), as after a preset load.
    void settle() { proc.prepareToPlay (kRate, kBlockSize); }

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

    // Renders `samples` samples (left channel returned, right appended if stereo is wanted).
    std::vector<float> render (int samples, juce::MidiBuffer midi = {}, std::vector<float>* right = nullptr)
    {
        std::vector<float> out;
        out.reserve ((size_t) samples);
        for (int pos = 0; pos < samples; pos += kBlockSize)
        {
            buffer.clear();
            proc.processBlock (buffer, midi);
            midi.clear();
            const int n = std::min (kBlockSize, samples - pos);
            out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + n);
            if (right != nullptr)
                right->insert (right->end(), buffer.getReadPointer (1), buffer.getReadPointer (1) + n);
        }
        return out;
    }
};

juce::MidiBuffer noteOn (int note, int velocity = 100)
{
    juce::MidiBuffer m;
    m.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) velocity), 0);
    return m;
}

double rms (const std::vector<float>& x)
{
    double s = 0.0;
    for (float v : x)
        s += (double) v * v;
    return std::sqrt (s / (double) std::max<size_t> (1, x.size()));
}

double rmsDiff (const std::vector<float>& a, const std::vector<float>& b)
{
    REQUIRE (a.size() == b.size());
    double s = 0.0;
    for (size_t i = 0; i < a.size(); ++i)
        s += ((double) a[i] - b[i]) * ((double) a[i] - b[i]);
    return std::sqrt (s / (double) a.size());
}

// Energy that is not at a harmonic of f0, relative to the harmonic energy (dB), between 20 Hz
// and 18 kHz. Aliasing folds partials back to inharmonic frequencies, so this measures it.
double aliasingDb (const std::vector<float>& x, double f0)
{
    constexpr int order = 14, size = 1 << order;
    REQUIRE ((int) x.size() >= size);
    juce::dsp::FFT fft (order);
    std::vector<float> data ((size_t) size * 2, 0.0f);
    for (int i = 0; i < size; ++i)
    {
        // 4-term Blackman-Harris window (sidelobes below -92 dB).
        const double t = kTwoPiD * i / (size - 1);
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
        if (std::abs (f - k * f0) <= 6.0 * binHz)
            harmonic += power;
        else
            other += power;
    }
    return 10.0 * std::log10 ((other + 1.0e-30) / (harmonic + 1.0e-30));
}

// Minimal WAV writer (32-bit float, mono), optionally with a Serum-style 'clm ' chunk.
juce::MemoryBlock makeWav (const std::vector<float>& samples, int clmFrameSize)
{
    juce::MemoryOutputStream out;
    auto chunk = [&] (const char* id, const juce::MemoryBlock& body)
    {
        out.write (id, 4);
        out.writeInt ((int) body.getSize());
        out.write (body.getData(), body.getSize());
        if (body.getSize() % 2 == 1)
            out.writeByte (0);
    };
    juce::MemoryOutputStream fmt;
    fmt.writeShort (3);  // IEEE float
    fmt.writeShort (1);
    fmt.writeInt ((int) kRate);
    fmt.writeInt ((int) kRate * 4);
    fmt.writeShort (4);
    fmt.writeShort (32);
    juce::MemoryOutputStream body;
    chunk ("fmt ", fmt.getMemoryBlock());
    if (clmFrameSize > 0)
    {
        const juce::String text = "<!>" + juce::String (clmFrameSize) + " 10000000 wavetable (www.xferrecords.com)";
        chunk ("clm ", juce::MemoryBlock (text.toRawUTF8(), text.getNumBytesAsUTF8()));
    }
    chunk ("data", juce::MemoryBlock (samples.data(), samples.size() * sizeof (float)));
    const auto content = out.getMemoryBlock();

    juce::MemoryOutputStream wav;
    wav.write ("RIFF", 4);
    wav.writeInt ((int) content.getSize() + 4);
    wav.write ("WAVE", 4);
    wav.write (content.getData(), content.getSize());
    return wav.getMemoryBlock();
}

// One cycle of a shape at `length` samples.
std::vector<float> cycle (int length, int shape)
{
    std::vector<float> c ((size_t) length);
    for (int i = 0; i < length; ++i)
    {
        const double p = (double) i / length;
        switch (shape)
        {
            case 0: c[(size_t) i] = (float) std::sin (kTwoPiD * p); break;            // sine
            case 1: c[(size_t) i] = (float) (2.0 * p - 1.0); break;                   // saw
            case 2: c[(size_t) i] = p < 0.5 ? 1.0f : -1.0f; break;                    // square
            default: c[(size_t) i] = (float) (1.0 - 4.0 * std::abs (p - 0.5)); break; // triangle
        }
    }
    return c;
}

// Correlation of two equally long signals (1 = same shape).
double correlation (const float* a, const float* b, int n)
{
    double ab = 0.0, aa = 0.0, bb = 0.0;
    for (int i = 0; i < n; ++i)
    {
        ab += (double) a[i] * b[i];
        aa += (double) a[i] * a[i];
        bb += (double) b[i] * b[i];
    }
    return ab / std::sqrt (aa * bb + 1.0e-30);
}

// A small user table: sine frame then square frame.
WavetableData twoFrameTable()
{
    std::vector<float> s;
    for (int shape : { 0, 2 })
    {
        const auto c = cycle (2048, shape);
        s.insert (s.end(), c.begin(), c.end());
    }
    const auto r = wavetable_import::fromSamples (s.data(), (int) s.size(), 2048, "Sine To Square");
    REQUIRE (r.ok);
    return r.data;
}
} // namespace

//==============================================================================
TEST_CASE ("oversampling factor follows the parameter and offline rendering uses 4x", "[oversampling]")
{
    Synth s;
    s.setChoice ("oversampling", "1x");
    s.render (kBlockSize);
    CHECK (s.proc.getOversamplingFactor() == 1);
    s.setChoice ("oversampling", "2x");
    s.render (kBlockSize);
    CHECK (s.proc.getOversamplingFactor() == 2);
    s.setChoice ("oversampling", "4x");
    s.render (kBlockSize);
    CHECK (s.proc.getOversamplingFactor() == 4);

    s.setChoice ("oversampling", "1x");
    s.proc.setNonRealtime (true);
    s.render (kBlockSize);
    CHECK (s.proc.getOversamplingFactor() == 4);
    s.proc.setNonRealtime (false);
    s.render (kBlockSize);
    CHECK (s.proc.getOversamplingFactor() == 1);
}

TEST_CASE ("oversampling reduces aliasing of a high saw", "[oversampling]")
{
    const int note = 100;  // 2637 Hz: high enough that its upper partials fold back
    const double f0 = 440.0 * std::pow (2.0, (note - 69) / 12.0);

    auto measure = [&] (const char* factor, const char* what)
    {
        Synth s;
        s.setChoice ("oversampling", factor);
        s.set ("filter1_enable", 0.0f);
        s.set ("osc1_position", 2.0f / 3.0f);  // Basic Shapes: saw
        s.set ("master_volume", -12.0f);
        if (std::string (what) == "distortion")
        {
            s.set ("dist_enable", 1.0f);
            s.setChoice ("dist_type", "Hard Clip");
            s.set ("dist_drive", 24.0f);
            s.set ("dist_tone", 20000.0f);
        }
        else if (std::string (what) == "sync")
        {
            s.setChoice ("osc1_warp_mode", "Sync");
            s.set ("osc1_warp_amount", 0.6f);
        }
        else if (std::string (what) == "filter drive")
        {
            s.set ("filter1_enable", 1.0f);
            s.set ("filter1_cutoff", 20000.0f);
            s.set ("filter1_drive", 24.0f);
        }
        const auto x = s.render (48000, noteOn (note));
        return aliasingDb (x, f0);
    };

    for (const char* what : { "distortion", "sync", "filter drive" })
    {
        const double a1 = measure ("1x", what);
        const double a2 = measure ("2x", what);
        const double a4 = measure ("4x", what);
        INFO (what << ": aliased energy 1x " << a1 << " dB, 2x " << a2 << " dB, 4x " << a4 << " dB");
        // Measured on macOS arm64: about 7-10 dB less at 2x and 13-16 dB less at 4x.
        CHECK (a2 < a1 - 5.0);
        CHECK (a4 < a1 - 10.0);
        CHECK (a4 < a2);
    }
}

TEST_CASE ("oversampling keeps level and tuning", "[oversampling]")
{
    // A plain note (no nonlinearity) sounds the same at every factor, apart from the
    // decimation filter's small delay.
    auto level = [] (const char* factor, bool noise)
    {
        Synth s;
        s.setChoice ("oversampling", factor);
        if (noise)
        {
            s.set ("osc1_enable", 0.0f);
            s.set ("noise_enable", 1.0f);
            s.set ("noise_level", 1.0f);
            s.set ("filter1_cutoff", 4000.0f);
        }
        const auto x = s.render (24000, noteOn (60));
        return rms (std::vector<float> (x.begin() + 12000, x.end()));
    };
    for (bool noise : { false, true })
    {
        const double l1 = level ("1x", noise), l2 = level ("2x", noise), l4 = level ("4x", noise);
        INFO ((noise ? "noise" : "sine") << ": " << l1 << " " << l2 << " " << l4);
        CHECK (std::abs (20.0 * std::log10 (l2 / l1)) < (noise ? 1.5 : 0.2));
        CHECK (std::abs (20.0 * std::log10 (l4 / l1)) < (noise ? 1.5 : 0.2));
    }
}

//==============================================================================
TEST_CASE ("wavetable import: single-cycle files", "[wavetable][import]")
{
    SECTION ("a 600-sample saw (any length) becomes one 2048-sample frame")
    {
        const auto wav = makeWav (cycle (600, 1), 0);
        const auto r = wavetable_import::fromMemory (wav.getData(), wav.getSize(), "Saw600");
        REQUIRE (r.ok);
        CHECK (r.sourceFrameSize == 600);
        CHECK (r.data.numFrames == 1);
        CHECK (r.data.samples.size() == 2048);
        CHECK (r.data.name == "Saw600");
        auto expected = cycle (2048, 1);
        CHECK (correlation (r.data.samples.data(), expected.data(), 2048) > 0.99);
        float peak = 0.0f;
        double mean = 0.0;
        for (float v : r.data.samples)
        {
            peak = std::max (peak, std::abs (v));
            mean += v;
        }
        CHECK (std::abs (peak - 1.0f) < 1.0e-5f);
        CHECK (std::abs (mean / 2048.0) < 1.0e-4);
    }
    SECTION ("a 512-sample sine (power of two) is resampled cleanly")
    {
        const auto wav = makeWav (cycle (512, 0), 0);
        const auto r = wavetable_import::fromMemory (wav.getData(), wav.getSize(), "Sine512");
        REQUIRE (r.ok);
        REQUIRE (r.data.numFrames == 1);
        const auto expected = cycle (2048, 0);
        float maxErr = 0.0f;
        for (int i = 0; i < 2048; ++i)
            maxErr = std::max (maxErr, std::abs (r.data.samples[(size_t) i] - expected[(size_t) i]));
        CHECK (maxErr < 1.0e-3f);
    }
    SECTION ("a file on disk, loaded into an oscillator, selects User and plays")
    {
        const auto file = juce::File::createTempFile (".wav");
        const auto wav = makeWav (cycle (1000, 2), 0);
        REQUIRE (file.replaceWithData (wav.getData(), wav.getSize()));
        Synth s;
        juce::String error;
        REQUIRE (s.proc.loadUserWavetableFile (1, file, error));
        CHECK (error.isEmpty());
        CHECK (s.proc.getParameterValue ("osc2_wavetable") == (float) (choices::wavetables().size() - 1));
        REQUIRE (s.proc.getUserWavetable (1) != nullptr);
        CHECK (s.proc.getUserWavetable (1)->numFrames == 1);
        s.set ("osc1_enable", 0.0f);
        s.set ("osc2_enable", 1.0f);
        s.set ("osc2_phase_random", 0.0f);
        CHECK (rms (s.render (9600, noteOn (60))) > 0.01);
        file.deleteFile();
    }
    SECTION ("bad input is rejected with a message")
    {
        const char junk[] = "this is not audio";
        auto r = wavetable_import::fromMemory (junk, sizeof (junk), "junk");
        CHECK_FALSE (r.ok);
        CHECK (r.error.isNotEmpty());
        const std::vector<float> silent (2048, 0.0f);
        const auto wav = makeWav (silent, 0);
        r = wavetable_import::fromMemory (wav.getData(), wav.getSize(), "silent");
        CHECK_FALSE (r.ok);
        Synth s;
        juce::String error;
        CHECK_FALSE (s.proc.loadUserWavetableFile (0, juce::File ("/no/such/file.wav"), error));
        CHECK (error.isNotEmpty());
    }
}

TEST_CASE ("wavetable import: Serum-style multi-frame files", "[wavetable][import]")
{
    SECTION ("2048-sample frames with a 'clm ' chunk")
    {
        std::vector<float> s;
        for (int shape : { 0, 3, 1, 2 })
        {
            const auto c = cycle (2048, shape);
            s.insert (s.end(), c.begin(), c.end());
        }
        const auto wav = makeWav (s, 2048);
        CHECK (wavetable_import::readClmFrameSize (wav.getData(), wav.getSize()) == 2048);
        const auto r = wavetable_import::fromMemory (wav.getData(), wav.getSize(), "Shapes");
        REQUIRE (r.ok);
        CHECK (r.sourceFrameSize == 2048);
        REQUIRE (r.data.numFrames == 4);
        int f = 0;
        for (int shape : { 0, 3, 1, 2 })
        {
            const auto expected = cycle (2048, shape);
            INFO ("frame " << f);
            CHECK (correlation (r.data.samples.data() + f * 2048, expected.data(), 2048) > 0.99);
            ++f;
        }
    }
    SECTION ("2048-sample frames without a chunk are detected from the length")
    {
        std::vector<float> s;
        for (int k = 0; k < 8; ++k)
        {
            const auto c = cycle (2048, k % 4);
            s.insert (s.end(), c.begin(), c.end());
        }
        const auto wav = makeWav (s, 0);
        CHECK (wavetable_import::readClmFrameSize (wav.getData(), wav.getSize()) == 0);
        const auto r = wavetable_import::fromMemory (wav.getData(), wav.getSize(), "Eight");
        REQUIRE (r.ok);
        CHECK (r.data.numFrames == 8);
    }
    SECTION ("the 'clm ' frame size wins over the length heuristic")
    {
        // 3 x 1024 = 3072 samples would otherwise be read as one single cycle.
        std::vector<float> s;
        for (int shape : { 0, 1, 2 })
        {
            const auto c = cycle (1024, shape);
            s.insert (s.end(), c.begin(), c.end());
        }
        const auto wav = makeWav (s, 1024);
        CHECK (wavetable_import::readClmFrameSize (wav.getData(), wav.getSize()) == 1024);
        const auto r = wavetable_import::fromMemory (wav.getData(), wav.getSize(), "Clm1024");
        REQUIRE (r.ok);
        CHECK (r.sourceFrameSize == 1024);
        REQUIRE (r.data.numFrames == 3);
        const auto saw = cycle (2048, 1);
        CHECK (correlation (r.data.samples.data() + 2048, saw.data(), 2048) > 0.99);
    }
    SECTION ("more than 256 frames are thinned to 256")
    {
        std::vector<float> s ((size_t) 300 * 2048);
        for (size_t i = 0; i < s.size(); ++i)
            s[i] = (float) std::sin (kTwoPiD * (double) (i % 2048) / 2048.0);
        const auto r = wavetable_import::fromSamples (s.data(), (int) s.size(), 2048, "Big");
        REQUIRE (r.ok);
        CHECK (r.data.numFrames == UserWavetable::kMaxFrames);
    }
    SECTION ("the position knob morphs through the frames")
    {
        Synth s;
        REQUIRE (s.proc.setUserWavetable (0, twoFrameTable()));
        s.setChoice ("osc1_wavetable", "User");
        s.set ("filter1_enable", 0.0f);
        s.set ("osc1_position", 0.0f);
        const auto sine = s.render (9600, noteOn (48));
        Synth q;
        REQUIRE (q.proc.setUserWavetable (0, twoFrameTable()));
        q.setChoice ("osc1_wavetable", "User");
        q.set ("filter1_enable", 0.0f);
        q.set ("osc1_position", 1.0f);
        const auto square = q.render (9600, noteOn (48));
        // A square at the same peak has ~3 dB more RMS than a sine.
        CHECK (rms (square) > rms (sine) * 1.25);
    }
}

TEST_CASE ("User without an imported table plays Basic Shapes", "[wavetable]")
{
    Synth a, b;
    a.setChoice ("osc1_wavetable", "User");
    b.setChoice ("osc1_wavetable", "Basic Shapes");
    const auto x = a.render (4800, noteOn (60));
    const auto y = b.render (4800, noteOn (60));
    CHECK (rmsDiff (x, y) == 0.0);
    CHECK (rms (x) > 0.01);
}

TEST_CASE ("user wavetables swap safely while the audio thread runs", "[wavetable][realtime]")
{
    Synth s;
    s.setChoice ("osc1_wavetable", "User");
    s.set ("osc1_unison_voices", 4.0f);
    s.render (kBlockSize, noteOn (60));

    std::atomic<bool> stop { false };
    std::thread audio ([&]
    {
        juce::AudioBuffer<float> buf (2, kBlockSize);
        juce::MidiBuffer none;
        while (! stop.load())
        {
            buf.clear();
            s.proc.processBlock (buf, none);
        }
    });
    auto table = twoFrameTable();
    for (int i = 0; i < 41; ++i)  // ends with a table loaded
    {
        if (i % 5 == 4)
            s.proc.clearUserWavetable (0);
        else
        {
            table.name = "T" + juce::String (i);
            REQUIRE (s.proc.setUserWavetable (0, table));
        }
        std::this_thread::sleep_for (std::chrono::milliseconds (2));
    }
    stop = true;
    audio.join();
    CHECK (s.proc.getUserWavetable (0) != nullptr);
    std::vector<float> r;
    const auto l = s.render (4800, {}, &r);
    CHECK (rms (l) > 0.001);
}

//==============================================================================
TEST_CASE ("preset round trip with an embedded user wavetable", "[preset][wavetable]")
{
    Synth a;
    REQUIRE (a.proc.setUserWavetable (1, twoFrameTable()));
    a.set ("osc2_enable", 1.0f);
    a.setChoice ("osc2_wavetable", "User");
    a.set ("osc2_position", 0.4f);
    a.set ("osc2_phase_random", 0.0f);
    const auto json = a.proc.getPresetJson();
    CHECK (json.contains ("\"user_wavetables\""));
    CHECK (json.contains ("float32le-base64"));

    SECTION ("JSON preset")
    {
        preset::Preset p;
        const auto report = preset::fromJson (json, p);
        REQUIRE (report.ok);
        CHECK (report.invalidWavetables.isEmpty());
        CHECK_FALSE (p.wavetables[0].isValid());
        REQUIRE (p.wavetables[1].isValid());
        CHECK (p.wavetables[1] == *a.proc.getUserWavetable (1));  // bit-exact samples and name

        Synth b;
        REQUIRE (b.proc.loadPresetJson (json).ok);
        REQUIRE (b.proc.getUserWavetable (1) != nullptr);
        CHECK (*b.proc.getUserWavetable (1) == *a.proc.getUserWavetable (1));
        CHECK (b.proc.getUserWavetable (0) == nullptr);
        // Same table and parameters: identical audio.
        const auto x = a.render (9600, noteOn (57));
        const auto y = b.render (9600, noteOn (57));
        CHECK (rms (x) > 0.01);
        CHECK (rmsDiff (x, y) < 1.0e-7);
    }
    SECTION ("plugin state (DAW session)")
    {
        juce::MemoryBlock state;
        a.proc.getStateInformation (state);
        Synth b;
        b.proc.setStateInformation (state.getData(), (int) state.getSize());
        REQUIRE (b.proc.getUserWavetable (1) != nullptr);
        CHECK (*b.proc.getUserWavetable (1) == *a.proc.getUserWavetable (1));
    }
    SECTION ("a preset without tables clears them; a damaged entry is reported and ignored")
    {
        Synth b;
        REQUIRE (b.proc.loadPresetJson (json).ok);
        REQUIRE (b.proc.loadPresetJson (preset::toJson ({ "Plain", preset::defaultValues() })).ok);
        CHECK (b.proc.getUserWavetable (1) == nullptr);

        const auto damaged = json.replace ("float32le-base64", "float16-hex");
        preset::Preset p;
        const auto report = preset::fromJson (damaged, p);
        REQUIRE (report.ok);
        CHECK (report.invalidWavetables.contains ("osc2"));
        CHECK_FALSE (p.wavetables[1].isValid());
    }
}

//==============================================================================
namespace
{
// Renders two overlapping notes, or each note on its own, so per-voice processing can be
// checked by superposition: if everything a note goes through is per voice, the two-note
// render equals the sum of the single-note renders.
struct TwoNotes
{
    std::function<void (Synth&)> setup;
    int noteA = 48, noteB = 60, velA = 120, velB = 50;
    int delay = 9600;   // samples between the notes (multiple of the block size)
    int length = 24000;

    std::vector<float> render (bool a, bool b) const
    {
        Synth s;
        setup (s);
        s.settle();
        auto x = s.render (delay, a ? noteOn (noteA, velA) : juce::MidiBuffer {});
        const auto y = s.render (length - delay, b ? noteOn (noteB, velB) : juce::MidiBuffer {});
        x.insert (x.end(), y.begin(), y.end());
        return x;
    }

    // RMS of (both - (a + b)) relative to RMS of both.
    double superpositionError() const
    {
        const auto both = render (true, true), a = render (true, false), b = render (false, true);
        std::vector<float> sum (both.size());
        for (size_t i = 0; i < sum.size(); ++i)
            sum[i] = a[i] + b[i];
        return rmsDiff (both, sum) / rms (both);
    }
};

void basePatch (Synth& s)
{
    s.set ("filter1_enable", 0.0f);
    s.set ("osc1_position", 2.0f / 3.0f);
    s.set ("env2_attack", 0.0f);
    s.set ("env2_decay", 0.15f);
    s.set ("env2_sustain", 0.0f);
}
} // namespace

TEST_CASE ("per-voice distortion: each note is distorted with its own modulation", "[pervoice]")
{
    TwoNotes t;
    auto setup = [] (const char* mode)
    {
        return [mode] (Synth& s)
        {
            basePatch (s);
            s.set ("dist_enable", 1.0f);
            s.setChoice ("dist_type", "Soft Clip");
            s.set ("dist_drive", 6.0f);
            s.setChoice ("dist_mode", mode);
            s.setChoice ("mod1_source", "Env 2");
            s.setChoice ("mod1_destination", "dist_drive");
            s.set ("mod1_amount", 0.6f);
        };
    };
    t.setup = setup ("Per Voice");
    const double perVoice = t.superpositionError();
    t.setup = setup ("Global");
    const double global = t.superpositionError();
    INFO ("superposition error: per voice " << perVoice << ", global " << global);
    CHECK (perVoice < 1.0e-4);
    CHECK (global > 0.05);
}

TEST_CASE ("per-note modulation of master volume applies to each voice", "[pervoice]")
{
    // Env 2 -> master volume: a new note's envelope must not pump the note already playing.
    TwoNotes t;
    t.setup = [] (Synth& s)
    {
        basePatch (s);
        s.setChoice ("mod1_source", "Env 2");
        s.setChoice ("mod1_destination", "master_volume");
        s.set ("mod1_amount", -0.3f);
    };
    CHECK (t.superpositionError() < 1.0e-4);

    // Velocity -> master volume: each note keeps its own velocity scaling.
    t.setup = [] (Synth& s)
    {
        basePatch (s);
        s.setChoice ("mod1_source", "Velocity");
        s.setChoice ("mod1_destination", "master_volume");
        s.set ("mod1_amount", 0.2f);
    };
    CHECK (t.superpositionError() < 1.0e-4);
}

TEST_CASE ("global effects follow the sounding notes, not just the newest one", "[pervoice]")
{
    // Velocity -> distortion drive (Global mode). A loud note plays; then an almost silent
    // note (velocity 1, full velocity sensitivity) starts. Following the newest note would drop
    // the drive for the loud note; weighting by loudness keeps it.
    auto render = [] (bool quietNote)
    {
        TwoNotes t;
        t.velA = 127;
        t.velB = 1;
        t.setup = [] (Synth& s)
        {
            basePatch (s);
            s.set ("velocity_sensitivity", 1.0f);
            s.set ("dist_enable", 1.0f);
            s.setChoice ("dist_type", "Hard Clip");
            s.set ("dist_drive", 0.0f);
            s.setChoice ("mod1_source", "Velocity");
            s.setChoice ("mod1_destination", "dist_drive");
            s.set ("mod1_amount", 0.6f);
        };
        return t.render (true, quietNote);
    };
    const auto alone = render (false);
    const auto withQuiet = render (true);
    CHECK (rmsDiff (alone, withQuiet) / rms (alone) < 0.01);
}

TEST_CASE ("Free-mode LFOs stay shared until their rate is modulated per voice", "[pervoice][lfo]")
{
    auto run = [] (float velocityToRate)
    {
        SynthEngine e;
        e.prepare (kRate, kBlockSize);
        auto set = [&] (const char* id, float v) { e.setParameter (paramIndex (id), v); };
        set ("lfo1_mode", 0.0f);  // Free
        set ("lfo1_rate", 3.0f);
        set ("env1_sustain", 1.0f);
        if (velocityToRate != 0.0f)
        {
            set ("mod1_source", 9.0f);  // Velocity
            const auto& d = choices::modDestinations();
            set ("mod1_destination", (float) (std::find (d.begin(), d.end(), "lfo1_rate") - d.begin()));
            set ("mod1_amount", velocityToRate);
        }
        e.snapToTargets();

        juce::AudioBuffer<float> buf (2, kBlockSize);
        juce::MidiBuffer m;
        m.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 127), 0);
        e.process (buf, m);
        for (int i = 0; i < 37; ++i)  // ~0.2 s later
            e.process (buf, {});
        m.clear();
        m.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 20), 0);
        e.process (buf, m);
        for (int i = 0; i < 100; ++i)
            e.process (buf, {});

        int a = -1, b = -1;
        for (int v = 0; v < kMaxPolyphony; ++v)
            if (e.getVoice (v).isActive())
                (e.getVoice (v).getNote() == 60 ? a : b) = v;
        REQUIRE (a >= 0);
        REQUIRE (b >= 0);
        return std::make_pair (e.getVoice (a).getSource (kSrcLfo1), e.getVoice (b).getSource (kSrcLfo1));
    };

    const auto shared = run (0.0f);
    CHECK (shared.first == shared.second);  // same phase although the notes started apart

    const auto perVoice = run (0.5f);
    CHECK (std::abs (perVoice.first - perVoice.second) > 0.05f);  // different rates per velocity
}
