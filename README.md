# autoSynth

An AI-controllable wavetable synthesizer (VST3 / AU / Standalone) built with C++ and JUCE.
Later an AI chat will set every parameter to reach a described sound. This repository is
currently at **phase 1** (the sound engine and the parameter list) plus the **engine upgrades**:
oversampling, user wavetable import and per-voice modulation (see the sections below). The UI is JUCE's generic
parameter editor plus a test-note button and on-screen keyboard; the real UI comes later.

The engine is written from scratch for this project (no Vital/Serum or other GPL code).

## Requirements

- macOS 11+ with Xcode (or the Command Line Tools) — tested with Apple clang 21 / Xcode 26
- CMake 3.22+
- Network access on first configure: JUCE 8.0.15 and Catch2 3.7.1 are fetched with CMake `FetchContent`

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
```

Artefacts:

| Format     | Path |
|------------|------|
| VST3       | `build/AutoSynth_artefacts/Release/VST3/AutoSynth.vst3` |
| AU         | `build/AutoSynth_artefacts/Release/AU/AutoSynth.component` |
| Standalone | `build/AutoSynth_artefacts/Release/Standalone/AutoSynth.app` |

The plugins are not copied into `~/Library/Audio/Plug-Ins` automatically. To use them in a DAW,
copy the `.vst3` to `~/Library/Audio/Plug-Ins/VST3/` and the `.component` to
`~/Library/Audio/Plug-Ins/Components/` (for the AU you may need `killall -9 AudioComponentRegistrar`
or a log-out before hosts see it).

## Test

```sh
ctest --test-dir build --output-on-failure
```

The Catch2 suite (`tests/`) covers:

- **Parameter list**: unique, well-formed ids; defaults inside range and on-step; every entry has
  a name, group, unit and description; skew/centre and normalisation round-trips; JSON round trip
  of the whole list; the committed `params/parameters.json` matches the code; the JUCE parameters
  mirror the list exactly.
- **Presets**: JSON round trip, unknown ids ignored, missing ids defaulted, malformed files
  rejected, processor save/load and plugin-state round trip, and the example presets in `presets/`.
- **Engine**: a rendered note is non-silent and finite and stops after release; every wavetable,
  warp mode and filter type; a full patch (3 oscillators × 16 unison, sub, noise, series filters,
  all effects, mod matrix); polyphony limit, mono/legato glide; pitch bend, mod wheel, sustain
  pedal; parameter smoothing (no clicks when many knobs jump at once); random patches and random
  automation of every parameter stay finite; and **`processBlock` performs no heap allocation**
  (checked by counting `operator new` calls), also with 4x oversampling, per-voice distortion and
  user wavetables being swapped between blocks.
- **Oversampling** (`EngineUpgradeTests.cpp`): the factor follows the parameter and offline
  rendering forces 4x; a high saw (2.6 kHz) through hard-clip distortion, the Sync warp and filter
  drive has less inharmonic (aliased) energy at 2x and 4x than at 1x (measured: about -20 dB at 1x,
  -27..-30 dB at 2x, -32..-36 dB at 4x); level and noise level stay the same at every factor.
- **Wavetable import**: single-cycle files of any length (600 samples, 512, ...), Serum-style
  multi-frame files with and without a `clm ` chunk (the chunk's frame size wins over the length
  heuristic), more than 256 frames thinned out, bad and silent files rejected, the position knob
  morphs through imported frames, "User" without a table plays Basic Shapes, and tables swapped
  from another thread while audio runs.
- **Presets with an embedded wavetable**: JSON and plugin-state round trips restore the table
  bit-exactly and render identical audio; a preset without tables clears them; a damaged entry
  is reported and ignored.
- **Per-voice modulation**: with Per Voice distortion (and for per-note modulation of the master
  volume) two overlapping notes render exactly as the sum of each note alone, while Global
  distortion does not; a near-silent new note does not take over a global effect's modulation;
  Free-mode LFOs keep one shared phase until their rate is modulated per voice.

pluginval (strictness 10) passes on the VST3 and AU, and `auval -v aumu Asy1 Atsy` passes once
the component is installed. CI (`.github/workflows/ci.yml`) builds, runs the tests, checks the
parameter JSON is current and runs pluginval on the VST3 and the AU.

## Run

- **Standalone**: `open build/AutoSynth_artefacts/Release/Standalone/AutoSynth.app`.
  Use *Options → Audio/MIDI Settings* to pick an output and MIDI input. Without a MIDI device,
  hold **Test note** or click the on-screen keyboard.
- **Presets**: *Save preset… / Load preset…* in the editor read and write JSON files; *Init*
  resets everything to defaults. Example presets live in `presets/`.
- **User wavetables**: pick an oscillator in the box next to *Load wavetable…* and choose a `.wav`
  (single-cycle or Serum-style). The oscillator switches to the "User" table; turn its *Wavetable
  Position* to morph through the frames. *Save preset…* stores the table inside the preset.
- **Oversampling**: *Oversampling* (Master group) sets 1x/2x/4x for live playing; try a high saw with
  Hard Clip distortion at 1x and 4x to hear the difference.
- **Offline render** (no audio device needed, always 4x oversampling):

  ```sh
  build/autosynth_render presets/wobble_bass.json /tmp/wobble.wav 36 1.5 1.0
  # args: <preset.json | -> <out.wav> [midiNote] [holdSeconds] [tailSeconds]
  ```

## The parameter list (single source of truth)

All 240 parameters are defined once in [`source/params/ParameterList.cpp`](source/params/ParameterList.cpp).
The JUCE parameters (and therefore host automation), the preset format, the engine's lookups and
the JSON export are all generated from that list. The future UI and the AI controller should read
[`params/parameters.json`](params/parameters.json), regenerated with:

```sh
cmake --build build --target export_params      # writes params/parameters.json
build/autosynth_param_export                     # or print it to stdout
```

A test fails if the committed JSON drifts from the code.

Each entry has:

| Field | Meaning |
|-------|---------|
| `id` | stable snake_case id used for automation and presets (e.g. `filter1_cutoff`) |
| `name`, `group` | display name and section (e.g. "Filter 1") |
| `type` | `float`, `int`, `bool` or `choice` |
| `min`, `max`, `step`, `default` | plain-unit range; `step` 0 = continuous |
| `unit` | `Hz`, `dB`, `s`, `ms`, `st`, `ct`, `oct`, `voices`, `Q`, `:1`, or for dimensionless values `fraction` (0..1), `bipolar` (-1..1), `option` (choice), `on/off` (switch) |
| `curve` | `{type: linear}` or `{type: skewed, skew, centre}`: knob position `n` in 0..1 maps to `min + (max-min) * n^(1/skew)`; `centre` is the value at the middle of the knob |
| `choices` | option labels for `choice` parameters |
| `modulatable` | whether the mod matrix can target it |
| `description` | plain-English explanation written for people and the AI |

### Preset format

```json
{
  "format": "autosynth-preset", "version": 1, "name": "Wobble Bass",
  "parameters": { "osc1_wavetable": "Hard Sync", "filter1_cutoff": 300.0, "lfo1_sync": true, "mod1_destination": "filter1_cutoff" }
}
```

Values are plain units keyed by parameter id. Choice parameters are written as their label (an
index is accepted too), bools as `true`/`false`. Unknown ids are ignored and missing ids take their
defaults, so a partial preset (or an AI writing only the knobs it cares about) is valid. Plugin
state in a DAW session uses the same JSON.

Imported wavetables are embedded, so a preset reloads without the original file:

```json
"user_wavetables": {
  "osc1": { "name": "Growl", "frame_size": 2048, "num_frames": 64,
            "encoding": "float32le-base64", "data": "<base64 of num_frames * 2048 little-endian floats>" }
}
```

Only oscillators with an imported table are listed (the key is optional, so older presets still
load). Loading a preset clears the tables of oscillators it does not list. A table is 8 KB per frame
before base64 (a full 256-frame table is about 2.8 MB of JSON).

## Engine overview

| Section | What it does |
|---------|--------------|
| Oscillators 1–3 | Wavetable oscillators with 8 built-in tables generated in code (Basic Shapes, Pulse Width, Harmonic Sweep, Vocal Formants, Hard Sync, FM Bells, Organ Drawbars, Digital Steps), 32 frames each, band-limited with 11 FFT mip levels, plus "User": a table imported from a file into that oscillator (1–256 frames, same mip levels). Wavetable position (morph), warp modes (Bend, Squeeze, Sync, Mirror, Quantize, FM), octave/semitone/fine, level, pan, start phase and phase randomness, and a destination (Filter 1, Filter 2, both, or direct out). |
| Unison | Up to 16 voices per oscillator with detune, stereo spread and centre/side blend (power-normalised). |
| Sub / Noise | Sub oscillator (sine, triangle, square, saw; −3..0 octaves, polyBLEP) and white/pink noise, each routable like the oscillators. |
| Filters 1–2 | Low-pass, high-pass, band-pass (12/24 dB), notch, comb (+/−), formant (A-E-I-O-U morph). Cutoff, resonance, drive, key tracking, mix. Parallel or series routing. Per-voice, stereo. |
| Envelopes 1–4 | ADSR with curve; Envelope 1 is the amplitude envelope. |
| LFOs 1–4 | Sine, triangle, saw up/down, square, sample & hold, smooth random; Hz or tempo-synced; free-running or retriggered; start phase; fade-in. |
| Mod matrix | 16 slots of source → destination × amount. Sources: Env 1–4, LFO 1–4, velocity, note, mod wheel, pitch bend, aftertouch, per-note random, Macro 1–4. Destinations: every parameter marked `modulatable` (121 of them). Amount adds `source × amount` to the destination's normalised knob position. |
| Oversampling | Voices (oscillators, sub, noise, filters) and the distortion run at 1x, 2x or 4x the host rate, then a half-band FIR decimator brings the sum back. |
| Effects | Distortion (soft, hard, fold, tube, bitcrush; Global or Per Voice) → Compressor → Chorus → Phaser → EQ (low shelf, peak, high shelf) → Delay (sync, ping-pong, filtered feedback) → Reverb (8-line FDN). Each has an enable switch (with a click-free fade) and a mix. |
| Voices | Poly (1–32 voices, oldest-note stealing), Mono, Legato; glide (legato-only or always); pitch-bend range; velocity sensitivity; transpose, master tune, pitch offset; sustain pedal (CC64), mod wheel (CC1), channel/poly aftertouch, all-notes-off/all-sound-off. |

Real-time behaviour: all memory is allocated in `prepareToPlay`; `processBlock` takes no locks
and never allocates (the on-screen keyboard reaches the audio thread through a lock-free FIFO).
Continuous parameters are smoothed (30 ms, in normalised space) and modulation is computed every
16 samples with per-sample ramps on gains, so many knobs can move at once without zipper noise.

## Oversampling

The *Oversampling* parameter (1x, 2x, 4x; default 2x) sets the rate the voices and the distortion
run at while playing live. Offline renders (the host's bounce/export, where `isNonRealtime()` is
true, and `autosynth_render`) always use 4x. Everything that can create harmonics above Nyquist
benefits: the oscillators (warps, especially Sync/Squeeze/FM/Quantize, which multiply the
waveform's harmonics after band-limiting), the filters' drive stage and the distortion. Each voice
renders its whole control block at the higher rate, the voices are summed, the global distortion
runs on that sum, and cascaded 63-tap linear-phase half-band FIR stages (Kaiser window, ~-90 dB
stop band) decimate once per block. Envelopes, LFOs, glide, filter coefficients and the noise
generator (level and pink-noise colour compensated) are rate-independent. Effects after the
distortion run at the host rate (they are linear or already band-limited).

Cost: voice CPU scales with the factor (2x ≈ twice, 4x ≈ four times). The decimator adds about
0.3 ms (2x) or 0.5 ms (4x) of delay, which is not reported to the host as latency. Changing the
factor while notes sound resets the filter states (a small click).

## User wavetables

`source/dsp/UserWavetable.*` imports audio files (WAV, AIFF, FLAC through JUCE's readers):

- **Frame size**: a Serum-style `clm ` chunk (`<!>2048 …`) wins; otherwise a length that is a multiple
  of 2048 is read as 2048-sample frames (so a 4096-sample single cycle is read as two frames); otherwise
  a file of at most 8192 samples is one single-cycle frame of any length; anything longer is cut into
  2048-sample frames (the tail is dropped).
- **Conversion**: channels are mixed to mono; frames are resampled to 2048 samples (spectrally for
  power-of-two lengths, cubic interpolation otherwise); DC is removed per frame and the table is
  normalised to a peak of 1 (one gain for the whole table, so quiet frames stay quiet). More than
  256 frames are thinned to 256 evenly spaced frames.
- **Playback**: the same 11 band-limited mip levels as the built-in tables; *Wavetable Position*
  morphs across the frames.
- **Thread safety**: import and mip building run on the message thread (`loadUserWavetableFile`,
  `setUserWavetable`, preset loading). The finished table is published through an atomic pointer;
  the audio thread swaps it in at the start of its next block without locks or allocation. The old
  table is freed on the message thread once the audio thread has finished two more blocks (so it
  can no longer be in use).

## Per-voice modulation: what is per voice and what stays global

Every voice evaluates the mod matrix with its own sources (envelopes, velocity, note, random,
retriggered LFOs), so everything inside a voice follows its own note: oscillators, sub, noise,
filters, envelopes, LFO settings and pitch. The engine upgrades extend that:

- **Distortion Mode = Per Voice** moves the distortion into each voice: every note is distorted on
  its own (no intermodulation between chord notes) and per-note modulation of drive, tone and mix
  works note by note. Global (the default) keeps one distortion on the sum (the classic gritty-chord
  sound), which is why both exist.
- **Master volume** modulated by a per-note source (e.g. Env 2 or Velocity → master volume) is
  applied to each voice as a relative gain, so a new note's envelope no longer pumps notes that are
  already sounding. Engine-wide sources (macros, mod wheel, Free LFOs) still apply to the sum, after
  the effects, as before.
- **Free-mode LFOs** keep one shared phase, but each voice advances its own copy in lock-step, so
  modulating an LFO's rate per note (e.g. Velocity → LFO rate) now works in Free mode too.

What stays global, and why: the compressor, chorus, phaser, EQ, delay and reverb process the sum
of all voices (one instance, like a mixer insert); running them per voice would multiply their cost
by the voice count and change their sound (a reverb per note, a compressor that cannot hear the
chord). When a per-note source modulates one of them, the voices are combined instead of following
the newest note: envelopes, velocity, note and random are averaged over the sounding voices,
weighted by each voice's current loudness (a quiet release tail or a ghost note does not take
over); retriggered LFOs come from the newest voice (averaging LFOs with different phases would
cancel them out); with no voice sounding the last values are held so effect tails do not jump.
Engine-wide sources (macros, mod wheel, pitch bend, aftertouch, Free LFOs) apply directly.

## Layout

```
source/params/    ParamSpec (types, JSON import/export) and ParameterList (the definitions)
source/dsp/       Wavetable bank, user wavetable import, oversampling (decimator), distortion and small
                  DSP building blocks (SVF, biquad, envelope, LFO, delay line)
source/engine/    SynthEngine (MIDI, voice allocation, smoothing, mod matrix) and Voice
source/effects/   EffectsChain
source/preset/    Preset JSON read/write
source/plugin/    JUCE AudioProcessor and the test editor
tools/            autosynth_param_export, autosynth_render
tests/            Catch2 tests (run through CTest)
params/           Generated parameter list JSON (committed)
presets/          Example presets
```

## Known simplifications

- The editor is JUCE's generic editor; there is no custom UI or wavetable display yet.
- Wavetables can be imported but not drawn or edited, and there is no wavetable display.
- Effects after the distortion are global; per-note modulation of them is combined over the
  sounding voices as described above (not truly per note).
- Oversampling: the decimator's delay (≤ 0.5 ms) is not reported as latency, and changing the factor
  while notes sound can click.
- An oscillator routed to "Both Filters" in series mode reaches Filter 2 twice (directly and through
  Filter 1).
- The reverb is a simple FDN without delay modulation; the chorus has two voices per side.
- Effects after the distortion (chorus, phaser, delay feedback paths, ...) are not oversampled.
