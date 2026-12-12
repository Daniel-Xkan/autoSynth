# autoSynth

An AI-controllable wavetable synthesizer (VST3 / AU / Standalone) built with C++ and JUCE.
Later an AI chat will set every parameter to reach a described sound. This repository is
at **phase 1** (the sound engine and the parameter list) plus the **phase 3a AI engine** (prompt →
tool calls → reviewable proposal, with a command-line harness; the chat UI is phase 3b). The UI is JUCE's generic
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
  (checked by counting `operator new` calls).

- **AI engine** (`AiTests.cpp`): value validation and clamping for every tool; the Claude request
  format, response parsing, retries, timeouts and cancellation (through a fake transport, offline);
  proposals with apply/discard/undo/redo/A-B on a patch and on the processor; applying a proposal
  glides without clicks and without audio-thread allocation, also with the audio thread running
  concurrently; a scripted mock-provider round trip from prompt to rendered audio, including a
  refinement turn; and an end-to-end `autosynth_ai` run with the mock (`ai_harness_mock_*`).

pluginval (strictness 10) passes on the VST3 and AU, and `auval -v aumu Asy1 Atsy` passes once
the component is installed. CI (`.github/workflows/ci.yml`) builds, runs the tests, checks the
parameter JSON is current and runs pluginval on the VST3.

## Run

- **Standalone**: `open build/AutoSynth_artefacts/Release/Standalone/AutoSynth.app`.
  Use *Options → Audio/MIDI Settings* to pick an output and MIDI input. Without a MIDI device,
  hold **Test note** or click the on-screen keyboard.
- **Presets**: *Save preset… / Load preset…* in the editor read and write JSON files; *Init*
  resets everything to defaults. Example presets live in `presets/`.
- **Offline render** (no audio device needed):

  ```sh
  build/autosynth_render presets/wobble_bass.json /tmp/wobble.wav 36 1.5 1.0
  # args: <preset.json | -> <out.wav> [midiNote] [holdSeconds] [tailSeconds]
  ```

## AI sound designer

Describe a sound, get a proposal, apply it. Bring your own Anthropic key (Keychain or
`ANTHROPIC_API_KEY`); default model Claude Sonnet 5.5. See **[docs/AI.md](docs/AI.md)**.

```sh
build/autosynth_ai --set-key                                  # or: export ANTHROPIC_API_KEY=...
build/autosynth_ai "a dark Reese bass" "more grit" --note 36  # writes ai-out/*.json, *.wav, *.log.json
scripts/run_sound_prompts.sh                                  # 30 listening-check prompts
build/autosynth_ai --provider mock "warm wobble bass"         # offline, no key
```

## The parameter list (single source of truth)

All 238 parameters are defined once in [`source/params/ParameterList.cpp`](source/params/ParameterList.cpp).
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

## Engine overview

| Section | What it does |
|---------|--------------|
| Oscillators 1–3 | Wavetable oscillators with 8 built-in tables generated in code (Basic Shapes, Pulse Width, Harmonic Sweep, Vocal Formants, Hard Sync, FM Bells, Organ Drawbars, Digital Steps), 32 frames each, band-limited with 11 FFT mip levels. Wavetable position (morph), warp modes (Bend, Squeeze, Sync, Mirror, Quantize, FM), octave/semitone/fine, level, pan, start phase and phase randomness, and a destination (Filter 1, Filter 2, both, or direct out). |
| Unison | Up to 16 voices per oscillator with detune, stereo spread and centre/side blend (power-normalised). |
| Sub / Noise | Sub oscillator (sine, triangle, square, saw; −3..0 octaves, polyBLEP) and white/pink noise, each routable like the oscillators. |
| Filters 1–2 | Low-pass, high-pass, band-pass (12/24 dB), notch, comb (+/−), formant (A-E-I-O-U morph). Cutoff, resonance, drive, key tracking, mix. Parallel or series routing. Per-voice, stereo. |
| Envelopes 1–4 | ADSR with curve; Envelope 1 is the amplitude envelope. |
| LFOs 1–4 | Sine, triangle, saw up/down, square, sample & hold, smooth random; Hz or tempo-synced; free-running or retriggered; start phase; fade-in. |
| Mod matrix | 16 slots of source → destination × amount. Sources: Env 1–4, LFO 1–4, velocity, note, mod wheel, pitch bend, aftertouch, per-note random, Macro 1–4. Destinations: every parameter marked `modulatable` (121 of them). Amount adds `source × amount` to the destination's normalised knob position. |
| Effects | Distortion (soft, hard, fold, tube, bitcrush) → Compressor → Chorus → Phaser → EQ (low shelf, peak, high shelf) → Delay (sync, ping-pong, filtered feedback) → Reverb (8-line FDN). Each has an enable switch (with a click-free fade) and a mix. |
| Voices | Poly (1–32 voices, oldest-note stealing), Mono, Legato; glide (legato-only or always); pitch-bend range; velocity sensitivity; transpose, master tune, pitch offset; sustain pedal (CC64), mod wheel (CC1), channel/poly aftertouch, all-notes-off/all-sound-off. |

Real-time behaviour: all memory is allocated in `prepareToPlay`; `processBlock` takes no locks
and never allocates (the on-screen keyboard reaches the audio thread through a lock-free FIFO).
Continuous parameters are smoothed (30 ms, in normalised space) and modulation is computed every
16 samples with per-sample ramps on gains, so many knobs can move at once without zipper noise.

## Layout

```
source/params/    ParamSpec (types, JSON import/export) and ParameterList (the definitions)
source/dsp/       Wavetable bank and small DSP building blocks (SVF, biquad, envelope, LFO, delay line)
source/engine/    SynthEngine (MIDI, voice allocation, smoothing, mod matrix) and Voice
source/effects/   EffectsChain
source/preset/    Preset JSON read/write
source/plugin/    JUCE AudioProcessor and the test editor
source/ai/        AI engine: providers, tools, proposals, agent loop, key storage (docs/AI.md)
source/render/    Offline note rendering
tools/            autosynth_param_export, autosynth_render, autosynth_ai
ai/               Listening-check prompts (sound_prompts.json)
scripts/          run_sound_prompts.sh
docs/             AI.md
tests/            Catch2 tests (run through CTest)
params/           Generated parameter list JSON (committed)
presets/          Example presets
```

## Known simplifications (phase 1)

- The editor is JUCE's generic editor; there is no custom UI or wavetable display yet.
- Wavetables are built-in only (no import or drawing). Sync/Squeeze warps can alias a little at
  high notes because the warp multiplies the waveform's harmonics after band-limiting.
- Effects and the master volume are global: when the mod matrix sends a per-note source (envelope,
  velocity, note) to an effect parameter, the newest sounding voice's value is used.
- LFOs in *Free* mode share one phase and use the unmodulated rate; per-voice rate modulation
  applies in *Retrigger* mode.
- An oscillator routed to "Both Filters" in series mode reaches Filter 2 twice (directly and through
  Filter 1).
- The reverb is a simple FDN without delay modulation; the chorus has two voices per side.
- No oversampling in distortion or filter drive.
