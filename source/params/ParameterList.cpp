// Definition of every AutoSynth parameter. Edit here, then run the `export_params`
// target to refresh params/parameters.json (a test fails if the two drift apart).

#include "params/ParamSpec.h"

#include <cmath>

namespace autosynth
{
namespace
{
std::string n (const char* prefix, int index, const char* suffix)
{
    return std::string (prefix) + std::to_string (index) + suffix;
}

ParamSpec makeFloat (std::string id, std::string name, std::string group, float min, float max, float def,
                     std::string unit, std::string desc, bool modulatable = true, float step = 0.0f)
{
    ParamSpec p;
    p.id = std::move (id);
    p.name = std::move (name);
    p.group = std::move (group);
    p.type = ParamType::Float;
    p.min = min;
    p.max = max;
    p.step = step;
    p.defaultValue = def;
    p.unit = std::move (unit);
    p.description = std::move (desc);
    p.modulatable = modulatable;
    return p;
}

// Skewed so that `centre` sits at the middle of the knob (good for Hz and seconds).
ParamSpec makeSkewed (std::string id, std::string name, std::string group, float min, float max, float def,
                      float centre, std::string unit, std::string desc, bool modulatable = true)
{
    auto p = makeFloat (std::move (id), std::move (name), std::move (group), min, max, def,
                        std::move (unit), std::move (desc), modulatable);
    p.curve = Curve::Skewed;
    p.centre = centre;
    p.hasCentre = true;
    p.skew = (float) (std::log (0.5) / std::log ((double) (centre - min) / (double) (max - min)));
    return p;
}

ParamSpec makeInt (std::string id, std::string name, std::string group, int min, int max, int def,
                   std::string unit, std::string desc, bool modulatable = false)
{
    auto p = makeFloat (std::move (id), std::move (name), std::move (group), (float) min, (float) max,
                        (float) def, std::move (unit), std::move (desc), modulatable, 1.0f);
    p.type = ParamType::Int;
    return p;
}

ParamSpec makeBool (std::string id, std::string name, std::string group, bool def, std::string desc)
{
    auto p = makeFloat (std::move (id), std::move (name), std::move (group), 0.0f, 1.0f, def ? 1.0f : 0.0f,
                        "", std::move (desc), false, 1.0f);
    p.type = ParamType::Bool;
    return p;
}

ParamSpec makeChoice (std::string id, std::string name, std::string group, const std::vector<std::string>& c,
                      int def, std::string desc)
{
    auto p = makeFloat (std::move (id), std::move (name), std::move (group), 0.0f, (float) (c.size() - 1),
                        (float) def, "", std::move (desc), false, 1.0f);
    p.type = ParamType::Choice;
    p.choices = c;
    return p;
}

// Units for dimensionless parameters: "fraction" = 0..1 amount, "bipolar" = -1..1 amount.
std::string unitFor (const ParamSpec& p)
{
    switch (p.type)
    {
        case ParamType::Bool:   return "on/off";
        case ParamType::Choice: return "option";
        case ParamType::Int:
        case ParamType::Float:  break;
    }
    return p.min < 0.0f ? "bipolar" : "fraction";
}

std::string choiceListText (const std::vector<std::string>& c)
{
    std::string s;
    for (size_t i = 0; i < c.size(); ++i)
        s += (i ? ", " : "") + c[i];
    return s;
}

//==============================================================================
std::vector<ParamSpec> buildBaseList()
{
    std::vector<ParamSpec> L;

    // ---- Master / voice ------------------------------------------------------
    const std::string master = "Master";
    L.push_back (makeFloat ("master_volume", "Master Volume", master, -60.0f, 6.0f, -6.0f, "dB",
                            "Overall output level of the synth after all effects."));
    L.push_back (makeChoice ("voice_mode", "Voice Mode", master, { "Poly", "Mono", "Legato" }, 0,
                             "Poly plays chords. Mono plays one note at a time and retriggers envelopes on every note. "
                             "Legato is mono but only retriggers envelopes when no other key is held, and glides between held notes."));
    L.push_back (makeInt ("polyphony", "Polyphony", master, 1, kMaxPolyphony, 16, "voices",
                          "Maximum number of notes that can sound at once in Poly mode. When more are played, a voice is stolen: "
                          "see Voice Priority."));
    L.push_back (makeChoice ("voice_priority", "Voice Priority", master, choices::voicePriorities(), 0,
                             "Which notes are kept when voices run out. Poly reuses a releasing voice first, else steals: Newest = the "
                             "oldest note, Oldest = the newest note, Highest = the lowest note, Lowest = the highest note, Round Robin = "
                             "voices in turn (release tails overlap). Mono/Legato: which held key sounds (most recent, first, highest, lowest)."));
    L.push_back (makeSkewed ("glide_time", "Glide Time", master, 0.0f, 5.0f, 0.0f, 0.5f, "s",
                             "Portamento time: how long the pitch takes to slide from the previous note to the new one. 0 disables glide."));
    L.push_back (makeBool ("glide_always", "Glide Always", master, false,
                           "If on, glide on every note (also in Poly mode). If off, glide only between overlapping (legato) notes in Mono/Legato modes."));
    L.push_back (makeFloat ("glide_slope", "Glide Slope", master, -1.0f, 1.0f, 0.0f, "",
                            "Shape of the glide: 0 = steady; positive = fast at first, easing into the note; negative = slow at first.", false));
    L.push_back (makeBool ("glide_octave_scale", "Glide Octave Scaled", master, false,
                           "If on, Glide Time is per octave (wider jumps glide longer). If off, every glide takes Glide Time."));
    L.push_back (makeInt ("pitch_bend_range", "Pitch Bend Range", master, 0, 24, 2, "st",
                          "How far the pitch-bend wheel moves the pitch up or down, in semitones."));
    L.push_back (makeFloat ("velocity_sensitivity", "Velocity Sensitivity", master, 0.0f, 1.0f, 0.7f, "",
                            "How much key velocity changes loudness. 0 = every note at full level, 1 = fully velocity-dependent."));
    L.push_back (makeInt ("transpose", "Transpose", master, -24, 24, 0, "st",
                          "Shifts every note up or down in semitones."));
    L.push_back (makeFloat ("master_tune", "Master Tune", master, -100.0f, 100.0f, 0.0f, "ct",
                            "Fine tuning of the whole synth in cents (1/100 of a semitone).", true));
    L.push_back (makeFloat ("pitch_offset", "Pitch Offset", master, -48.0f, 48.0f, 0.0f, "st",
                            "Pitch offset for all oscillators, in semitones (fractions allowed). Mainly a modulation target: "
                            "route an envelope here for pitch drops (kicks, zaps) or an LFO for vibrato."));
    L.push_back (makeChoice ("oversampling", "Oversampling", master, { "1x", "2x", "4x" }, 1,
                             "Internal oversampling of the oscillators, filters and distortion while playing live. Higher factors "
                             "reduce aliasing (metallic noise on bright or distorted sounds) and cost more CPU (2x about doubles "
                             "the voice cost). Offline rendering (bounce/export) always uses 4x."));

    // ---- Macros ---------------------------------------------------------------
    for (int i = 1; i <= kNumMacros; ++i)
        L.push_back (makeFloat (n ("macro", i, ""), "Macro " + std::to_string (i), "Macros", 0.0f, 1.0f, 0.0f, "",
                                "General-purpose control knob. Does nothing on its own; use it as a mod-matrix source "
                                "(\"Macro " + std::to_string (i) + "\") to move several parameters with one knob.", false));

    // ---- Oscillators ----------------------------------------------------------
    for (int i = 1; i <= kNumOscillators; ++i)
    {
        const std::string g = "Oscillator " + std::to_string (i);
        const std::string o = "osc" + std::to_string (i) + "_";
        const std::string on = "Osc " + std::to_string (i) + " ";
        L.push_back (makeBool (o + "enable", on + "On", g, i == 1, "Turns wavetable oscillator " + std::to_string (i) + " on or off."));
        L.push_back (makeFloat (o + "level", on + "Level", g, 0.0f, 1.0f, 0.7f, "",
                                "Output level of the oscillator (0 = silent, 1 = full)."));
        L.push_back (makeFloat (o + "pan", on + "Pan", g, -1.0f, 1.0f, 0.0f, "",
                                "Stereo position of the oscillator: -1 = left, 0 = centre, 1 = right."));
        L.push_back (makeChoice (o + "wavetable", on + "Wavetable", g, choices::wavetables(), i == 1 ? 0 : 2,
                                 "Which built-in wavetable the oscillator plays. Options: " + choiceListText (choices::wavetables()) +
                                     ". Basic Shapes morphs sine to triangle to saw to square; Pulse Width sweeps a pulse from wide to thin; "
                                     "Harmonic Sweep adds harmonics from a sine to a bright buzz; Vocal Formants moves through the vowels A-E-I-O-U; "
                                     "Hard Sync sweeps a synced saw; FM Bells sweeps the FM index; Organ Drawbars adds organ partials; "
                                     "Digital Steps quantises a sine into fewer and fewer steps. User plays the wavetable imported into "
                                     "this oscillator from a .wav file (single cycle or Serum-style multi-frame; saved inside the preset); "
                                     "without an imported table it plays Basic Shapes."));
        L.push_back (makeFloat (o + "position", on + "Wavetable Position", g, 0.0f, 1.0f, 0.0f, "",
                                "Morph position inside the wavetable (0 = first frame, 1 = last frame). Sweeping it changes the timbre smoothly."));
        L.push_back (makeChoice (o + "warp_mode", on + "Warp Mode", g, choices::warpModes(), 0,
                                 "How the waveform's phase is distorted before playback. Bend pushes energy to one side of the cycle; "
                                 "Squeeze compresses the cycle toward the start; Sync restarts the wave several times per cycle (hard-sync sound); "
                                 "Mirror plays the cycle forward then backward; Quantize reduces amplitude resolution (lo-fi steps); "
                                 "FM phase-modulates the wave with a sine at 2x the pitch; Formant adds a vocal resonance that rises with the "
                                 "amount (pitch stays); Pulse is pulse width for any wave (PWM on a square)."));
        L.push_back (makeFloat (o + "warp_amount", on + "Warp Amount", g, 0.0f, 1.0f, 0.0f, "",
                                "Strength of the selected warp mode (0 = no effect)."));
        L.push_back (makeInt (o + "octave", on + "Octave", g, -4, 4, 0, "oct", "Shifts the oscillator up or down in octaves."));
        L.push_back (makeInt (o + "semitone", on + "Semitone", g, -12, 12, 0, "st", "Shifts the oscillator up or down in semitones."));
        L.push_back (makeFloat (o + "fine", on + "Fine Tune", g, -100.0f, 100.0f, 0.0f, "ct",
                                "Fine tuning in cents. Small offsets between oscillators make a thicker sound."));
        L.push_back (makeInt (o + "unison_voices", on + "Unison Voices", g, 1, kMaxUnison, 1, "voices",
                              "Number of stacked copies of the oscillator per note. More voices with detune give a wide, supersaw-like sound."));
        L.push_back (makeFloat (o + "unison_detune", on + "Unison Detune", g, 0.0f, 1.0f, 0.2f, "",
                                "How far the unison voices are detuned from each other (1 = about +/-1 semitone at the edges)."));
        L.push_back (makeFloat (o + "unison_spread", on + "Unison Spread", g, 0.0f, 1.0f, 0.7f, "",
                                "Stereo width of the unison voices (0 = all centred, 1 = spread fully left to right)."));
        L.push_back (makeFloat (o + "unison_blend", on + "Unison Blend", g, 0.0f, 1.0f, 0.5f, "",
                                "Balance between the centre unison voice (0) and the detuned side voices (1)."));
        L.push_back (makeChoice (o + "unison_stack", on + "Unison Stack", g, choices::unisonStacks(), 0,
                                 "Puts the unison voices (2 or more) at intervals as well as detuning them, cycling through the chord: "
                                 "Octave 0/+12 st, Two Octaves 0/+12/+24, Power Chord 0/+7, Power Chord x2 0/+7/+12/+19, Major 0/+4/+7, "
                                 "Minor 0/+3/+7; Harmonics: voice n plays n x the pitch; Odd Harmonics 1x, 3x, 5x...; Centre Down: the centre "
                                 "voice drops 1 or 2 octaves."));
        L.push_back (makeFloat (o + "unison_detune_power", on + "Unison Detune Power", g, -1.0f, 1.0f, 0.0f, "",
                                "Spacing of the detuned unison voices: 0 = even; positive pushes them outwards (wider, rougher); negative "
                                "gathers them near the centre (tighter, cleaner)."));
        L.push_back (makeFloat (o + "unison_frame_spread", on + "Unison Frame Spread", g, -1.0f, 1.0f, 0.0f, "",
                                "Fans the unison voices' wavetable positions out around Wavetable Position (+/-1 = half the table each way; "
                                "0 = same frame)."));
        L.push_back (makeFloat (o + "phase", on + "Start Phase", g, 0.0f, 1.0f, 0.0f, "",
                                "Where in the waveform cycle each note starts (0..1 of a cycle)."));
        L.push_back (makeFloat (o + "phase_random", on + "Phase Randomness", g, 0.0f, 1.0f, 1.0f, "",
                                "How much the start phase is randomised per note and per unison voice. 1 = fully random (analog-like)."));
        L.push_back (makeChoice (o + "destination", on + "Destination", g, choices::oscDestinations(), 0,
                                 "Where the oscillator is sent: Filter 1, Filter 2, Both Filters, or Direct Out (bypassing the filters)."));
        L.push_back (makeChoice (o + "fm_source", on + "FM Source", g, choices::oscModSources(), 0,
                                 "Source that frequency-modulates this oscillator (phase modulation). It must be on; its level does not "
                                 "matter (0 = hear only this one). Itself = no effect."));
        L.push_back (makeFloat (o + "fm_amount", on + "FM Amount", g, 0.0f, 1.0f, 0.0f, "",
                                "FM depth (1 = index about 12, clangorous). Whole-number pitch ratios sound harmonic, others bell-like."));
        L.push_back (makeChoice (o + "rm_source", on + "RM Source", g, choices::oscModSources(), 0,
                                 "Source that ring-modulates this oscillator (multiplied: metallic sum and difference tones); as FM Source."));
        L.push_back (makeFloat (o + "rm_amount", on + "RM Amount", g, 0.0f, 1.0f, 0.0f, "",
                                "Ring modulation mix (0 = dry, 1 = fully multiplied)."));
        L.push_back (makeChoice (o + "sync_source", on + "Sync Source", g, choices::syncSources(), 0,
                                 "Hard sync: restarts this oscillator's cycle with the chosen (enabled) one's: it plays that pitch and "
                                 "its own tuning sets the timbre."));
    }

    // ---- Sub oscillator and noise ---------------------------------------------
    {
        const std::string g = "Sub Oscillator";
        L.push_back (makeBool ("sub_enable", "Sub On", g, false, "Turns the sub oscillator on or off. It follows the played note."));
        L.push_back (makeFloat ("sub_level", "Sub Level", g, 0.0f, 1.0f, 0.5f, "", "Output level of the sub oscillator."));
        L.push_back (makeChoice ("sub_waveform", "Sub Waveform", g, { "Sine", "Triangle", "Square", "Saw" }, 0,
                                 "Waveform of the sub oscillator. Sine is a clean low end; Square and Saw are buzzier."));
        L.push_back (makeInt ("sub_octave", "Sub Octave", g, -3, 0, -1, "oct", "Octave of the sub oscillator relative to the played note."));
        L.push_back (makeFloat ("sub_pan", "Sub Pan", g, -1.0f, 1.0f, 0.0f, "", "Stereo position of the sub oscillator."));
        L.push_back (makeChoice ("sub_destination", "Sub Destination", g, choices::oscDestinations(), 0,
                                 "Where the sub oscillator is sent: Filter 1, Filter 2, Both Filters, or Direct Out."));
    }
    {
        const std::string g = "Noise";
        L.push_back (makeBool ("noise_enable", "Noise On", g, false, "Turns the noise generator on or off."));
        L.push_back (makeFloat ("noise_level", "Noise Level", g, 0.0f, 1.0f, 0.3f, "", "Output level of the noise generator."));
        L.push_back (makeChoice ("noise_type", "Noise Type", g, { "White", "Pink" }, 0,
                                 "Colour of the noise. White is bright and hissy; Pink is darker and softer."));
        L.push_back (makeFloat ("noise_pan", "Noise Pan", g, -1.0f, 1.0f, 0.0f, "", "Stereo position of the noise."));
        L.push_back (makeChoice ("noise_destination", "Noise Destination", g, choices::oscDestinations(), 0,
                                 "Where the noise is sent: Filter 1, Filter 2, Both Filters, or Direct Out."));
    }

    // ---- Filters ---------------------------------------------------------------
    L.push_back (makeChoice ("filter_routing", "Filter Routing", "Filters", { "Parallel", "Series" }, 0,
                             "Parallel: the two filters process their inputs side by side and are summed. "
                             "Series: Filter 1's output is fed into Filter 2 (together with anything routed straight to Filter 2)."));
    for (int i = 1; i <= kNumFilters; ++i)
    {
        const std::string g = "Filter " + std::to_string (i);
        const std::string f = "filter" + std::to_string (i) + "_";
        const std::string fn = "Filter " + std::to_string (i) + " ";
        L.push_back (makeBool (f + "enable", fn + "On", g, i == 1,
                               "Turns filter " + std::to_string (i) + " on. When off, its input passes through unchanged."));
        L.push_back (makeChoice (f + "type", fn + "Type", g, choices::filterTypes(), i == 1 ? 1 : 2,
                                 "Filter shape. Low-pass removes highs (darker), High-pass removes lows (thinner), Band-pass keeps a band "
                                 "around the cutoff, Notch removes a band, Comb adds metallic resonances at the cutoff pitch "
                                 "(+ and - polarities), Formant imposes vowel-like resonances, Blend morphs continuously from low-pass through "
                                 "band-pass to high-pass (Blend knob), Notch Spread cuts two notches spaced around the cutoff (Spread knob). "
                                 "12/24 = gentle/steep slope (dB per octave)."));
        L.push_back (makeSkewed (f + "cutoff", fn + "Cutoff", g, 20.0f, 20000.0f, i == 1 ? 8000.0f : 200.0f, 1000.0f, "Hz",
                                 "Cutoff or centre frequency of the filter. Lower values make a low-pass darker. "
                                 "For Formant it shifts the vowel formants up or down (1000 Hz = natural)."));
        L.push_back (makeFloat (f + "resonance", fn + "Resonance", g, 0.0f, 1.0f, 0.2f, "",
                                "Emphasis at the cutoff frequency. High values whistle or ring; for Comb it sets the feedback."));
        L.push_back (makeFloat (f + "drive", fn + "Drive", g, 0.0f, 24.0f, 0.0f, "dB",
                                "Gain into the filter's saturation stage. Adds warmth and grit."));
        L.push_back (makeFloat (f + "keytrack", fn + "Key Tracking", g, 0.0f, 1.0f, 0.0f, "",
                                "How much the cutoff follows the played note (1 = cutoff moves one octave per octave played, relative to middle C)."));
        L.push_back (makeFloat (f + "formant", fn + "Vowel", g, 0.0f, 1.0f, 0.0f, "",
                                "Formant filter only: morphs through the vowels A (0), E, I, O, U (1)."));
        L.push_back (makeFloat (f + "mix", fn + "Mix", g, 0.0f, 1.0f, 1.0f, "",
                                "Dry/wet balance of the filter (0 = unfiltered, 1 = fully filtered)."));
        L.push_back (makeFloat (f + "blend", fn + "Blend", g, 0.0f, 1.0f, 0.0f, "",
                                "Blend 12/24 types only: morphs the response continuously, 0 = low-pass, 0.5 = band-pass, 1 = high-pass."));
        L.push_back (makeFloat (f + "spread", fn + "Notch Spread", g, 0.0f, 3.0f, 1.0f, "oct",
                                "Notch Spread type only: each of the two notches sits this many octaves below and above the cutoff "
                                "(0 = one deep notch)."));
    }

    // ---- Envelopes --------------------------------------------------------------
    for (int i = 1; i <= kNumEnvelopes; ++i)
    {
        const std::string g = "Envelope " + std::to_string (i);
        const std::string e = "env" + std::to_string (i) + "_";
        const std::string en = "Env " + std::to_string (i) + " ";
        const std::string role = i == 1 ? " Envelope 1 always controls the amplitude (volume) of each note."
                                        : " Use it as a mod-matrix source (\"Env " + std::to_string (i) + "\").";
        L.push_back (makeSkewed (e + "delay", en + "Delay", g, 0.0f, 10.0f, 0.0f, 0.5f, "s",
                                 "Time after the note starts before the attack begins (the envelope stays at 0 meanwhile)." + role));
        L.push_back (makeSkewed (e + "attack", en + "Attack", g, 0.0f, 10.0f, i == 1 ? 0.005f : 0.01f, 0.5f, "s",
                                 "Time to rise from 0 to full after a note starts (after the delay)." + role));
        L.push_back (makeSkewed (e + "hold", en + "Hold", g, 0.0f, 10.0f, 0.0f, 0.5f, "s",
                                 "Time the envelope stays at full level after the attack, before the decay starts." + role));
        L.push_back (makeSkewed (e + "decay", en + "Decay", g, 0.0f, 10.0f, i == 1 ? 0.3f : 0.5f, 0.8f, "s",
                                 "Time to fall from full to the sustain level." + role));
        L.push_back (makeFloat (e + "sustain", en + "Sustain", g, 0.0f, 1.0f, i == 1 ? 0.8f : 0.0f, "",
                                "Level held while the key stays down (0..1)." + role));
        L.push_back (makeSkewed (e + "release", en + "Release", g, 0.0f, 20.0f, i == 1 ? 0.3f : 0.3f, 1.0f, "s",
                                 "Time to fall to 0 after the key is released." + role));
        L.push_back (makeFloat (e + "curve", en + "Curve", g, -1.0f, 1.0f, 0.0f, "",
                                "Shape of the attack, decay and release segments: 0 = linear, positive = exponential/punchy, negative = slow-start/swelling. "
                                "Attack/Decay/Release Curve add to it per stage." + role));
        L.push_back (makeFloat (e + "attack_curve", en + "Attack Curve", g, -1.0f, 1.0f, 0.0f, "",
                                "Attack-only shape, added to Curve." + role));
        L.push_back (makeFloat (e + "decay_curve", en + "Decay Curve", g, -1.0f, 1.0f, 0.0f, "",
                                "Decay-only shape, added to Curve." + role));
        L.push_back (makeFloat (e + "release_curve", en + "Release Curve", g, -1.0f, 1.0f, 0.0f, "",
                                "Release-only shape, added to Curve." + role));
    }

    // ---- LFOs ----------------------------------------------------------------------
    for (int i = 1; i <= kNumLfos; ++i)
    {
        const std::string g = "LFO " + std::to_string (i);
        const std::string l = "lfo" + std::to_string (i) + "_";
        const std::string ln = "LFO " + std::to_string (i) + " ";
        L.push_back (makeChoice (l + "shape", ln + "Shape", g, choices::lfoShapes(), 0,
                                 "Waveform of the LFO (-1..1; mod matrix source \"LFO "
                                     + std::to_string (i) + "\"). Sample & Hold jumps between random values, Smooth Random glides; "
                                     "Perlin is wandering smooth noise; Lorenz is chaotic (never repeats). Duck to Bounce are drawn shapes; "
                                     "Custom plays the shape drawn in the LFO's editor."));
        L.push_back (makeSkewed (l + "rate", ln + "Rate", g, 0.01f, 50.0f, 2.0f, 2.0f, "Hz",
                                 "Speed of the LFO in cycles per second (used when Tempo Sync is off)."));
        L.push_back (makeBool (l + "sync", ln + "Tempo Sync", g, false,
                               "If on, the LFO speed follows the host tempo using the Sync Rate division instead of Rate in Hz."));
        L.push_back (makeChoice (l + "sync_rate", ln + "Sync Rate", g, choices::syncDivisions(), 9,
                                 "Musical length of one LFO cycle when Tempo Sync is on (e.g. 1/4 = one quarter note; T = triplet, D = dotted)."));
        L.push_back (makeChoice (l + "mode", ln + "Trigger Mode", g, choices::lfoModes(), 1,
                                 "Free: runs continuously, all notes share its phase. Retrigger: restarts from Start Phase on every note. "
                                 "One-shot: plays once from Start Phase to the end of the cycle and holds (an envelope). Sustain: plays up to "
                                 "Start Phase, holds while the key is down, finishes the cycle on release. Loop: plays the cycle once, then "
                                 "loops from Start Phase to the end."));
        L.push_back (makeFloat (l + "phase", ln + "Start Phase", g, 0.0f, 1.0f, 0.0f, "",
                                "Phase offset of the LFO cycle (0..1); the hold point in Sustain mode and the loop start in Loop mode."));
        L.push_back (makeSkewed (l + "fade", ln + "Fade In", g, 0.0f, 10.0f, 0.0f, 1.0f, "s",
                                 "Time for the LFO depth to fade in after a note starts, counted from the end of the delay (0 = immediately full depth)."));
        L.push_back (makeSkewed (l + "delay", ln + "Delay", g, 0.0f, 10.0f, 0.0f, 1.0f, "s",
                                 "Time after a note starts before the LFO moves (it holds its start value; in Free mode it has no effect until then)."));
        L.push_back (makeSkewed (l + "smooth", ln + "Smooth", g, 0.0f, 2.0f, 0.0f, 0.2f, "s",
                                 "Lag that rounds off the LFO's corners and steps (0 = exact shape)."));
    }

    // ---- Effects --------------------------------------------------------------------
    {
        const std::string g = "Distortion";
        L.push_back (makeBool ("dist_enable", "Distortion On", g, false, "Turns the distortion effect on or off. The effect order is set by the Effect Order parameters."));
        L.push_back (makeChoice ("dist_type", "Distortion Type", g, { "Soft Clip", "Hard Clip", "Fold", "Tube", "Bitcrush", "Linear Fold", "Downsample" }, 0,
                                 "Character of the distortion. Soft Clip is warm, Hard Clip is aggressive, Fold is smooth (sine) wavefolding, "
                                 "Tube adds asymmetric even harmonics, Bitcrush reduces bit depth and sample rate, Linear Fold folds at sharp "
                                 "corners (harsher), Downsample only lowers the sample rate (more drive = lower, aliased grit)."));
        L.push_back (makeFloat ("dist_drive", "Distortion Drive", g, 0.0f, 48.0f, 12.0f, "dB", "Amount of gain driven into the distortion."));
        L.push_back (makeSkewed ("dist_tone", "Distortion Tone", g, 200.0f, 20000.0f, 12000.0f, 3000.0f, "Hz",
                                 "Low-pass filter after the distortion to tame harsh highs."));
        L.push_back (makeFloat ("dist_mix", "Distortion Mix", g, 0.0f, 1.0f, 1.0f, "", "Dry/wet balance of the distortion."));
        L.push_back (makeChoice ("dist_mode", "Distortion Mode", g, { "Global", "Per Voice" }, 0,
                                 "Global: one distortion on the sum of all notes (chords intermodulate and get gritty). "
                                 "Per Voice: every note is distorted on its own (cleaner chords), and per-note modulation "
                                 "(envelopes, velocity, note, retriggered LFOs) of the distortion settings works note by note."));
        L.push_back (makeChoice ("dist_filter_mode", "Distortion Filter", g, { "Off", "Pre", "Post" }, 0,
                                 "Resonant filter in the distortion. Pre: before the shaper, so only that band is driven. Post: after it."));
        L.push_back (makeChoice ("dist_filter_type", "Distortion Filter Type", g, { "Low-pass", "Band-pass", "High-pass" }, 0,
                                 "Shape of the distortion filter (12 dB per octave)."));
        L.push_back (makeSkewed ("dist_filter_cutoff", "Distortion Filter Cutoff", g, 20.0f, 20000.0f, 1000.0f, 1000.0f, "Hz",
                                 "Cutoff or centre frequency of the distortion filter."));
        L.push_back (makeFloat ("dist_filter_resonance", "Distortion Filter Resonance", g, 0.0f, 1.0f, 0.2f, "",
                                "Emphasis at the distortion filter's cutoff."));
    }
    {
        const std::string g = "Compressor";
        L.push_back (makeBool ("comp_enable", "Compressor On", g, false, "Turns the compressor on or off."));
        L.push_back (makeChoice ("comp_mode", "Compressor Mode", g, { "Single", "Multiband" }, 0,
                                 "Single: one downward compressor. Multiband: low/mid/high bands, each pushed down above its threshold "
                                 "and pulled up below its up threshold (OTT-style). Attack, Release, Ratio, Makeup, Mix apply to both."));
        L.push_back (makeFloat ("comp_threshold", "Compressor Threshold", g, -60.0f, 0.0f, -18.0f, "dB",
                                "Single mode: level above which the compressor reduces gain."));
        L.push_back (makeSkewed ("comp_ratio", "Compressor Ratio", g, 1.0f, 20.0f, 4.0f, 4.0f, ":1",
                                 "How strongly levels above the threshold are reduced (4 = 4:1), in both modes."));
        L.push_back (makeSkewed ("comp_attack", "Compressor Attack", g, 0.1f, 100.0f, 10.0f, 10.0f, "ms",
                                 "How quickly the compressor reacts to loud signals."));
        L.push_back (makeSkewed ("comp_release", "Compressor Release", g, 10.0f, 1000.0f, 150.0f, 150.0f, "ms",
                                 "How quickly the compressor lets go after the signal gets quieter."));
        L.push_back (makeFloat ("comp_makeup", "Compressor Makeup", g, 0.0f, 24.0f, 0.0f, "dB", "Gain added after compression."));
        L.push_back (makeFloat ("comp_mix", "Compressor Mix", g, 0.0f, 1.0f, 1.0f, "", "Dry/wet balance (below 1 = parallel compression)."));
        L.push_back (makeFloat ("comp_input_gain", "Compressor Input", g, -24.0f, 24.0f, 0.0f, "dB", "Gain into the compressor (both modes)."));
        L.push_back (makeSkewed ("comp_low_freq", "Compressor Low Crossover", g, 40.0f, 1000.0f, 120.0f, 200.0f, "Hz",
                                 "Multiband: crossover between the low and mid bands."));
        L.push_back (makeSkewed ("comp_high_freq", "Compressor High Crossover", g, 1000.0f, 12000.0f, 2500.0f, 3000.0f, "Hz",
                                 "Multiband: crossover between the mid and high bands."));
        for (const char* band : { "low", "mid", "high" })
        {
            const std::string b = band, bn = b == "low" ? "Low" : (b == "mid" ? "Mid" : "High");
            L.push_back (makeFloat ("comp_" + b + "_threshold", "Compressor " + bn + " Threshold", g, -60.0f, 0.0f, -20.0f, "dB",
                                    "Multiband: level above which the " + b + " band is turned down."));
            L.push_back (makeFloat ("comp_" + b + "_up_threshold", "Compressor " + bn + " Up Threshold", g, -80.0f, 0.0f, -40.0f, "dB",
                                    "Multiband: level below which the " + b + " band is turned up (max 18 dB)."));
            L.push_back (makeFloat ("comp_" + b + "_gain", "Compressor " + bn + " Gain", g, -24.0f, 24.0f, 0.0f, "dB",
                                    "Multiband: output gain of the " + b + " band."));
        }
        L.push_back (makeSkewed ("comp_up_ratio", "Compressor Up Ratio", g, 1.0f, 20.0f, 3.0f, 4.0f, ":1",
                                 "Multiband: ratio of the upward compression below the up thresholds."));
        L.push_back (makeFloat ("comp_downward", "Compressor Downward", g, 0.0f, 1.0f, 1.0f, "",
                                "Multiband: amount of downward compression (1 = full ratio)."));
        L.push_back (makeFloat ("comp_upward", "Compressor Upward", g, 0.0f, 1.0f, 1.0f, "",
                                "Multiband: amount of upward compression (1 = full up ratio)."));
    }
    {
        const std::string g = "Chorus";
        L.push_back (makeBool ("chorus_enable", "Chorus On", g, false, "Turns the chorus on or off. Chorus thickens and widens the sound."));
        L.push_back (makeSkewed ("chorus_rate", "Chorus Rate", g, 0.05f, 10.0f, 0.8f, 1.0f, "Hz", "Speed of the chorus modulation."));
        L.push_back (makeFloat ("chorus_depth", "Chorus Depth", g, 0.0f, 1.0f, 0.5f, "", "Amount of pitch wobble in the chorus."));
        L.push_back (makeFloat ("chorus_delay", "Chorus Delay", g, 2.0f, 30.0f, 10.0f, "ms", "Base delay time of the chorus voices."));
        L.push_back (makeFloat ("chorus_feedback", "Chorus Feedback", g, 0.0f, 0.95f, 0.1f, "", "Feedback of the chorus (higher = more flanger-like)."));
        L.push_back (makeFloat ("chorus_mix", "Chorus Mix", g, 0.0f, 1.0f, 0.5f, "", "Dry/wet balance of the chorus."));
    }
    {
        const std::string g = "Flanger";
        L.push_back (makeBool ("flanger_enable", "Flanger On", g, false,
                               "Turns the flanger on or off. A flanger mixes in a very short, swept delay: a jet-like comb sweep."));
        L.push_back (makeSkewed ("flanger_rate", "Flanger Rate", g, 0.01f, 10.0f, 0.25f, 0.5f, "Hz",
                                 "Speed of the flanger sweep (used when Flanger Sync is off)."));
        L.push_back (makeBool ("flanger_sync", "Flanger Sync", g, false,
                               "If on, one flanger sweep lasts Flanger Division at the host tempo instead of following Flanger Rate."));
        L.push_back (makeChoice ("flanger_division", "Flanger Division", g, choices::syncDivisions(), 12,
                                 "Musical length of one flanger sweep when Flanger Sync is on."));
        L.push_back (makeFloat ("flanger_depth", "Flanger Depth", g, 0.0f, 1.0f, 0.6f, "",
                                "How far the sweep moves the delay around Flanger Delay (1 = from almost 0 to twice the delay)."));
        L.push_back (makeSkewed ("flanger_delay", "Flanger Delay", g, 0.2f, 10.0f, 2.0f, 2.0f, "ms",
                                 "Centre delay of the sweep. Shorter = higher, more metallic notches."));
        L.push_back (makeFloat ("flanger_feedback", "Flanger Feedback", g, -0.95f, 0.95f, 0.5f, "",
                                "Feedback of the delay. Positive and negative values resonate at different pitches; higher = more whistling."));
        L.push_back (makeFloat ("flanger_stereo_phase", "Flanger Stereo Phase", g, 0.0f, 180.0f, 90.0f, "deg",
                                "Offset between the left and right sweeps (0 = mono sweep, 180 = opposite, widest)."));
        L.push_back (makeFloat ("flanger_mix", "Flanger Mix", g, 0.0f, 1.0f, 0.5f, "",
                                "Dry/wet balance of the flanger; 0.5 gives the deepest notches."));
    }
    {
        const std::string g = "Phaser";
        L.push_back (makeBool ("phaser_enable", "Phaser On", g, false, "Turns the phaser on or off. A phaser sweeps notches through the spectrum."));
        L.push_back (makeSkewed ("phaser_rate", "Phaser Rate", g, 0.01f, 10.0f, 0.3f, 1.0f, "Hz", "Speed of the phaser sweep."));
        L.push_back (makeFloat ("phaser_depth", "Phaser Depth", g, 0.0f, 1.0f, 0.7f, "", "Width of the phaser sweep."));
        L.push_back (makeSkewed ("phaser_centre", "Phaser Centre", g, 100.0f, 8000.0f, 1000.0f, 1000.0f, "Hz", "Centre frequency of the phaser sweep."));
        L.push_back (makeFloat ("phaser_feedback", "Phaser Feedback", g, -0.95f, 0.95f, 0.5f, "", "Feedback of the phaser; higher values make the notches sharper."));
        L.push_back (makeFloat ("phaser_mix", "Phaser Mix", g, 0.0f, 1.0f, 0.5f, "", "Dry/wet balance of the phaser."));
    }
    {
        const std::string g = "Filter FX";
        L.push_back (makeBool ("filterfx_enable", "Filter FX On", g, false,
                               "Turns the effects-chain filter on or off: one stereo filter on the whole mix (all notes together), "
                               "with the same types as Filter 1 and 2."));
        L.push_back (makeChoice ("filterfx_type", "Filter FX Type", g, choices::filterTypes(), 1, "Filter shape; options as filter1_type."));
        L.push_back (makeSkewed ("filterfx_cutoff", "Filter FX Cutoff", g, 20.0f, 20000.0f, 2000.0f, 1000.0f, "Hz",
                                 "Cutoff or centre frequency of the effects filter."));
        L.push_back (makeFloat ("filterfx_resonance", "Filter FX Resonance", g, 0.0f, 1.0f, 0.2f, "",
                                "Emphasis at the cutoff of the effects filter (feedback for Comb)."));
        L.push_back (makeFloat ("filterfx_drive", "Filter FX Drive", g, 0.0f, 24.0f, 0.0f, "dB",
                                "Gain into the effects filter's saturation stage."));
        L.push_back (makeFloat ("filterfx_blend", "Filter FX Blend", g, 0.0f, 1.0f, 0.0f, "",
                                "Blend types: 0 = low-pass, 0.5 = band-pass, 1 = high-pass."));
        L.push_back (makeFloat ("filterfx_spread", "Filter FX Spread", g, 0.0f, 3.0f, 1.0f, "oct",
                                "Notch Spread type: octaves between the cutoff and each notch."));
        L.push_back (makeFloat ("filterfx_formant", "Filter FX Vowel", g, 0.0f, 1.0f, 0.0f, "",
                                "Formant type: morphs through the vowels A (0), E, I, O, U (1)."));
        L.push_back (makeFloat ("filterfx_mix", "Filter FX Mix", g, 0.0f, 1.0f, 1.0f, "", "Dry/wet balance of the effects filter."));
    }
    {
        const std::string g = "EQ";
        L.push_back (makeBool ("eq_enable", "EQ On", g, false, "Turns the three-band equaliser on or off."));
        L.push_back (makeChoice ("eq_low_mode", "EQ Low Mode", g, { "Shelf", "High-pass" }, 0,
                                 "Low band: Shelf (uses EQ Low Gain) or High-pass (12 dB/oct, removes the lows)."));
        L.push_back (makeSkewed ("eq_low_freq", "EQ Low Freq", g, 20.0f, 1000.0f, 120.0f, 150.0f, "Hz", "Corner frequency of the low band (shelf or high-pass)."));
        L.push_back (makeFloat ("eq_low_gain", "EQ Low Gain", g, -24.0f, 24.0f, 0.0f, "dB", "Boost or cut of the low shelf."));
        L.push_back (makeFloat ("eq_low_resonance", "EQ Low Resonance", g, 0.0f, 1.0f, 0.0f, "",
                                "Bump at the low band's corner frequency (shelf or high-pass). 0 = smooth."));
        L.push_back (makeChoice ("eq_mid_mode", "EQ Mid Mode", g, { "Peak", "Notch" }, 0,
                                 "Mid band: Peak (uses EQ Mid Gain) or Notch (removes the band; width from EQ Mid Q)."));
        L.push_back (makeSkewed ("eq_mid_freq", "EQ Mid Freq", g, 100.0f, 10000.0f, 1000.0f, 1000.0f, "Hz", "Centre frequency of the mid band (peak or notch)."));
        L.push_back (makeFloat ("eq_mid_gain", "EQ Mid Gain", g, -24.0f, 24.0f, 0.0f, "dB", "Boost or cut of the mid band."));
        L.push_back (makeSkewed ("eq_mid_q", "EQ Mid Q", g, 0.1f, 10.0f, 0.7f, 1.0f, "Q", "Bandwidth of the mid band (higher = narrower)."));
        L.push_back (makeChoice ("eq_high_mode", "EQ High Mode", g, { "Shelf", "Low-pass" }, 0,
                                 "High band: Shelf (uses EQ High Gain) or Low-pass (12 dB/oct, removes the highs)."));
        L.push_back (makeSkewed ("eq_high_freq", "EQ High Freq", g, 1000.0f, 20000.0f, 8000.0f, 6000.0f, "Hz", "Corner frequency of the high band (shelf or low-pass)."));
        L.push_back (makeFloat ("eq_high_gain", "EQ High Gain", g, -24.0f, 24.0f, 0.0f, "dB", "Boost or cut of the high shelf."));
        L.push_back (makeFloat ("eq_high_resonance", "EQ High Resonance", g, 0.0f, 1.0f, 0.0f, "",
                                "Bump at the high band's corner frequency (shelf or low-pass). 0 = smooth."));
        L.push_back (makeFloat ("eq_mix", "EQ Mix", g, 0.0f, 1.0f, 1.0f, "", "Dry/wet balance of the EQ."));
    }
    {
        const std::string g = "Delay";
        L.push_back (makeBool ("delay_enable", "Delay On", g, false, "Turns the echo/delay effect on or off."));
        L.push_back (makeSkewed ("delay_time", "Delay Time", g, 1.0f, 2000.0f, 375.0f, 400.0f, "ms", "Time between echoes (used when Delay Sync is off)."));
        L.push_back (makeBool ("delay_sync", "Delay Sync", g, true, "If on, the delay time follows the host tempo using Delay Division."));
        L.push_back (makeChoice ("delay_division", "Delay Division", g, choices::syncDivisions(), 7,
                                 "Musical delay time when Delay Sync is on (e.g. 1/8D = dotted eighth)."));
        L.push_back (makeFloat ("delay_feedback", "Delay Feedback", g, 0.0f, 0.98f, 0.4f, "", "How much of each echo is fed back (more = more repeats)."));
        L.push_back (makeBool ("delay_pingpong", "Delay Ping-Pong", g, false, "If on, echoes bounce between left and right."));
        L.push_back (makeSkewed ("delay_highcut", "Delay High Cut", g, 500.0f, 20000.0f, 8000.0f, 4000.0f, "Hz", "Low-pass on the echoes; lower values make repeats darker."));
        L.push_back (makeSkewed ("delay_lowcut", "Delay Low Cut", g, 20.0f, 2000.0f, 100.0f, 200.0f, "Hz", "High-pass on the echoes; higher values make repeats thinner."));
        L.push_back (makeFloat ("delay_mix", "Delay Mix", g, 0.0f, 1.0f, 0.3f, "", "Dry/wet balance of the delay."));
    }
    {
        const std::string g = "Reverb";
        L.push_back (makeBool ("reverb_enable", "Reverb On", g, false, "Turns the reverb on or off."));
        L.push_back (makeFloat ("reverb_size", "Reverb Size", g, 0.0f, 1.0f, 0.5f, "", "Size of the simulated room (small room to large hall)."));
        L.push_back (makeSkewed ("reverb_decay", "Reverb Decay", g, 0.1f, 20.0f, 2.0f, 2.0f, "s", "Reverb tail length (time to fall by 60 dB)."));
        L.push_back (makeSkewed ("reverb_damping", "Reverb Damping", g, 500.0f, 20000.0f, 6000.0f, 4000.0f, "Hz", "High frequencies above this decay faster (lower = darker reverb)."));
        L.push_back (makeFloat ("reverb_predelay", "Reverb Pre-Delay", g, 0.0f, 200.0f, 10.0f, "ms", "Gap before the reverb starts."));
        L.push_back (makeFloat ("reverb_width", "Reverb Width", g, 0.0f, 1.0f, 1.0f, "", "Stereo width of the reverb tail."));
        L.push_back (makeSkewed ("reverb_mod_rate", "Reverb Mod Rate", g, 0.05f, 5.0f, 0.5f, 0.7f, "Hz",
                                 "Speed of the reverb's delay-line wobble."));
        L.push_back (makeFloat ("reverb_mod_depth", "Reverb Mod Depth", g, 0.0f, 1.0f, 0.0f, "",
                                "Wobbles the reverb's delay lines (up to 1.5 ms): a lusher, less metallic tail. 0 = static."));
        L.push_back (makeSkewed ("reverb_low_shelf_freq", "Reverb Low Shelf Freq", g, 20.0f, 2000.0f, 200.0f, 250.0f, "Hz",
                                 "Corner of the low shelf on the reverb tail."));
        L.push_back (makeFloat ("reverb_low_shelf_gain", "Reverb Low Shelf Gain", g, -24.0f, 12.0f, 0.0f, "dB",
                                "Boost or cut of the lows in the reverb tail."));
        L.push_back (makeSkewed ("reverb_high_shelf_freq", "Reverb High Shelf Freq", g, 1000.0f, 20000.0f, 6000.0f, 5000.0f, "Hz",
                                 "Corner of the high shelf on the reverb tail."));
        L.push_back (makeFloat ("reverb_high_shelf_gain", "Reverb High Shelf Gain", g, -24.0f, 12.0f, 0.0f, "dB",
                                "Boost or cut of the highs in the reverb tail."));
        L.push_back (makeFloat ("reverb_mix", "Reverb Mix", g, 0.0f, 1.0f, 0.25f, "", "Dry/wet balance of the reverb."));
    }
    {
        const std::string g = "Effect Order";
        const auto& fx = choices::effects();
        for (size_t i = 0; i < fx.size(); ++i)
            L.push_back (makeInt ("fxorder_" + fx[i].id, fx[i].name + " Position", g, 1, (int) fx.size(), (int) i + 1, "position",
                                  "Place of the " + fx[i].name + " in the effects chain (1 = first). Effects run in ascending "
                                  "position; equal positions keep the default order. Global distortion placed after another effect "
                                  "runs without oversampling; Per Voice distortion always comes first."));
    }

    // Choice/bool/int parameters are never modulatable (they switch modes).
    // Every parameter gets an explicit unit so the list is self-describing.
    for (auto& p : L)
    {
        if (p.type != ParamType::Float)
            p.modulatable = false;
        if (p.unit.empty())
            p.unit = unitFor (p);
    }

    return L;
}

const std::vector<ParamSpec>& baseList()
{
    static const std::vector<ParamSpec> list = buildBaseList();
    return list;
}
} // namespace

//==============================================================================
namespace choices
{
const std::vector<std::string>& wavetables()
{
    static const std::vector<std::string> c { "Basic Shapes", "Pulse Width", "Harmonic Sweep", "Vocal Formants",
                                              "Hard Sync", "FM Bells", "Organ Drawbars", "Digital Steps", "User" };
    return c;
}
const std::vector<std::string>& warpModes()
{
    static const std::vector<std::string> c { "Off", "Bend", "Squeeze", "Sync", "Mirror", "Quantize", "FM", "Formant", "Pulse" };
    return c;
}
const std::vector<std::string>& unisonStacks()
{
    static const std::vector<std::string> c { "Normal", "Octave", "Two Octaves", "Power Chord", "Power Chord x2", "Major Chord",
                                              "Minor Chord", "Harmonics", "Odd Harmonics", "Centre Down 1 Oct", "Centre Down 2 Oct" };
    return c;
}
const std::vector<std::string>& voicePriorities()
{
    static const std::vector<std::string> c { "Newest", "Oldest", "Highest", "Lowest", "Round Robin" };
    return c;
}
const std::vector<std::string>& lfoModes()
{
    static const std::vector<std::string> c { "Free", "Retrigger", "One-shot", "Sustain", "Loop" };
    return c;
}
const std::vector<std::string>& oscDestinations()
{
    static const std::vector<std::string> c { "Filter 1", "Filter 2", "Both Filters", "Direct Out" };
    return c;
}
const std::vector<std::string>& filterTypes()
{
    static const std::vector<std::string> c { "Low-pass 12", "Low-pass 24", "High-pass 12", "High-pass 24", "Band-pass 12",
                                              "Band-pass 24", "Notch", "Comb +", "Comb -", "Formant", "Blend 12", "Blend 24",
                                              "Notch Spread" };
    return c;
}
const std::vector<EffectInfo>& effects()
{
    static const std::vector<EffectInfo> c { { "dist", "Distortion" }, { "comp", "Compressor" }, { "chorus", "Chorus" },
                                             { "flanger", "Flanger" },  { "phaser", "Phaser" },   { "filterfx", "Filter FX" },
                                             { "eq", "EQ" },            { "delay", "Delay" },     { "reverb", "Reverb" } };
    return c;
}
const std::vector<std::string>& lfoShapes()
{
    static const std::vector<std::string> c { "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "Sample & Hold", "Smooth Random",
                                              "Perlin", "Lorenz", "Duck", "Pluck", "Ramp Exp", "Steps 4", "Bounce", "Custom" };
    return c;
}
const std::vector<std::string>& oscModSources()
{
    static const std::vector<std::string> c { "Off", "Osc 1", "Osc 2", "Osc 3", "Sub", "Noise" };
    return c;
}
const std::vector<std::string>& syncSources()
{
    static const std::vector<std::string> c { "Off", "Osc 1", "Osc 2", "Osc 3" };
    return c;
}
const std::vector<std::string>& syncDivisions()
{
    static const std::vector<std::string> c { "1/64", "1/32", "1/16T", "1/16", "1/16D", "1/8T", "1/8", "1/8D",
                                              "1/4T", "1/4", "1/4D", "1/2", "1/1", "2/1", "4/1", "8/1" };
    return c;
}
const std::vector<std::string>& modSources()
{
    static const std::vector<std::string> c { "None", "Env 1", "Env 2", "Env 3", "Env 4", "LFO 1", "LFO 2", "LFO 3", "LFO 4",
                                              "Velocity", "Note", "Mod Wheel", "Pitch Bend", "Aftertouch", "Random",
                                              "Macro 1", "Macro 2", "Macro 3", "Macro 4", "Note in Octave", "Stereo", "Slide", "Lift" };
    return c;
}
const std::vector<std::string>& modDestinations()
{
    static const std::vector<std::string> c = []
    {
        std::vector<std::string> d { "none" };
        for (const auto& p : baseList())
            if (p.modulatable)
                d.push_back (p.id);
        return d;
    }();
    return c;
}
} // namespace choices

double syncDivisionInBeats (int index)
{
    static const double beats[] = { 1.0 / 16, 1.0 / 8, 1.0 / 6, 1.0 / 4, 3.0 / 8, 1.0 / 3, 1.0 / 2, 3.0 / 4,
                                    2.0 / 3, 1.0, 1.5, 2.0, 4.0, 8.0, 16.0, 32.0 };
    return beats[juce::jlimit (0, (int) std::size (beats) - 1, index)];
}

const std::vector<ParamSpec>& parameterList()
{
    static const std::vector<ParamSpec> list = []
    {
        const std::string modSourceRanges =
            "Envelopes, Velocity, Mod Wheel, Aftertouch, Macros, Note in Octave (the note's place in its octave, C = 0 up to B), "
            "Slide (CC 74) and Lift (release velocity, 0 until the key is released) are 0..1; LFOs, Note (relative to middle C), "
            "Pitch Bend and Random are -1..1; Stereo is +1 in the left channel and -1 in the right (it splits oscillator and filter "
            "destinations into two channels and is 0 elsewhere).";
        auto L = baseList();
        for (int i = 1; i <= kNumModSlots; ++i)
        {
            const std::string g = "Mod Matrix";
            const std::string m = "mod" + std::to_string (i) + "_";
            const std::string mn = "Mod " + std::to_string (i) + " ";
            L.push_back (makeChoice (m + "source", mn + "Source", g, choices::modSources(), 0,
                                     "Modulation source for slot " + std::to_string (i) + ". " + modSourceRanges + " Options: "
                                         + choiceListText (choices::modSources()) + "."));
            L.push_back (makeChoice (m + "destination", mn + "Destination", g, choices::modDestinations(), 0,
                                     "Parameter id that slot " + std::to_string (i) + " modulates (\"none\" = slot unused). Any parameter "
                                     "marked modulatable can be a destination."));
            L.push_back (makeFloat (m + "amount", mn + "Amount", g, -1.0f, 1.0f, 0.0f, "",
                                    "Depth of slot " + std::to_string (i) + ": the source times this amount is added to the destination's "
                                    "normalised knob position (1 = the full knob range).", false));
            L.push_back (makeChoice (m + "scale_source", mn + "Scaled By", g, choices::modSources(), 0,
                                     "Optional second source that scales slot " + std::to_string (i) + ": the amount is multiplied by this "
                                     "source's value (e.g. Mod Wheel so the wheel fades an LFO's vibrato in). None = not scaled."));
            L.push_back (makeFloat (m + "curve", mn + "Curve", g, -1.0f, 1.0f, 0.0f, "",
                                    "Bends the source of slot " + std::to_string (i) + " before it is applied: 0 = straight; positive = "
                                    "stays small and rises late (exponential feel); negative = rises early and flattens out. Applied to "
                                    "the size of the source, so -1..1 sources bend symmetrically.", false));
            L.push_back (makeBool (m + "bipolar", mn + "Bipolar", g, false,
                                   "If on, a 0..1 source of slot " + std::to_string (i) + " is centred to -1..1, so it moves the destination "
                                   "both ways around its knob setting. No effect on sources that are already -1..1."));
        }
        for (auto& p : L)
            if (p.unit.empty())
                p.unit = unitFor (p);
        return L;
    }();
    return list;
}

} // namespace autosynth
