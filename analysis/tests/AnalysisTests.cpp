// Checks the sound measurements on signals with known answers, the comparison hints,
// the offline render and the JSON output.

#include "analysis/AnalysisJson.h"
#include "analysis/AudioClip.h"
#include "analysis/Comparison.h"
#include "analysis/OfflineRender.h"
#include "analysis/SoundFeatures.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <random>

using namespace autosynth;
using namespace autosynth::analysis;
using Catch::Approx;

namespace
{
constexpr double kRate = 48000.0;
constexpr double kPi = 3.14159265358979323846;

// amplitude(t) * sin(2 pi f t), with 5 ms fades so the edges do not click.
template <typename AmpFn, typename FreqFn>
std::vector<float> tone (double seconds, FreqFn freq, AmpFn amp)
{
    const int n = (int) (seconds * kRate);
    const int fade = (int) (0.005 * kRate);
    std::vector<float> x ((size_t) n);
    double phase = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / kRate;
        const double edge = std::min ({ 1.0, (double) i / fade, (double) (n - 1 - i) / fade });
        x[(size_t) i] = (float) (amp (t) * edge * std::sin (phase));
        phase += 2.0 * kPi * freq (t) / kRate;
    }
    return x;
}

std::vector<float> sine (double hz, double seconds, double amplitude = 0.5)
{
    return tone (seconds, [=] (double) { return hz; }, [=] (double) { return amplitude; });
}

std::vector<float> noise (double seconds, unsigned seed, double amplitude = 0.3)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-1.0f, 1.0f);
    std::vector<float> x ((size_t) (seconds * kRate));
    for (auto& v : x)
        v = (float) amplitude * d (rng);
    return x;
}

const Gap& gap (const ComparisonResult& r, const std::string& id)
{
    for (const auto& g : r.gaps)
        if (g.def->id == id)
            return g;
    FAIL ("no gap " << id);
    return r.gaps.front();
}
} // namespace

TEST_CASE ("Sine: pitch, tonal, narrow, fast attack", "[analysis]")
{
    const auto f = analyse (AudioClip::fromMono (sine (440.0, 2.0), kRate));
    REQUIRE_FALSE (f.silent);
    CHECK (f.pitchHz == Approx (440.0).margin (1.0));
    CHECK (f.pitchNoteName() == "A4");
    CHECK (f.pitchClarity > 0.9);
    CHECK (f.pitchMovementCents < 2.0);
    CHECK (f.flatness < 0.01);
    CHECK (f.centroidHz == Approx (440.0).epsilon (0.05));
    CHECK (f.width < 0.001);
    CHECK (f.correlation > 0.999);
    CHECK (std::abs (f.balance) < 0.001);
    CHECK (f.attackSeconds < 0.01);
    CHECK (f.ampMovementDb < 0.3);
    CHECK (f.brightnessMovementOct < 0.02);
    CHECK (f.spectralFlux < 0.01);
    CHECK (f.peakDb == Approx (-6.02).margin (0.05));
    CHECK (f.rmsDb == Approx (-9.03).margin (0.1));
}

TEST_CASE ("Other pitches are detected", "[analysis]")
{
    for (double hz : { 55.0, 110.0, 261.63, 1000.0, 2093.0 })
    {
        const auto f = analyse (AudioClip::fromMono (sine (hz, 1.0), kRate));
        INFO (hz);
        CHECK (f.pitchHz == Approx (hz).epsilon (0.005));
    }
    // A harmonically rich tone (sawtooth-like) keeps its fundamental.
    std::vector<float> saw ((size_t) kRate);
    for (int h = 1; h <= 20; ++h)
    {
        const auto partial = sine (220.0 * h, 1.0, 0.3 / h);
        for (size_t i = 0; i < saw.size(); ++i)
            saw[i] += partial[i];
    }
    const auto f = analyse (AudioClip::fromMono (saw, kRate));
    CHECK (f.pitchHz == Approx (220.0).epsilon (0.005));
    CHECK (f.centroidHz > 600.0);
}

TEST_CASE ("White noise: high flatness, no pitch, bright", "[analysis]")
{
    const auto f = analyse (AudioClip::fromMono (noise (2.0, 1), kRate));
    CHECK (f.flatness > 0.4);
    CHECK (std::isnan (f.pitchHz));
    CHECK (f.pitchClarity < 0.25);
    CHECK (f.centroidHz > 8000.0);
    CHECK (f.rolloffHz > 15000.0);
    CHECK (f.width < 0.001);  // same noise in both channels is still mono
    CHECK (f.summary().find ("noise-like") != std::string::npos);
}

TEST_CASE ("Stereo width: hard-panned, uncorrelated and out-of-phase signals", "[analysis]")
{
    const auto s = sine (440.0, 1.0);
    SECTION ("hard left")
    {
        const auto f = analyse (AudioClip::fromStereo (s, std::vector<float> (s.size(), 0.0f), kRate));
        CHECK (f.balance < -0.99);
        CHECK (f.width == Approx (0.5).margin (0.01));
        CHECK (f.correlation == Approx (0.0).margin (0.01));
        CHECK (f.pitchHz == Approx (440.0).margin (1.0));
        CHECK (f.summary().find ("panned left") != std::string::npos);
    }
    SECTION ("hard right")
    {
        const auto f = analyse (AudioClip::fromStereo (std::vector<float> (s.size(), 0.0f), s, kRate));
        CHECK (f.balance > 0.99);
    }
    SECTION ("uncorrelated noise")
    {
        const auto f = analyse (AudioClip::fromStereo (noise (1.0, 1), noise (1.0, 2), kRate));
        CHECK (f.width == Approx (0.5).margin (0.03));
        CHECK (std::abs (f.correlation) < 0.05);
        CHECK (std::abs (f.balance) < 0.05);
    }
    SECTION ("out of phase")
    {
        auto inv = s;
        for (auto& v : inv)
            v = -v;
        const auto f = analyse (AudioClip::fromStereo (s, inv, kRate));
        CHECK (f.width > 0.99);
        CHECK (f.correlation < -0.99);
        CHECK (f.pitchHz == Approx (440.0).margin (1.0));  // pitch still found from one side
    }
}

TEST_CASE ("Attack time: slow linear fade-in", "[analysis]")
{
    // 0 -> full over 500 ms, so 10% -> 90% takes 400 ms.
    const auto x = tone (2.0, [] (double) { return 330.0; }, [] (double t) { return 0.5 * std::min (1.0, t / 0.5); });
    const auto f = analyse (AudioClip::fromMono (x, kRate));
    CHECK (f.attackSeconds == Approx (0.4).margin (0.02));
    CHECK (f.summary().find ("slow attack") != std::string::npos);
}

TEST_CASE ("Release time: exponential decay", "[analysis]")
{
    // 1 s steady, then exp(-t / 0.1): a 40 dB drop takes 0.1 * 40 / 8.686 = 0.46 s.
    const auto x = tone (3.0, [] (double) { return 440.0; },
                         [] (double t) { return 0.5 * (t < 1.0 ? 1.0 : std::exp (-(t - 1.0) / 0.1)); });
    const auto f = analyse (AudioClip::fromMono (x, kRate));
    CHECK (f.releaseSeconds == Approx (0.4605).margin (0.02));
    CHECK_FALSE (f.releaseTruncated);

    // A clip that stops while still loud reports a truncated (minimum) release.
    const auto g = analyse (AudioClip::fromMono (tone (1.0, [] (double) { return 440.0; },
                                                       [] (double t) { return 0.5 * std::exp (-t / 2.0); }), kRate));
    CHECK (g.releaseTruncated);
}

TEST_CASE ("Loudness follows BS.1770 calibration", "[analysis]")
{
    // A full-scale 997 Hz sine in one channel reads -3.01 LUFS; in both channels 0 LUFS.
    const auto s = sine (997.0, 3.0, 1.0);
    const auto one = analyse (AudioClip::fromStereo (s, std::vector<float> (s.size(), 0.0f), kRate));
    CHECK (one.loudnessLufs == Approx (-3.01).margin (0.15));
    const auto both = analyse (AudioClip::fromMono (s, kRate));
    CHECK (both.loudnessLufs == Approx (0.0).margin (0.15));
    const auto quieter = analyse (AudioClip::fromMono (sine (997.0, 3.0, 0.1), kRate));
    CHECK (quieter.loudnessLufs == Approx (-20.0).margin (0.15));
}

TEST_CASE ("Movement: vibrato, tremolo and filter-like brightness changes", "[analysis]")
{
    SECTION ("vibrato +/-50 cents at 5 Hz")
    {
        const auto x = tone (2.0, [] (double t) { return 440.0 * std::pow (2.0, 0.5 / 12.0 * std::sin (2 * kPi * 5 * t)); },
                             [] (double) { return 0.5; });
        const auto f = analyse (AudioClip::fromMono (x, kRate));
        CHECK (f.pitchHz == Approx (440.0).epsilon (0.01));
        CHECK (f.pitchMovementCents == Approx (35.4).margin (8.0));  // std dev of a sine = amplitude / sqrt 2
        CHECK (f.pitchRangeCents > 70.0);
    }
    SECTION ("tremolo")
    {
        const auto x = tone (2.0, [] (double) { return 440.0; }, [] (double t) { return 0.3 + 0.2 * std::sin (2 * kPi * 3 * t); });
        const auto f = analyse (AudioClip::fromMono (x, kRate));
        CHECK (f.ampMovementDb > 3.0);
        CHECK (f.pitchMovementCents < 3.0);
    }
    SECTION ("brightness alternating between dark and bright")
    {
        std::vector<float> x ((size_t) (2.0 * kRate));
        const auto lo = sine (300.0, 2.0), hi = sine (3000.0, 2.0);
        for (size_t i = 0; i < x.size(); ++i)
            x[i] = ((int) ((double) i / (0.25 * kRate)) % 2) == 0 ? lo[i] : hi[i];
        const auto f = analyse (AudioClip::fromMono (x, kRate));
        CHECK (f.brightnessMovementOct > 0.5);
        CHECK (f.summary().find ("animated") != std::string::npos);
    }
}

TEST_CASE ("Silence is reported as silent", "[analysis]")
{
    const auto f = analyse (AudioClip::fromMono (std::vector<float> ((size_t) kRate, 0.0f), kRate));
    CHECK (f.silent);
    CHECK (std::isnan (f.centroidHz));
    CHECK (f.summary() == "silent");
    const auto json = toJsonString (analysisToVar (f));
    CHECK (json.contains ("\"value\": null"));
}

TEST_CASE ("Comparison: signed gaps and hints", "[analysis]")
{
    const auto patch = analyse (AudioClip::fromMono (sine (440.0, 2.0), kRate));

    SECTION ("identical sounds match")
    {
        const auto r = compare (patch, patch);
        CHECK (r.summary.empty());
        for (const auto& g : r.gaps)
            CHECK_FALSE (g.significant);
    }
    SECTION ("brighter, noisier, slower, wider reference")
    {
        // Reference: same pitch with the right channel a quarter period late (wide), plus
        // noise, with a 500 ms fade-in.
        const auto base = tone (2.0, [] (double) { return 440.0; }, [] (double t) { return 0.5 * std::min (1.0, t / 0.5); });
        auto l = base, r = base;
        const size_t quarter = (size_t) std::lround (kRate / 440.0 / 4.0);
        for (size_t i = 0; i < r.size(); ++i)
            r[i] = i >= quarter ? base[i - quarter] : 0.0f;
        const auto nl = noise (2.0, 7, 0.15), nr = noise (2.0, 8, 0.15);
        for (size_t i = 0; i < l.size(); ++i)
        {
            const float ramp = (float) std::min (1.0, (double) i / (0.5 * kRate));
            l[i] += ramp * nl[i];
            r[i] += ramp * nr[i];
        }
        const auto ref = analyse (AudioClip::fromStereo (l, r, kRate));
        const auto result = compare (patch, ref);

        const auto& bright = gap (result, "centroid_hz");
        CHECK (bright.significant);
        CHECK (bright.diff > 0.0);  // reference minus patch
        CHECK (bright.hint.rfind ("reference is brighter", 0) == 0);

        const auto& noisy = gap (result, "flatness");
        CHECK (noisy.significant);
        CHECK (noisy.hint.rfind ("reference is noisier", 0) == 0);

        const auto& attack = gap (result, "attack_s");
        CHECK (attack.significant);
        CHECK (attack.diff > 0.2);
        CHECK (attack.hint.rfind ("reference has a slower attack", 0) == 0);

        const auto& width = gap (result, "width");
        CHECK (width.significant);
        CHECK (width.hint.rfind ("reference is wider", 0) == 0);

        CHECK_FALSE (gap (result, "pitch_hz").significant);
        CHECK (result.summary.size() >= 4);

        // And the other way round the signs flip.
        const auto back = compare (ref, patch);
        CHECK (gap (back, "centroid_hz").diff < 0.0);
        CHECK (gap (back, "centroid_hz").hint.rfind ("reference is darker", 0) == 0);
        CHECK (gap (back, "attack_s").hint.rfind ("reference has a faster attack", 0) == 0);

        const auto json = toJsonString (comparisonToVar (result));
        const auto parsed = juce::JSON::parse (json);
        CHECK (parsed["format"].toString() == "autosynth-comparison");
        CHECK (parsed["gaps"]["centroid_hz"]["significant"] == juce::var (true));
        CHECK ((double) parsed["gaps"]["centroid_hz"]["diff"] > 0.0);
        CHECK (parsed["summary"].size() >= 4);
    }
    SECTION ("pitch differences are reported in semitones")
    {
        const auto ref = analyse (AudioClip::fromMono (sine (880.0, 2.0), kRate));
        const auto result = compare (patch, ref);
        const auto& g = gap (result, "pitch_hz");
        CHECK (g.significant);
        CHECK (g.scaled == Approx (1200.0).margin (5.0));
        CHECK (g.hint.find ("+12.0 semitones") != std::string::npos);

        CHECK (gap (result, "width").hint == "close match");

        const auto unpitched = analyse (AudioClip::fromMono (noise (2.0, 3), kRate));
        CHECK (gap (compare (patch, unpitched), "pitch_hz").hint == "reference has no clear pitch, the patch does");
    }
}

TEST_CASE ("Comparison: truncated releases are not over-reported", "[analysis]")
{
    const auto ringing = analyse (AudioClip::fromMono (tone (1.0, [] (double) { return 440.0; },
                                                             [] (double t) { return 0.5 * std::exp (-t / 2.0); }), kRate));
    const auto shortOne = analyse (AudioClip::fromMono (tone (2.0, [] (double) { return 440.0; },
                                                              [] (double t) { return 0.5 * (t < 0.5 ? 1.0 : std::exp (-(t - 0.5) / 0.02)); }), kRate));
    REQUIRE (ringing.releaseTruncated);
    REQUIRE_FALSE (shortOne.releaseTruncated);
    const auto r = compare (ringing, shortOne);
    const auto& g = gap (r, "release_s");
    CHECK_FALSE (g.significant);
    CHECK (g.hint.find ("patch still sounding") == 0);

    const auto back = compare (shortOne, ringing);
    CHECK (gap (back, "release_s").hint.find ("reference still sounding") == 0);
}

TEST_CASE ("Analysis JSON is compact and labelled", "[analysis]")
{
    const auto f = analyse (AudioClip::fromMono (sine (440.0, 1.0), kRate));
    const auto v = juce::JSON::parse (toJsonString (analysisToVar (f), true));
    CHECK (v["format"].toString() == "autosynth-analysis");
    CHECK (v["version"] == juce::var (1));
    const auto m = v["measurements"];
    for (const auto& def : measurementDefinitions())
    {
        INFO (def.id);
        CHECK (m.hasProperty (def.id));
        CHECK (m[def.id]["unit"].toString().isNotEmpty());
        CHECK (m[def.id]["label"].toString().isNotEmpty());
    }
    CHECK ((double) m["pitch_hz"]["value"] == Approx (440.0).margin (1.0));
    CHECK (m["pitch_hz"]["note"].toString() == "A4");
    CHECK (v["summary"].toString().contains ("pitched at A4"));
}

TEST_CASE ("Offline render of presets", "[analysis][render]")
{
    SECTION ("Init patch plays the requested note, deterministically")
    {
        const preset::Preset init { "Init", preset::defaultValues() };
        const auto s = RenderSettings::singleNote (69, 100, 1.0, 1.0);
        const auto a = renderPreset (init, s);
        CHECK (a.numSamples() == (int) (2.0 * kRate));
        CHECK (a.left == renderPreset (init, s).left);
        const auto f = analyse (a);
        REQUIRE_FALSE (f.silent);
        CHECK (f.pitchHz == Approx (440.0).epsilon (0.01));
        CHECK (f.attackSeconds < 0.1);

        const auto lower = analyse (renderPreset (init, RenderSettings::singleNote (57, 100, 1.0, 1.0)));
        CHECK (lower.pitchHz == Approx (220.0).epsilon (0.01));
    }
    SECTION ("other sample rates")
    {
        const preset::Preset init { "Init", preset::defaultValues() };
        const auto clip = renderPreset (init, RenderSettings::singleNote (69, 100, 0.5, 0.5, 44100.0));
        CHECK (clip.sampleRate == Approx (44100.0));
        CHECK (analyse (clip).pitchHz == Approx (440.0).epsilon (0.01));
    }
    SECTION ("example presets render and analyse")
    {
        const juce::File dir (juce::String (AUTOSYNTH_SOURCE_DIR) + "/presets");
        auto files = dir.findChildFiles (juce::File::findFiles, false, "*.json");
        REQUIRE_FALSE (files.isEmpty());
        for (const auto& file : files)
        {
            INFO (file.getFileName());
            AudioClip clip;
            preset::Preset p;
            juce::String error;
            REQUIRE (renderPresetFile (file, RenderSettings::singleNote (48, 100, 1.0, 1.0), clip, p, error));
            const auto f = analyse (clip);
            CHECK_FALSE (f.silent);
            CHECK (std::isfinite (f.loudnessLufs));
            CHECK (std::isfinite (f.centroidHz));
        }
    }
    SECTION ("phrases")
    {
        std::vector<NoteEvent> notes;
        juce::String error;
        REQUIRE (RenderSettings::parsePhrase ("60@0+0.5, 64@0.5+0.5/90", notes, error));
        REQUIRE (notes.size() == 2);
        CHECK (notes[1].note == 64);
        CHECK (notes[1].velocity == 90);
        CHECK (notes[1].start == Approx (0.5));
        CHECK_FALSE (RenderSettings::parsePhrase ("60", notes, error));
        CHECK_FALSE (RenderSettings::parsePhrase ("200@0+1", notes, error));

        RenderSettings s;
        RenderSettings::parsePhrase ("60@0+0.5, 64@0.5+0.5", s.notes, error);
        s.tailSeconds = 0.5;
        const auto clip = renderPreset ({ "Init", preset::defaultValues() }, s);
        CHECK (clip.durationSeconds() == Approx (1.5).margin (0.001));
        CHECK_FALSE (analyse (clip).silent);
    }
    SECTION ("missing preset file is an error")
    {
        AudioClip clip;
        preset::Preset p;
        juce::String error;
        CHECK_FALSE (renderPresetFile (juce::File ("/nonexistent/preset.json"), {}, clip, p, error));
        CHECK (error.isNotEmpty());
    }
}

TEST_CASE ("WAV round trip keeps the measurements", "[analysis]")
{
    const auto clip = AudioClip::fromStereo (sine (440.0, 1.0), std::vector<float> ((size_t) kRate, 0.0f), kRate);
    const auto file = juce::File::createTempFile (".wav");
    juce::String error;
    REQUIRE (writeWav (file, clip, error));
    AudioClip back;
    REQUIRE (readAudioFile (file, back, error));
    file.deleteFile();
    CHECK (back.sampleRate == Approx (kRate));
    REQUIRE (back.numSamples() == clip.numSamples());
    const auto a = analyse (clip), b = analyse (back);
    CHECK (b.pitchHz == Approx (a.pitchHz).margin (0.01));
    CHECK (b.balance == Approx (a.balance).margin (0.001));
    CHECK (b.loudnessLufs == Approx (a.loudnessLufs).margin (0.01));

    AudioClip none;
    CHECK_FALSE (readAudioFile (juce::File ("/nonexistent/x.wav"), none, error));
}

namespace
{
float choiceValue (const char* id, const std::string& text)
{
    const auto& c = parameterList()[(size_t) paramIndex (id)].choices;
    const auto it = std::find (c.begin(), c.end(), text);
    REQUIRE (it != c.end());
    return (float) (it - c.begin());
}

// A single-cycle square table, as if imported from a WAV.
WavetableData squareTable()
{
    std::vector<float> s (2048);
    for (size_t i = 0; i < s.size(); ++i)
        s[i] = i < s.size() / 2 ? 1.0f : -1.0f;
    const auto r = wavetable_import::fromSamples (s.data(), (int) s.size(), 2048, "Square");
    REQUIRE (r.ok);
    return r.data;
}
} // namespace

TEST_CASE ("Analysis renders hear what the plugin's offline render plays", "[analysis][render]")
{
    SECTION ("an embedded user wavetable is played, not Basic Shapes")
    {
        // Init, oscillator 1 on User, unfiltered; the same values with and without the table.
        preset::Preset withTable { "User Square", preset::defaultValues() };
        withTable.values[(size_t) paramIndex ("osc1_wavetable")] = choiceValue ("osc1_wavetable", "User");
        withTable.values[(size_t) paramIndex ("osc1_position")] = 0.0f;
        withTable.values[(size_t) paramIndex ("filter1_enable")] = 0.0f;
        withTable.wavetables[0] = squareTable();

        // Through the preset file path, as autosynth_analyze and the AI read a saved preset.
        juce::TemporaryFile tmp (".json");
        REQUIRE (tmp.getFile().replaceWithText (preset::toJson (withTable)));
        const auto settings = RenderSettings::singleNote (48, 100, 1.0, 0.5);
        AudioClip userClip;
        preset::Preset loaded;
        juce::String error;
        REQUIRE (renderPresetFile (tmp.getFile(), settings, userClip, loaded, error));
        REQUIRE (loaded.wavetables[0].isValid());

        preset::Preset basic = withTable;
        basic.wavetables = {};
        const auto user = analyse (userClip);
        const auto shapes = analyse (renderPreset (basic, settings));
        REQUIRE_FALSE (user.silent);
        REQUIRE_FALSE (shapes.silent);
        INFO ("centroid: user " << user.centroidHz << " Hz, basic shapes " << shapes.centroidHz
              << " Hz; flatness: user " << user.flatness << ", basic shapes " << shapes.flatness);
        // A square is far brighter than Basic Shapes' first frame (a sine).
        CHECK (user.centroidHz > 2.0 * shapes.centroidHz);
        CHECK (user.pitchHz == Approx (shapes.pitchHz).epsilon (0.01));

        // renderValues with the tables directly is the same render.
        CHECK (renderValues (withTable.values, withTable.wavetables, settings).left == userClip.left);
        // Without them, User falls back to Basic Shapes, as in the plugin.
        CHECK (renderValues (withTable.values, settings).left == renderPreset (basic, settings).left);
    }

    SECTION ("the render always runs at 4x oversampling, whatever the patch says")
    {
        // A hard-clipped high saw: the oversampling factor changes the aliasing a lot.
        auto values = preset::defaultValues();
        values[(size_t) paramIndex ("osc1_position")] = 2.0f / 3.0f;
        values[(size_t) paramIndex ("filter1_enable")] = 0.0f;
        values[(size_t) paramIndex ("dist_enable")] = 1.0f;
        values[(size_t) paramIndex ("dist_type")] = choiceValue ("dist_type", "Hard Clip");
        values[(size_t) paramIndex ("dist_drive")] = 24.0f;
        const auto settings = RenderSettings::singleNote (100, 100, 0.3, 0.1);

        std::vector<std::vector<float>> clips;
        for (const char* factor : { "1x", "2x", "4x" })
        {
            INFO ("oversampling parameter " << factor);
            values[(size_t) paramIndex ("oversampling")] = choiceValue ("oversampling", factor);
            RenderInfo info;
            clips.push_back (renderValues (values, settings, &info).left);
            CHECK (info.oversamplingFactor == 4);
        }
        // The parameter has no effect offline: the three renders are identical.
        CHECK (clips[0] == clips[2]);
        CHECK (clips[1] == clips[2]);
    }
}
