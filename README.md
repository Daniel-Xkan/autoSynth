# autoSynth

An AI-controllable wavetable synthesizer (VST3 / AU / Standalone) built with C++ and JUCE.
Later an AI chat will set every parameter to reach a described sound. This repository is
at **phase 1** (the sound engine and the parameter list) plus the **engine upgrades** (oversampling,
user wavetable import and per-voice modulation; see the sections below) and the **phase 3a AI engine**
(prompt → tool calls → reviewable proposal, with a command-line harness), sound analysis and **phase 4
listening** (the AI hears its proposal and can match a reference clip), and the **plugin UI** (phases 2
and 3b: the designed editor with the AI chat panel; see [docs/UI.md](docs/UI.md)).

The engine is written from scratch for this project (no Vital/Serum or other GPL code).

## Install (macOS installer)

Download `AutoSynth-<version>-macOS.pkg` from the
[Releases](https://github.com/Daniel-Xkan/autoSynth/releases) page. It runs on macOS 11+ and is
universal (Apple silicon and Intel). It installs, for all users:

| Component | Installed to |
|-----------|--------------|
| VST3       | `/Library/Audio/Plug-Ins/VST3/AutoSynth.vst3` |
| AU         | `/Library/Audio/Plug-Ins/Components/AutoSynth.component` |
| Standalone | `/Applications/AutoSynth.app` |

Click *Customize* in the installer to leave out any of the three.

### First launch: the installer is not signed

There is no Apple Developer ID yet, so the installer, the app and the plug-ins are neither signed
with one nor notarised, and Gatekeeper blocks them the first time. Any one of these gets past it:

- **The .pkg**: right-click (or Control-click) it in Finder and choose *Open*, then *Open* again.
  Or clear the download quarantine first:
  `xattr -dr com.apple.quarantine ~/Downloads/AutoSynth-<version>-macOS.pkg`
- **The app**: right-click `/Applications/AutoSynth.app` and choose *Open* the first time. If macOS
  still refuses, open *System Settings → Privacy & Security*, scroll to the message about
  AutoSynth and click *Open Anyway*.
- **Plug-ins or app still blocked** (a DAW reports AutoSynth as damaged or will not load it): remove
  the quarantine flag from the installed bundles, then rescan.

  ```sh
  sudo xattr -dr com.apple.quarantine /Library/Audio/Plug-Ins/VST3/AutoSynth.vst3 \
      /Library/Audio/Plug-Ins/Components/AutoSynth.component /Applications/AutoSynth.app
  ```

- **DAW rescan**: rescan plug-ins in your host (e.g. Logic: *Settings → Plug-in Manager → Reset &
  Rescan Selection*; Ableton Live: *Settings → Plug-Ins → Rescan*). The installer restarts the AU
  registrar; if the AU still does not appear, run `killall -9 AudioComponentRegistrar` or log out
  and back in.

To uninstall, delete the three bundles above.

### Making the installer

`scripts/make_pkg.sh` builds a universal Release (`build-pkg/`) and writes
`dist/AutoSynth-<version>-macOS.pkg`. The version is the first argument, else a `v*` tag on
`HEAD`, else the CMake project version. `SKIP_BUILD=1` packages an existing build; signing and
notarisation hooks (`CODESIGN_IDENTITY`, `PKG_SIGN_IDENTITY`, `NOTARY_PROFILE`) stay off unless set.

Releases are cut by CI: pushing a tag `v*` runs `.github/workflows/release.yml`, which builds,
runs the tests, builds the installer and attaches it (with its SHA-256) to a GitHub release:

```sh
git tag v0.1.0 && git push origin v0.1.0
```

A tag with a suffix (`v0.2.0-beta.1`) is published as a pre-release. Running the workflow by hand
(*Actions → Release → Run workflow*) builds the installer as a workflow artifact without a release.

## Requirements

- To build: macOS 11+ with Xcode (or the Command Line Tools) — tested with Apple clang 21 / Xcode 26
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
  (checked by counting `operator new` calls), also with on-screen keyboard notes, 4x oversampling, per-voice distortion and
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
- **Wavetable editor** (`WavetableEditorTests.cpp`): snap and stroke maths (freehand, line,
  curve points and bend handles, fitting a curve to a drawn shape); partials of a sine and the
  frame -> partials -> frame round trip; every shaping tool; frames, selection and undo;
  in-between frames (crossfade and spectral); audio slicing at a fixed size and pitch-detected on a
  known tone (130.81 Hz found, one saw cycle per frame) and loading any audio file; presets and
  plugin state keep an edited table with its name, description and between-frames mode (older
  presets still load); step / spectral playback and incremental rebuilds; live swaps fade without a
  click and without audio-thread allocation; Cancel restores the previous table and Done keeps the
  edits; export to `.wav` imports back; the AI reads table names and descriptions and picks a table
  by name; "Describe with Claude" sends one small request; the editor opens in both themes and every
  mode.
- **Per-voice modulation**: with Per Voice distortion (and for per-note modulation of the master
  volume) two overlapping notes render exactly as the sum of each note alone, while Global
  distortion does not; a near-silent new note does not take over a global effect's modulation;
  Free-mode LFOs keep one shared phase until their rate is modulated per voice.

- **AI engine** (`AiTests.cpp`): value validation and clamping for every tool; the Claude request
  format, response parsing, retries, timeouts and cancellation (through a fake transport, offline);
  proposals with apply/discard/undo/redo/A-B on a patch and on the processor; applying a proposal
  glides without clicks and without audio-thread allocation, also with the audio thread running
  concurrently; a scripted mock-provider round trip from prompt to rendered audio, including a
  refinement turn; and an end-to-end `autosynth_ai` run with the mock (`ai_harness_mock_*`).

- **AI listening** (`AiListenTests.cpp`): the `analyze_sound` tool; the listen-and-refine loop stops
  at its round limit, ends early when the model is satisfied, and can be cancelled (after a render,
  mid-request, or stopped while keeping the proposal); with a reference clip the gaps shrink every
  round and the user still gets one proposal against the pre-loop patch. The harness runs the same
  with a rendered reference clip (`ai_harness_mock_listen`).

pluginval (strictness 10) passes on the VST3 and AU, and `auval -v aumu Asy1 Atsy` passes once
the component is installed. CI (`.github/workflows/ci.yml`) builds, runs the tests, checks the
parameter JSON is current and runs pluginval on the VST3 and the AU. Tags `v*` also build and publish the
installer (`.github/workflows/release.yml`; see [Install](#install-macos-installer)).

## Run

- **Standalone**: `open build/AutoSynth_artefacts/Release/Standalone/AutoSynth.app`.
  Use *Options → Audio/MIDI Settings* to pick an output and MIDI input. The editor is described in
  [docs/UI.md](docs/UI.md).
- **Presets**: the preset name in the editor's header opens the browser (factory presets from
  `presets/` and your saved ones); *Save* writes a user preset with an author (remembered; presets
  Claude edited are credited "with Claude", presets Claude wrote alone "Claude"). The star next to a
  preset marks it a favourite; *Show: Favourites* filters to them.
- **MIDI learn**: right-click a knob or switch, choose *MIDI learn*, then move a controller. The
  mapping (one CC per parameter) lives in the plugin state, not in presets; *Forget MIDI* removes
  it. The on-screen keyboard is unaffected.
- **Scope**: the *Scope* switch under the effects shows the output waveform and spectrum
  (30 frames a second, only while shown).
- **User wavetables**: open an oscillator's wavetable menu and choose *Import wavetable...*, then a
  `.wav` (single-cycle or Serum-style). The oscillator switches to the imported table (the menu
  shows its name); turn *Position* to morph through the frames. Saved presets store the table.
- **Oversampling**: the *1x / 2x / 4x* menu in the editor's header (parameter *Oversampling*) sets the factor for live playing; try a high saw with
  Hard Clip distortion at 1x and 4x to hear the difference.
- **Offline render** (no audio device needed, always 4x oversampling):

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
build/autosynth_ai --listen "a soft warm pad"                 # the model hears its draft and refines it
build/autosynth_ai --reference clip.wav "make it sound like this"  # close the gaps to a reference clip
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
| Oscillators 1–3 | Wavetable oscillators with 8 built-in tables generated in code (Basic Shapes, Pulse Width, Harmonic Sweep, Vocal Formants, Hard Sync, FM Bells, Organ Drawbars, Digital Steps), 32 frames each, band-limited with 11 FFT mip levels, plus "User": a table imported from a file into that oscillator (1–256 frames, same mip levels). Wavetable position (morph), warp modes (Bend, Squeeze, Sync, Mirror, Quantize, FM, Formant, Pulse), octave/semitone/fine, level, pan, start phase and phase randomness, and a destination (Filter 1, Filter 2, both, or direct out). |
| Unison | Up to 16 voices per oscillator with detune, stereo spread and centre/side blend (power-normalised). Stack styles (Normal, Octave, Two Octaves, Power Chord, Power Chord x2, Major/Minor Chord, Harmonics, Odd Harmonics, Centre Down 1/2 Oct) put the voices on intervals; detune power bunches the detune near the centre or pushes it to the outer voices; frame spread spreads the voices' wavetable positions. |
| Sub / Noise | Sub oscillator (sine, triangle, square, saw; −3..0 octaves, polyBLEP) and white/pink noise, each routable like the oscillators. |
| Filters 1–2 | Low-pass, high-pass, band-pass (12/24 dB), notch, comb (+/−), formant (A-E-I-O-U morph), Blend 12/24 (one continuous Blend knob sweeps low-pass → band-pass → high-pass) and Notch Spread (two notches a Spread of 0–3 octaves either side of the cutoff). Cutoff, resonance, drive, key tracking, mix. Parallel or series routing. Per-voice, stereo. |
| Envelopes 1–4 | DAHDSR (delay, attack, hold, decay, sustain, release) with an overall curve plus separate attack, decay and release curves; Envelope 1 is the amplitude envelope. |
| LFOs 1–4 | Sine, triangle, saw up/down, square, sample & hold, smooth random; Hz or tempo-synced; trigger modes Free, Retrigger, One-shot (one cycle, then holds), Sustain (one cycle, holds while the key is down, finishes on release) and Loop (loops after the first cycle from the start phase); delay before start; smoothing; start phase; fade-in. |
| Mod matrix | 64 slots of source → destination × amount. Sources: Env 1–4, LFO 1–4, velocity, note, mod wheel, pitch bend, aftertouch, per-note random, Macro 1–4, note in octave, stereo (+1 left, −1 right), slide (CC74, MPE-style), lift (release velocity). Destinations: every parameter marked `modulatable` (176 of them). Each slot can be scaled by a second source, shaped by a power curve and made bipolar; the result adds to the destination's normalised knob position. |
| Oversampling | Voices (oscillators, sub, noise, filters) and the distortion run at 1x, 2x or 4x the host rate, then a half-band FIR decimator brings the sum back. |
| Effects | Distortion (soft, hard, sine fold, tube, bitcrush, linear fold, downsample; Global or Per Voice; optional low/band/high-pass filter before or after), Compressor, Chorus, Flanger (rate or tempo sync, depth, delay, ± feedback, stereo phase), Phaser, Filter FX (any filter type, including Blend and Notch Spread, on the whole mix), EQ (low shelf or resonant high-pass, peak or notch, high shelf or resonant low-pass; shelf resonance), Delay (sync, ping-pong, filtered feedback) and Reverb (8-line FDN). Each has an enable switch (with a click-free fade) and a mix. The chain order is set by the *Effect Order* parameters (`fxorder_*`, a position 1–9 per effect, default in the order listed); it is stored in presets, the AI can change it, and the FX tab strip reorders by dragging. A reorder ducks the effect output for 4 ms to stay click-free. |
| Voices | Poly (1–32 voices), Mono, Legato; voice priority (Newest, Oldest, Highest, Lowest, Round Robin: which notes are protected from stealing, and which held note mono plays); glide (legato-only or always) with a slope and optional per-octave scaling; pitch-bend range; velocity sensitivity; transpose, master tune, pitch offset; sustain pedal (CC64), mod wheel (CC1), channel/poly aftertouch, all-notes-off/all-sound-off. |

Real-time behaviour: all memory is allocated in `prepareToPlay`; `processBlock` takes no locks
and never allocates (UI notes, such as the proposal audition, reach the audio thread through a lock-free FIFO).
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

## Sound analysis (`analysis/`)

A library (`AutoSynthAnalysis`) and command-line tool (`autosynth_analyze`) that render a preset
offline and describe how it sounds in compact JSON, or compare it with a reference recording.
It is groundwork for phase 4, where the AI hears its own result; nothing in the plugin or the AI
layer uses it yet.

### Command line

```sh
build/autosynth_analyze render  presets/wobble_bass.json --note 36 --hold 1.5 --tail 1.0
build/autosynth_analyze wav     my_reference.wav
build/autosynth_analyze compare presets/vowel_pad.json my_reference.wav --note auto
```

| Option | Meaning (default) |
|--------|-------------------|
| `--note N` | MIDI note (60). In `compare`, `--note auto` renders the note nearest the reference's pitch |
| `--velocity V` | 1–127 (100) |
| `--hold S`, `--tail S` | seconds until note-off (1.5), seconds rendered after it (1.5) |
| `--rate HZ` | render sample rate (48000) |
| `--phrase P` | several notes instead of one: `"60@0+0.5,64@0.5+0.5/90"` = note@start+length[/velocity], in seconds |
| `--wav FILE` | also save the rendered audio |
| `--compact` | one-line JSON |
| `--out FILE` | write the JSON to a file instead of stdout |

`-` as the preset renders the Init patch. The reference can be any WAV/AIFF/FLAC file at any sample
rate; mono files are treated as centred. Render the patch long enough for its release to finish
(`--tail`), or the release is reported as a lower bound.

### Analysis JSON

```json
{
  "format": "autosynth-analysis", "version": 1,
  "source": { "kind": "preset render", "preset": "Wobble Bass", "notes": [{ "note": 36, "velocity": 100, "start_s": 0.0, "length_s": 1.5 }], "tail_s": 1.0, "sample_rate": 48000.0 },
  "duration_s": 2.5, "silent": false,
  "summary": "warm, tonal, no clear pitch, instant attack, short release, mono, animated, -23 LUFS",
  "measurements": {
    "centroid_hz": { "value": 741.0, "unit": "Hz", "label": "brightness: spectral centroid" },
    "pitch_hz": { "value": 261.58, "unit": "Hz", "label": "pitch: median fundamental frequency", "note": "C4" },
    ...
  }
}
```

Every measurement is `{value, unit, label}`; `value` is `null` when it does not apply (e.g. the
pitch of noise). `pitch_hz` adds the note name, and `release_s` adds a `note` when the sound was
still audible at the end of the clip.

| Id | Unit | What it measures |
|----|------|------------------|
| `loudness_lufs` | LUFS | integrated loudness, ITU-R BS.1770-4 (K-weighted, 400 ms blocks, absolute and relative gates) |
| `rms_db`, `peak_db` | dBFS | RMS of the audible span (louder channel) and sample peak |
| `centroid_hz` | Hz | brightness: magnitude-weighted spectral centroid, energy-weighted over time |
| `rolloff_hz` | Hz | frequency below which 85% of the energy lies (low for bass-heavy sounds even when the centroid is high) |
| `flatness` | 0..1 | noisiness: spectral flatness, ~0 for tones, ~0.56 for white noise |
| `attack_s` | s | time from 10% to 90% of the peak level |
| `release_s` | s | from the last moment within 12 dB of the peak until 52 dB below the peak |
| `width` | 0..1 | side / (mid + side) energy: 0 mono, 0.5 one-sided or uncorrelated, 1 out of phase |
| `correlation` | -1..1 | left/right correlation (0 when one side is silent) |
| `balance` | -1..1 | -1 all left, +1 all right |
| `pitch_hz` | Hz | median fundamental (YIN) over pitched frames; null if under 25% of the sound is pitched |
| `pitch_clarity` | 0..1 | fraction of audible frames with a clear pitch |
| `pitch_movement_cents`, `pitch_range_cents` | cents | standard deviation around the median; 5th–95th percentile range |
| `amp_movement_db` | dB | volume movement between attack and release (straight-line trend removed, so a steady decay is not movement) |
| `brightness_movement_oct` | oct | standard deviation of the centroid over time (filter sweeps, wobble, wavetable motion) |
| `spectral_flux` | 0..1 | average frame-to-frame spectral change (noise and fast modulation read high) |

### Comparison JSON

`compare` renders the patch, analyses both and reports per-measurement gaps. `diff` is always
*reference minus patch*, so it says which way to move the patch. Frequencies also get `diff_oct`,
pitch gets `diff_cents`. A gap is `significant` when it exceeds a just-noticeable threshold for that
measurement; `summary` lists the significant hints, biggest first.

```json
{
  "format": "autosynth-comparison", "version": 1,
  "patch": { "kind": "preset render", ... }, "reference": { "kind": "audio file", "file": "ref.wav", ... },
  "diff_is": "reference minus patch",
  "summary": ["reference has a faster attack (0.050 vs 0.513 s)", "reference is brighter (+0.45 oct: 3397 vs 2483 Hz)", ...],
  "gaps": {
    "centroid_hz": { "patch": 2483.0, "reference": 3397.0, "diff": 914.0, "unit": "Hz", "diff_oct": 0.45, "significant": true, "hint": "reference is brighter (+0.45 oct: 3397 vs 2483 Hz)" },
    "width": { "patch": 0.222, "reference": 0.207, "diff": -0.015, "unit": "0..1", "significant": false, "hint": "close match" },
    ...
  }
}
```

### Library API

```cpp
#include "analysis/AnalysisJson.h"   // also pulls in OfflineRender.h, SoundFeatures.h, Comparison.h
using namespace autosynth::analysis;

AudioClip clip = renderPreset (preset, RenderSettings::singleNote (60, 100, 1.5, 1.5));
SoundFeatures f = analyse (clip);                       // plain struct, NaN = not available
AudioClip ref;  juce::String err;  readAudioFile (file, ref, err);
ComparisonResult c = compare (f, analyse (ref));        // c.summary, c.gaps
juce::String json = toJsonString (analysisToVar (f));
```

Link `AutoSynthAnalysis` from CMake. The functions allocate and run the engine on the calling
thread, so call them from any thread except the audio thread; they share no state, so several can
run in parallel. Rendering drives `SynthEngine` directly (no plugin wrapper, message manager or GUI)
and is deterministic.

### Simplifications

- Loudness uses the RBJ-cookbook K-weighting (as pyloudnorm does) rather than the standard's
  fixed 48 kHz coefficients: within about 0.1 dB at common sample rates. Clips under 400 ms are
  measured as one block.
- Attack and release are read from the overall level envelope; for a sound whose loudest moment
  comes late (e.g. a swell from an LFO) the attack runs to that moment. Release is defined from the
  signal alone (no note-off), so a render and a recording are measured the same way.
- Pitch is the strongest periodicity. Layered intervals (e.g. an oscillator a fifth up), heavy
  unison or chorus can make it report the upper note or the common sub-octave, and pitches below
  30 Hz are not detected.
- Measurements describe the clip as a whole (one note or phrase), not each note of a phrase.

## Layout

```
source/params/    ParamSpec (types, JSON import/export) and ParameterList (the definitions)
source/dsp/       Wavetable bank, user wavetable import, oversampling (decimator), distortion and small
                  DSP building blocks (SVF, biquad, envelope, LFO, delay line)
source/engine/    SynthEngine (MIDI, voice allocation, smoothing, mod matrix) and Voice
source/effects/   EffectsChain
source/preset/    Preset JSON read/write
source/plugin/    JUCE AudioProcessor and the editor window (the UI itself is in source/ui/)
source/ai/        AI engine: providers, tools, proposals, agent loop, key storage (docs/AI.md)
source/render/    Offline note rendering
tools/            autosynth_param_export, autosynth_render, autosynth_ai
ai/               Listening-check prompts (sound_prompts.json)
scripts/          run_sound_prompts.sh
analysis/         Sound analysis library, autosynth_analyze tool and its tests
docs/             AI.md
tests/            Catch2 tests (run through CTest)
params/           Generated parameter list JSON (committed)
presets/          Example presets
```

## Known simplifications

- Wavetables can be imported but not drawn or edited, and there is no wavetable display.
- Effects after the distortion are global; per-note modulation of them is combined over the
  sounding voices as described above (not truly per note).
- Oversampling: the decimator's delay (≤ 0.5 ms) is not reported as latency, and changing the factor
  while notes sound can click.
- An oscillator routed to "Both Filters" in series mode reaches Filter 2 twice (directly and through
  Filter 1).
- The reverb is a simple FDN without delay modulation; the chorus has two voices per side.
- The Stereo mod source splits only oscillator, filter and pitch destinations per channel; for
  effect and other destinations it reads 0.
- Slide and lift are channel-wide (CC74 and release velocity), not full per-note MPE.
- LFO rate does not key-track, and unison detune has a fixed range.
- Effects after the distortion (chorus, phaser, delay feedback paths, ...) are not oversampled.
